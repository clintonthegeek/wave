// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/LocalTransport.h"

#include "wave/Canonical.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/Document.h"
#include "wave/HostValidator.h"

#include <QLoggingCategory>
#include <QSqlDatabase>
#include <algorithm>
#include <exception>

namespace Wave
{

namespace
{
Q_LOGGING_CATEGORY(lcLocalTransport, "wave.transport.local")

std::optional<QList<AttachmentReference>> attachmentReferences(const Operation &operation,
                                                               QString *error)
{
    const QString *body = nullptr;
    BodyFormat format = BodyFormat::textPlain();
    if (const auto *insert = std::get_if<InsertBlock>(&operation)) {
        body = &insert->body;
        format = insert->bodyFormat;
    } else if (const auto *replace = std::get_if<ReplaceBody>(&operation)) {
        body = &replace->body;
        format = replace->bodyFormat;
    }
    if (body == nullptr)
        return QList<AttachmentReference>{};

    const auto parsed = BlockBody::fromCanonicalBody(format, *body, error);
    if (!parsed)
        return std::nullopt;
    QList<AttachmentReference> references;
    for (const TypedNode &node : parsed->nodes()) {
        if (node.kind == TypedNodeKind::Attachment) {
            if (!node.attachment) {
                if (error)
                    *error = QStringLiteral("attachment node has no validated reference");
                return std::nullopt;
            }
            references.append(*node.attachment);
        }
    }
    return references;
}
}

/// A zero override lets EventStore stamp its host wall clock. Tests can set a
/// nonzero value for byte-reproducible history.
static constexpr qint64 kUnsetHostClock = 0;

LocalTransport::LocalTransport(EventStore &store, LogCache *cache, QObject *parent)
    : WaveTransport(parent)
    , m_store(store)
    , m_hostClock(kUnsetHostClock)
{
    // One read model per process, whichever way this transport was built. The default is a
    // private `LogCache` rather than the projections this class used to hold inline: a stage-1
    // caller then has nothing to keep, a stage-2 caller passes one it shares with the read side,
    // and neither can end up with two projections of the same conversation.
    if (cache != nullptr) {
        m_cache = cache;
    } else {
        m_ownedCache = std::make_unique<LogCache>(store);
        m_cache = m_ownedCache.get();
    }
}

LocalTransport::~LocalTransport() = default;

QString LocalTransport::describe() const
{
    // Diagnostics only. Conversation-model code that branches on this has
    // hard-coded a transport, which is the thing the seam exists to prevent.
    return QStringLiteral("LocalTransport(%1)").arg(m_store.path());
}

QSqlDatabase LocalTransport::connection() const
{
    // Its own connection to the same file, deliberately. The store does not
    // expose its handle, and that is right: §0 rule 1 says the log has one
    // writer, and a second handle to it is a second writer waiting to happen. A
    // projection is a cache over that log and gets its own connection to say so.
    return m_cache->connection();
}

ConversationProjection &LocalTransport::projectionFor(const ConversationId &conversation)
{
    return m_cache->projectionFor(conversation);
}

QList<OperationOutcome> LocalTransport::admit(const OperationBatch &batch, const Actor &actor)
{
    // §7.1 first, before anything else: a repeated batch_id is SUCCESS and applies
    // nothing. This has to happen before validation, not after, because the retry
    // of a batch that inserted two blocks would otherwise be rejected as
    // `BlockAlreadyExists` — the operation is not wrong, it has already been done.
    // Idempotency is a property of the batch id, so it is decided by the id.
    if (const auto existing = m_store.batchRecord(batch.batchId, actor)) {
        if ((!existing->conversation.isNull() && existing->conversation != batch.conversation)
            || (!existing->contentHash.isEmpty()
                && existing->contentHash != Canonical::batchContentHash(batch.conversation, batch.operations))) {
            return QList<OperationOutcome>(batch.operations.size(), Refusal::instance());
        }
        if (existing->outcomes.size() != batch.operations.size()) {
            return QList<OperationOutcome>(batch.operations.size(),
                Failed{QStringLiteral("retained receipt does not match operation count"), false});
        }
        return existing->outcomes;
    }

    QList<OperationOutcome> outcomes;
    outcomes.reserve(batch.operations.size());

    // Validate against a *working* state so that the third operation in a batch
    // sees the first two's effects. §7.1 makes validation per-operation and
    // commit all-or-nothing, and folding as we go is what lets a batch of three
    // inserts be checked against a conversation that now contains two of them.
    // One projection object per conversation, fetched BEFORE anything is appended.
    //
    // Order matters here and it is not obvious. `projectionFor` materialises from
    // the log when it has not seen the conversation, so calling it after the append
    // means it folds in the batch we are holding and then `applyAll` has nothing
    // left to change — `syncRows` sees no delta and writes no rows. The conversation
    // then exists in the log and in every replay, but not in the live tables, which
    // is exactly how "replay disagrees with live" happens.
    ConversationProjection &projection = projectionFor(batch.conversation);
    if (!projection.lastError().isEmpty()) {
        return QList<OperationOutcome>(batch.operations.size(), Failed{projection.lastError(), true});
    }
    const QString validationKey = batch.conversation.value;
    const Seq persistedFrontier = m_store.lastSeq(batch.conversation);
    ConversationProjection *validation = m_validationProjections.object(validationKey);
    if (validation && validation->appliedSeq() != persistedFrontier) {
        m_validationProjections.remove(validationKey);
        validation = nullptr;
    }
    if (!validation) {
        validation = new ConversationProjection(QSqlDatabase{}, ProjectionState{},
                                                m_store.createDocument(batch.conversation));
        validation->applyAll(m_store.eventsAfter(batch.conversation, NoSeq));
        if (!validation->lastError().isEmpty()) {
            const QString why = validation->lastError();
            delete validation;
            return QList<OperationOutcome>(batch.operations.size(), Failed{why, true});
        }
        if (validation->appliedSeq() != persistedFrontier) {
            delete validation;
            return QList<OperationOutcome>(batch.operations.size(),
                Failed{QStringLiteral("validation projection did not reach the canonical frontier"), true});
        }
        m_validationProjections.insert(validationKey, validation);
        validation = m_validationProjections.object(validationKey);
    }
    ProjectionState working = validation->state();

    QList<Event> staged;
    staged.reserve(batch.operations.size());
    bool validationAdvanced = false;
    bool stagedConversationCreate = false;

    for (qsizetype operationIndex = 0; operationIndex < batch.operations.size(); ++operationIndex) {
        const Operation &operation = batch.operations.at(operationIndex);
        const auto *create = std::get_if<CreateConversation>(&operation);
        OperationOutcome outcome = create && create->conversation != batch.conversation
            ? OperationOutcome{Rejected{Rejected::Reason::MalformedIdentifier,
                QStringLiteral("create identity does not match batch conversation")}}
            : HostValidator::validate(operation, actor, working);

        if (create && create->anchor && std::holds_alternative<Applied>(outcome)) {
            // A child id is disclosed only by this child log's membership. Its
            // anchor is therefore an admission reference, never an ACL shortcut.
            // Check parent access before looking at its projection so a caller
            // cannot distinguish a missing parent from a private one.
            const ConversationAnchor &anchor = *create->anchor;
            if (!m_store.actorMayRead(anchor.conversation, actor)) {
                outcome = Refusal::instance();
            } else {
                ConversationProjection &parent = projectionFor(anchor.conversation);
                const ProjectionState &parentState = parent.state();
                if (!parent.lastError().isEmpty()) {
                    outcome = Failed{parent.lastError(), true};
                } else if (!HostValidator::mayWriteBlocks(parentState, actor)) {
                    outcome = Refusal::instance();
                } else if (parentState.conversation != anchor.conversation
                           || parentState.host != create->host
                           || create->conversation.hostSuffix() != parentState.host.domain) {
                    outcome = Rejected{Rejected::Reason::MalformedIdentifier,
                                       QStringLiteral("child and parent must share a host")};
                } else {
                    const QList<Event> parentEvents = m_store.eventsAfter(anchor.conversation, NoSeq);
                    const auto *parentCreate = parentEvents.isEmpty()
                        ? nullptr : std::get_if<CreateConversation>(&parentEvents.first().operation);
                    const BlockProjection *block = parentState.block(anchor.anchor.block);
                    if (!parentCreate || parentCreate->anchor) {
                        outcome = Rejected{Rejected::Reason::MalformedPayload,
                                           QStringLiteral("sub-conversations cannot be nested")};
                    } else if (!block) {
                        outcome = Rejected{Rejected::Reason::BlockMissing,
                                           anchor.anchor.block.value};
                    } else if (block->deleted) {
                        outcome = Rejected{Rejected::Reason::BlockDeleted,
                                           anchor.anchor.block.value};
                    } else {
                        const AnchorResolution resolution = parent.document().resolveAnchor(
                            anchor.anchor.block, anchor.anchor.position);
                        const auto *anchorStatus = std::get_if<AnchorStatus>(&resolution);
                        if (anchorStatus && *anchorStatus == AnchorStatus::Stale) {
                            outcome = Rejected{Rejected::Reason::MalformedPayload,
                                               QStringLiteral("anchor position is not recognized")};
                        } else if (anchorStatus && *anchorStatus == AnchorStatus::Gone) {
                            outcome = Rejected{Rejected::Reason::BlockMissing,
                                               anchor.anchor.block.value};
                        }
                    }
                }
            }
        }

        // Create and its initial invitations are a single child-log batch. Do
        // not accept later child operations in that same create transaction: a
        // failed invitation must leave no child to discover or join.
        if (operationIndex > 0 && !std::holds_alternative<AddParticipant>(operation)
            && std::any_of(batch.operations.cbegin(), batch.operations.cbegin() + operationIndex,
                           [](const Operation &prior) {
                               const auto *priorCreate = std::get_if<CreateConversation>(&prior);
                               return priorCreate && priorCreate->anchor.has_value();
                           })) {
            outcome = Rejected{Rejected::Reason::MalformedPayload,
                               QStringLiteral("anchored creation batches may contain invitations only")};
        }
        outcomes.append(outcome);

        if (!std::holds_alternative<Applied>(outcome)) {
            // Keep validating. §7.1 is explicit: validation is per operation and
            // only *commit* is all-or-nothing. Stopping here would return fewer
            // outcomes than operations, which breaks the transport contract of one
            // outcome per submitted operation in submission order — and the client
            // cannot align a partial answer with what it sent.
            //
            // `working` deliberately does NOT advance past a failed operation, so a
            // later operation that depends on the failed one fails too. That is the
            // correct reading: the failed operation will not be committed, so
            // nothing may be validated on the assumption that it was.
            qCDebug(lcLocalTransport) << "operation" << staged.size() << "did not validate";
            continue;
        }

        if (const auto *delta = std::get_if<ApplyDelta>(&operation);
            delta && !delta->update.isEmpty() && !m_store.documentProducerClaimAllowed(batch.conversation, delta->block,
                                                            delta->documentEpoch, actor, delta->update)) {
            // §4.9/ADR 0011: a producer identity is not authorization. A
            // conflicting prior claim has the same constant refusal as every
            // other security denial and is checked only after block-write ACL.
            outcomes.last() = Refusal::instance();
            continue;
        }

        Event event;
        event.conversation = batch.conversation;
        event.actor = actor;
        event.operation = operation;
        // `occurred_at` is a client clock and informational only (§2); the host
        // stamps its own into `recorded_at` at append.
        event.seq = Seq{working.seqHighWater.value + 1};
        try {
            QString attachmentError;
            const auto references = attachmentReferences(event.operation, &attachmentError);
            if (!references) {
                outcomes.last() = Rejected{Rejected::Reason::MalformedPayload,
                                           attachmentError};
                continue;
            }
            for (const AttachmentReference &reference : *references) {
                if (m_attachments == nullptr) {
                    outcomes.last() = Rejected{Rejected::Reason::MalformedPayload,
                                               QStringLiteral("attachment storage is unavailable")};
                    break;
                }
                const auto promotionFailure = m_attachments->promote(reference);
                if (promotionFailure) {
                    outcomes.last() = Rejected{Rejected::Reason::MalformedPayload,
                                               promotionFailure->reason};
                    break;
                }
            }
            if (!std::holds_alternative<Applied>(outcomes.last()))
                continue;

            if (auto *replacement = std::get_if<ReplaceBody>(&event.operation);
                replacement && replacement->bodyFormat == BodyFormat::textPlain()
                && m_store.hasHostDocumentFactory()) {
                // §4.6/ADR 0010: one host-owned writer converts an accepted
                // replacement, after its revision and ACL checks, and the
                // resulting bytes are carried by this canonical event.
                ConversationProjection hostTrial = ConversationProjection::throwaway(
                    ProjectionState{}, m_store.createHostDocument(batch.conversation));
                QList<Event> acceptedPrefix = m_store.eventsAfter(batch.conversation, NoSeq);
                acceptedPrefix.append(staged);
                hostTrial.applyAll(acceptedPrefix);
                if (!hostTrial.lastError().isEmpty()) {
                    outcomes.last() = Failed{QStringLiteral("host replacement prefix could not be replayed: %1")
                                                 .arg(hostTrial.lastError())};
                    continue;
                }
                const auto currentBody = hostTrial.document().body(replacement->block);
                if (!currentBody) {
                    outcomes.last() = Rejected{Rejected::Reason::BlockMissing, replacement->block.value};
                    continue;
                }
                const auto update = hostTrial.document().createTextUpdate(
                    replacement->block, 0, currentBody->toPlainText().size(), replacement->body);
                if (update.status != DocumentUpdateStatus::Applied || update.update.isEmpty()) {
                    if (update.status == DocumentUpdateStatus::Rejected
                        || update.status == DocumentUpdateStatus::ResourceLimited) {
                        outcomes.last() = Rejected{Rejected::Reason::MalformedPayload, update.detail};
                    } else {
                        outcomes.last() = Failed{update.detail.isEmpty()
                                                     ? QStringLiteral("host replacement conversion is unavailable")
                                                     : update.detail};
                    }
                    continue;
                }
                replacement->documentUpdate = update.update;
            }

            // Trial the complete document update on disposable state before any
            // canonical append. The bounded validator already represents the
            // accepted log prefix, so apply only this candidate event. If an
            // engine rejects or partially applies it, discard that scratch copy;
            // later siblings use the old replay-per-operation path so batch
            // outcomes remain independent and accurate.
            if (validation) {
                validation->apply(event);
                if (!validation->lastError().isEmpty()) {
                    outcomes.last() = Rejected{Rejected::Reason::MalformedPayload,
                                               validation->lastError()};
                    m_validationProjections.remove(validationKey);
                    validation = nullptr;
                } else {
                    working = validation->state();
                    validationAdvanced = true;
                    stagedConversationCreate = stagedConversationCreate
                        || std::holds_alternative<CreateConversation>(event.operation);
                }
            } else {
                ConversationProjection trial = ConversationProjection::throwaway(
                    ProjectionState{}, m_store.createDocument(batch.conversation));
                QList<Event> prefix = m_store.eventsAfter(batch.conversation, NoSeq);
                prefix.append(staged);
                prefix.append(event);
                trial.applyAll(prefix);
                if (!trial.lastError().isEmpty()) {
                    outcomes.last() = Rejected{Rejected::Reason::MalformedPayload, trial.lastError()};
                    continue;
                }
                working = trial.state();
            }
        } catch (const std::exception &error) {
            outcomes.last() = Rejected{Rejected::Reason::MalformedPayload,
                                       QString::fromUtf8(error.what())};
            continue;
        }
        staged.append(event);
    }

    // §7.1: commit all-or-nothing. Anything short of every-operation-applied
    // commits nothing, and the batch is recorded so a retry gets this same
    // answer rather than a fresh evaluation against a world that has moved.
    const bool hostFailed = std::any_of(outcomes.cbegin(), outcomes.cend(), [](const auto &outcome) {
        return std::holds_alternative<Failed>(outcome);
    });
    if (!HostValidator::commits(outcomes) || hostFailed || staged.isEmpty()) {
        if (validationAdvanced)
            m_validationProjections.remove(validationKey);
        const bool refused = std::any_of(outcomes.cbegin(), outcomes.cend(), [](const auto &outcome) {
            return std::holds_alternative<Refusal>(outcome);
        });
        for (auto &outcome : outcomes) {
            if (refused) {
                outcome = Refusal::instance();
            } else if (std::holds_alternative<Applied>(outcome)) {
                outcome = Rejected{Rejected::Reason::BatchAborted, QStringLiteral("batch did not commit")};
            }
        }
        if (const auto failure = m_store.recordBatchOutcome(batch, actor, m_hostClock, outcomes)) {
            return QList<OperationOutcome>(batch.operations.size(), *failure);
        }
        return outcomes;
    }

    const BatchAppend appended = m_store.appendBatch(batch.batchId, actor, staged, m_hostClock);

    // A §7.1 repeat is a success that wrote nothing: keep the original assignments
    // and tell the caller they are already in the log.
    if (appended.repeated()) {
        if (validationAdvanced)
            m_validationProjections.remove(validationKey);
        for (int i = 0; i < appended.assignments.size() && i < outcomes.size(); ++i) {
            outcomes[i] = appended.assignments.at(i);
        }
        return outcomes;
    }

    if (!appended.appended()) {
        if (validationAdvanced)
            m_validationProjections.remove(validationKey);
        if (appended.failure.contains(QStringLiteral("document producer binding conflict"))) {
            return QList<OperationOutcome>(batch.operations.size(), Refusal::instance());
        }
        // The store refused. That is a host failure, not a client conflict: the
        // operations were valid and the client may retry unchanged.
        outcomes.clear();
        const QString why = appended.failure.isEmpty() ? QStringLiteral("appendBatch did not commit")
                                                       : appended.failure;
        qCWarning(lcLocalTransport) << "appendBatch failed; operation batch remains retryable";
        for (int i = 0; i < batch.operations.size(); ++i) {
            outcomes.append(Failed{why});
        }
        return outcomes;
    }

    // Fold the events the store committed, not the ones we submitted: `seq` and
    // `recorded_at` are assigned inside `appendBatch`, so our copies still have
    // `seq == 0`. Folding those writes a projection whose sequence numbers are all
    // zero, and the divergence only shows up later as "replay disagrees with live".
    //
    // Through the cache rather than into a projection of our own, so the host and any read
    // model in this process share one answer. T-204 is where the second copy would otherwise
    // have appeared.
    m_cache->apply(batch.conversation, appended.committed);
    if (!m_cache->lastError().isEmpty()) {
        // History is already committed: acknowledge it and let the cache rebuild itself from
        // verified history on next use — `LogCache::apply` has already thrown the damaged
        // projection away. Never ask the caller to undo a durable edit.
        qCWarning(lcLocalTransport) << "projection update failed after canonical history commit";
        m_validationProjections.remove(validationKey);
    }
    if (stagedConversationCreate
        || (validation && validation->appliedSeq() != m_store.lastSeq(batch.conversation))) {
        // EventStore stamps recorded_at at commit. The provisional Create event
        // carried zero, so its createdAt cache field is intentionally rebuilt on
        // the next candidate rather than retained with a known mismatch.
        m_validationProjections.remove(validationKey);
    }

    // Replace the provisional `Applied`s with the sequence numbers the store
    // actually assigned. A repeat batch (§7.1) hands back the original
    // assignments rather than re-evaluating, so this is the same either way.
    for (int i = 0; i < appended.assignments.size() && i < outcomes.size(); ++i) {
        outcomes[i] = appended.assignments.at(i);
    }

    // Only now does the live projection move. The store committed first, so a
    // crash between the two loses a cache update rather than a log write.

    announceAppended(batch.conversation, appended.firstSeq, appended.lastSeq);
    return outcomes;
}

void LocalTransport::announceAppended(const ConversationId &conversation, Seq firstSeq, Seq lastSeq)
{
    if (m_subscriptions.isEmpty()) {
        return;
    }
    const auto index = m_subscriptions.indexOf(conversation);
    if (index < 0) {
        return;
    }

    // Only tell a subscriber about what it has not already been told. A
    // subscriber that received everything from seq 1 has no use for a second
    // copy, and re-sending would make stage 5's reconnect sweep ambiguous.
    const Seq alreadyDelivered = m_delivered.value(conversation.value, NoSeq);
    if (lastSeq <= alreadyDelivered) {
        return;
    }

    const Seq fromSeq = alreadyDelivered == NoSeq ? Seq(1) : Seq(alreadyDelivered.value + 1);
    if (fromSeq > lastSeq) {
        return;
    }

    const QList<Event> events = m_store.eventsAfter(conversation, Seq(fromSeq.value - 1));
    const std::optional<HistoryHash> hash = m_store.historyHashAt(conversation, lastSeq);

    m_delivered[conversation.value] = lastSeq;
    Q_EMIT operationsDelivered(conversation, fromSeq, lastSeq, events, hash.value_or(HistoryHash{}));
}

void LocalTransport::submit(const OperationBatch &batch)
{
    if (!m_store.isOpen()) {
        Q_EMIT batchResolved(batch.conversation,
                             batch.batchId,
                             QList<OperationOutcome>(batch.operations.size(), Failed{QStringLiteral("store is not open")}));
        return;
    }

    const QList<OperationOutcome> outcomes = admit(batch, m_actor);
    Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
}

void LocalTransport::requestOperations(const ConversationId &conversation,
                                       Seq afterSeq,
                                       const HistoryExpectation &history)
{
    if (!m_store.isOpen()) {
        return;
    }

    // §9.1: verify before delivering, and do not deliver at all if the caller's
    // belief about the past disagrees with ours. A client that has lost its place
    // must resynchronise from a snapshot or from zero — never by patching over
    // the divergence.
    if (history.verify) {
        const std::optional<HistoryHash> served = m_store.historyHashAt(conversation, afterSeq);
        const HistoryHash ours = served.value_or(HistoryHash{});
        if (ours != history.expected) {
            Q_EMIT historyMismatch(conversation, afterSeq, history.expected, ours);
            return;
        }
    }

    const Seq committed = m_store.committedSeq(conversation);
    if (afterSeq >= committed) {
        // Nothing new. Still emit, so a caller polling for "am I caught up" gets
        // an answer rather than silence.
        Q_EMIT operationsDelivered(conversation,
                                   afterSeq,
                                   afterSeq,
                                   QList<Event>{},
                                   m_store.historyHashAt(conversation, afterSeq).value_or(HistoryHash{}));
        return;
    }

    const QList<Event> events = m_store.eventsAfter(conversation, afterSeq);
    const Seq throughSeq = committed;
    const HistoryHash hash = m_store.historyHashAt(conversation, throughSeq).value_or(HistoryHash{});

    m_delivered[conversation.value] = throughSeq;
    Q_EMIT operationsDelivered(conversation, afterSeq, throughSeq, events, hash);
}

void LocalTransport::subscribe(const ConversationId &conversation, Seq afterSeq,
                               const HistoryExpectation &history)
{
    // The same §9.1 check `requestOperations` makes. A quote that disagrees is not
    // a subscription: the next append would otherwise be delivered onto a past
    // this caller does not hold.
    if (history.verify) {
        const std::optional<HistoryHash> served = m_store.historyHashAt(conversation, afterSeq);
        const HistoryHash ours = served.value_or(HistoryHash{});
        if (ours != history.expected) {
            Q_EMIT historyMismatch(conversation, afterSeq, history.expected, ours);
            return;
        }
    }

    // Idempotent, as the seam requires: subscribing twice must not produce two
    // delivery streams.
    if (m_subscriptions.contains(conversation)) {
        return;
    }
    m_subscriptions.append(conversation);
    m_delivered.insert(conversation.value, afterSeq);
}

void LocalTransport::unsubscribe(const ConversationId &conversation)
{
    m_subscriptions.removeAll(conversation);
    m_delivered.remove(conversation.value);
}

void LocalTransport::publishDraft(const DraftPreview &)
{
    // This transport is one participant talking to the store it also is. There
    // is nobody else in the process to show a preview to, and emitting it here
    // would paint the author's own keystrokes as someone else's. The socket
    // host is where a preview meets another reader. Nothing is written: a
    // draft that reached `event` would be a keystroke in the log.
}

void LocalTransport::withdrawDraft(const ConversationId &, const BlockId &)
{
}

} // namespace Wave
