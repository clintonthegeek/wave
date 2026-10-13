// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/HostValidator.h"

#include "wave/Canonical.h"

#include <algorithm>
#include <QRegularExpression>
#include <QUrl>

namespace Wave
{

namespace
{

/// §7.3's one refusal, reached from every authorisation failure. There is no
/// parameter on this function on purpose: a call site that wanted to explain
/// itself could not.
OperationOutcome denied()
{
    return OperationOutcome{Refusal::instance()};
}

/// A precondition that §4.0 and §7.1 both classify as a rejection: the actor was
/// entitled, the operation was simply wrong.
OperationOutcome rejectedOutcome(Rejected::Reason reason, const QString &detail)
{
    return OperationOutcome{Rejected{reason, detail}};
}

bool identifiersWellFormed(const Operation &operation)
{
    const bool actorOk = std::visit(
        [](const auto &payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, AddParticipant> || std::is_same_v<T, RemoveParticipant>) {
                return Canonical::isWellFormed(payload.participant);
            } else {
                return true;
            }
        },
        operation);

    const bool blockOk = std::visit(
        [](const auto &payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, InsertBlock> || std::is_same_v<T, ReplaceBody>
                          || std::is_same_v<T, ApplyDelta>
                          || std::is_same_v<T, MoveBlock> || std::is_same_v<T, SetDeleted>) {
                if (!Canonical::isWellFormed(payload.block))
                    return false;
                if constexpr (std::is_same_v<T, ApplyDelta>)
                    return !payload.reply || Canonical::isWellFormed(payload.reply->block);
                return true;
            } else {
                return true;
            }
        },
        operation);

    return actorOk && blockOk;
}

bool deltaEnvelopeWellFormed(const QByteArray &wrapped)
{
    if (!wrapped.startsWith("wdlt1:") || wrapped.size() <= 6 || wrapped.size() > 1398108)
        return false;
    const QByteArray suffix = wrapped.mid(6);
    const QByteArray decoded = QByteArray::fromBase64(
        suffix, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    return !decoded.isEmpty() && decoded.size() <= 1048576
        && decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) == suffix;
}

} // namespace

// ---------------------------------------------------------------------------
// Roles
// ---------------------------------------------------------------------------

bool HostValidator::mayWriteBlocks(const ProjectionState &state, const Actor &actor)
{
    // §3.1: `owner` and `participant` may append, move and replace. `reader` may
    // only read. A non-member has no row that says otherwise, so it fails here too.
    const auto *row = state.participant(actor);
    if (row == nullptr || !row->isMember()) {
        return false;
    }
    return row->role == Role::Owner || row->role == Role::Participant;
}

bool HostValidator::mayAdminister(const ProjectionState &state, const Actor &actor)
{
    // §3.1: `owner` is the grant-issuing role, and membership and renaming are its
    // alone.
    return state.isOwner(actor);
}

// ---------------------------------------------------------------------------
// Placement, shared by insert and move
// ---------------------------------------------------------------------------

OperationOutcome HostValidator::checkPlacement(const std::optional<ThreadId> &parentThread,
                                               const std::optional<BlockId> &anchorBlock,
                                               const std::optional<InsertIntent> &intent,
                                               const ProjectionState &state,
                                               ThreadId *resolvedThread)
{
    // §4.5: "Exactly one of `parent_thread_id` / `anchor_block_id` MUST be
    // non-null." Neither leaves the block with no thread; both leaves it with two,
    // and two threads is not a state this protocol has.
    //
    // `Rejected::Reason` has no member for "you named two", and adding one to a
    // header T-003 froze is not this task's business, so both failures land on
    // `AmbiguousTarget` with the detail saying which. The alternative — reusing
    // `ThreadMissing` — would be a false statement about a block that named two
    // threads perfectly well.
    if (parentThread.has_value() == anchorBlock.has_value()) {
        return rejectedOutcome(Rejected::Reason::AmbiguousTarget,
                               parentThread ? QStringLiteral("both parent_thread_id and "
                                                             "anchor_block_id are non-null")
                                            : QStringLiteral("neither parent_thread_id nor "
                                                             "anchor_block_id is non-null"));
    }

    const ThreadId thread = ProjectionState::threadIdFor(parentThread, anchorBlock);
    if (resolvedThread) {
        *resolvedThread = thread;
    }

    if (parentThread && !state.hasThread(*parentThread)) {
        // §4.5: "If `parent_thread_id` is given, that thread MUST exist."
        return rejectedOutcome(Rejected::Reason::ThreadMissing, parentThread->value);
    }

    if (anchorBlock) {
        const BlockProjection *anchor = state.block(*anchorBlock);
        if (anchor == nullptr) {
            return rejectedOutcome(Rejected::Reason::BlockMissing, anchorBlock->value);
        }
        // §4.5: a tombstoned block MUST NOT be used as a *new* anchor. §4.5.1 is
        // about the other half of the same asymmetry — an already-existing reply
        // thread outlives its anchor — and neither half affects this check, which
        // runs only when an operation asks to *create* a placement in that thread.
        if (anchor->deleted) {
            return rejectedOutcome(Rejected::Reason::BlockDeleted, anchorBlock->value);
        }
    }

    // §4.5.2: "A named block MUST exist in the same thread and MUST NOT be deleted;
    // otherwise the operation is rejected." The named block is a *placement
    // neighbour*, which is a different thing from an anchor and gets a different
    // reason: naming a neighbour that is not there is the intent having gone stale,
    // and saying so is safe because the actor is already entitled to the thread.
    if (intent && intent->namesNeighbour()) {
        const BlockProjection *named = state.block(intent->neighbour());
        if (named == nullptr) {
            return rejectedOutcome(Rejected::Reason::NamedBlockMissing,
                                   intent->neighbour().value);
        }
        if (named->deleted) {
            return rejectedOutcome(Rejected::Reason::NamedBlockMissing,
                                   QStringLiteral("named block is deleted"));
        }
        if (named->thread != thread) {
            return rejectedOutcome(Rejected::Reason::NamedBlockMissing,
                                   QStringLiteral("named block is in a different thread"));
        }
    }

    return OperationOutcome{Applied{NoSeq}};
}

// ---------------------------------------------------------------------------
// Per-operation preconditions
// ---------------------------------------------------------------------------

OperationOutcome HostValidator::validateCreate(const CreateConversation &payload,
                                               const Actor &actor,
                                               const ProjectionState &state)
{
    Q_UNUSED(state)
    // §4.1: "The actor MUST be authenticated." Authentication is a transport fact,
    // and §0 rule 3 makes it the transport's to establish; a null actor is the one
    // case this class can see.
    if (actor.isNull()) {
        return denied();
    }
    if (!Canonical::isWellFormed(payload.conversation) || !Canonical::isWellFormed(payload.host)) {
        return rejectedOutcome(Rejected::Reason::MalformedIdentifier,
                               QStringLiteral("conversation_id or host is not well formed"));
    }
    // §4.1: "`conversation_id` MUST be well-formed and its `@host` MUST equal the
    // accepting host." A host mismatch is a rejection, not a refusal: the actor is
    // entitled to be talking to this host, the request just names the wrong one, and
    // the error says nothing about a conversation's existence.
    if (payload.conversation.hostSuffix() != payload.host.domain) {
        return rejectedOutcome(Rejected::Reason::MalformedIdentifier,
                               QStringLiteral("conversation_id host does not match the host field"));
    }
    // §4.1: "The conversation MUST NOT already exist." Replay: "a second `create`
    // for an existing id is a refusal." A refusal, and the reason is not tidiness:
    // creating a conversation with an id somebody already holds is a way to ask
    // whether that id is taken, and §7.3 requires the answer to be the same answer
    // whether it is or is not.
    //
    // The caller states that the conversation exists by filling `state.conversation`
    // in; an empty identity means "this store holds no such conversation", which is
    // the only state in which a create may proceed.
    if (!state.conversation.isNull() && state.conversation == payload.conversation) {
        return denied();
    }
    return OperationOutcome{Applied{NoSeq}};
}

OperationOutcome HostValidator::validateRename(const RenameConversation &payload,
                                               const Actor &actor,
                                               const ProjectionState &state)
{
    Q_UNUSED(payload)
    Q_UNUSED(actor)
    Q_UNUSED(state)
    // §4.2's "Actor holds `owner`" is checked once in `validate`, with every other
    // role check, so that all four refusals come from one line of dispatch.
    return OperationOutcome{Applied{NoSeq}};
}

OperationOutcome HostValidator::validateAddParticipant(const AddParticipant &payload,
                                                       const Actor &actor,
                                                       const ProjectionState &state)
{
    if (!mayAdminister(state, actor)) {
        return denied();
    }
    if (!Canonical::isWellFormed(payload.participant)) {
        return rejectedOutcome(Rejected::Reason::MalformedIdentifier,
                               QStringLiteral("participant is not <username>@<host>"));
    }
    // §4.3: "The conversation MUST have an owner afterwards." Since the only
    // operation that removes an owner is `remove_participant`, and that one is
    // refused, this holds by construction — but a grant of `reader` to the last
    // owner would demote them, and demotion is a removal in all but name. Refused,
    // on §3.1's authority: "A conversation MUST have at least one owner. Removing
    // the last owner MUST be refused." §4.3's own wording ("a precondition") would
    // also support a rejection; the section that states the rule says *refused*, and
    // refusing discloses strictly less.
    if (payload.role != Role::Owner) {
        const ParticipantProjection *row = state.participant(payload.participant);
        if (row != nullptr && row->isMember() && row->role == Role::Owner) {
            const qsizetype owners = [&state] {
                qsizetype count = 0;
                for (auto it = state.participants.cbegin(); it != state.participants.cend(); ++it) {
                    if (it.value().isMember() && it.value().role == Role::Owner) {
                        ++count;
                    }
                }
                return count;
            }();
            if (owners <= 1) {
                return denied();
            }
        }
    }
    return OperationOutcome{Applied{NoSeq}};
}

OperationOutcome HostValidator::validateRemoveParticipant(const RemoveParticipant &payload,
                                                          const Actor &actor,
                                                          const ProjectionState &state)
{
    if (!mayAdminister(state, actor)) {
        return denied();
    }
    if (!Canonical::isWellFormed(payload.participant)) {
        return rejectedOutcome(Rejected::Reason::MalformedIdentifier,
                               QStringLiteral("participant is not <username>@<host>"));
    }
    const ParticipantProjection *row = state.participant(payload.participant);
    if (row == nullptr || !row->isMember()) {
        // §4.4: "The participant MUST be a current member." A rejection, because the
        // actor is an owner of this conversation and already knows its membership —
        // §7.3 permits a rejection to explain itself precisely because of that.
        return rejectedOutcome(Rejected::Reason::NotAMember,
                               QStringLiteral("participant is not a current member"));
    }
    if (row->role != Role::Owner) {
        return OperationOutcome{Applied{NoSeq}};
    }
    const qsizetype owners = [&state] {
        qsizetype count = 0;
        for (auto it = state.participants.cbegin(); it != state.participants.cend(); ++it) {
            if (it.value().isMember() && it.value().role == Role::Owner) {
                ++count;
            }
        }
        return count;
    }();
    if (owners <= 1) {
        // §3.1: "Removing the last owner MUST be refused." See
        // `validateAddParticipant` for why this is a refusal and not a rejection.
        return denied();
    }
    return OperationOutcome{Applied{NoSeq}};
}

OperationOutcome HostValidator::validateInsert(const InsertBlock &payload,
                                               const Actor &actor,
                                               const ProjectionState &state)
{
    Q_UNUSED(actor)
    if (!payload.bodyFormat.isValid()) {
        // §4.5.3: `body_format` is a registered identifier and `text/plain` is a
        // choice, not a default. An unregistered one is a rejection, because §4.0
        // makes an unknown field a rejection and a format is a field.
        return rejectedOutcome(Rejected::Reason::UnregisteredFormat,
                               payload.bodyFormat.id());
    }
    QString bodyError;
    const auto body = BlockBody::fromCanonicalBody(payload.bodyFormat, payload.body, &bodyError);
    if (!body || body->hasUnsupportedNodes()) {
        if (body && body->hasUnsupportedNodes())
            bodyError = QStringLiteral("body contains an unsupported typed node");
        return rejectedOutcome(Rejected::Reason::MalformedPayload, bodyError);
    }
    // §4.0: "`block_id` … MUST NOT already exist (for `insert`)."
    if (state.hasBlock(payload.block)) {
        return rejectedOutcome(Rejected::Reason::BlockAlreadyExists, payload.block.value);
    }
    return checkPlacement(payload.parentThread, payload.anchorBlock, payload.positionIntent,
                          state, nullptr);
}

OperationOutcome HostValidator::validateReplaceBody(const ReplaceBody &payload,
                                                    const Actor &actor,
                                                    const ProjectionState &state)
{
    Q_UNUSED(actor)
    if (payload.documentUpdate)
        return rejectedOutcome(Rejected::Reason::MalformedPayload,
                               QStringLiteral("document_update is host-generated and cannot be submitted"));
    if (!payload.bodyFormat.isValid()) {
        return rejectedOutcome(Rejected::Reason::UnregisteredFormat, payload.bodyFormat.id());
    }
    QString bodyError;
    const auto body = BlockBody::fromCanonicalBody(payload.bodyFormat, payload.body, &bodyError);
    if (!body || body->hasUnsupportedNodes()) {
        if (body && body->hasUnsupportedNodes())
            bodyError = QStringLiteral("body contains an unsupported typed node");
        return rejectedOutcome(Rejected::Reason::MalformedPayload, bodyError);
    }
    const BlockProjection *row = state.block(payload.block);
    // §4.6: "Block MUST exist and MUST NOT be deleted."
    if (row == nullptr) {
        return rejectedOutcome(Rejected::Reason::BlockMissing, payload.block.value);
    }
    if (row->deleted) {
        return rejectedOutcome(Rejected::Reason::BlockDeleted, payload.block.value);
    }
    // §4.6: "`expected_revision` MUST equal the block's current revision." This is
    // the stage-2 conflict mechanism and it is meant to be crude: one editor wins,
    // the other is told, and it is replaced rather than extended at stage 4.
    if (row->revision != payload.expectedRevision) {
        return rejectedOutcome(Rejected::Reason::StaleRevision,
                               QStringLiteral("expected %1, found %2")
                                   .arg(payload.expectedRevision.value)
                                   .arg(row->revision.value));
    }
    return OperationOutcome{Applied{NoSeq}};
}

OperationOutcome HostValidator::validateMove(const MoveBlock &payload,
                                             const Actor &actor,
                                             const ProjectionState &state)
{
    Q_UNUSED(actor)
    const BlockProjection *row = state.block(payload.block);
    if (row == nullptr) {
        return rejectedOutcome(Rejected::Reason::BlockMissing, payload.block.value);
    }
    if (row->deleted) {
        return rejectedOutcome(Rejected::Reason::BlockDeleted, payload.block.value);
    }
    ThreadId thread;
    const OperationOutcome placement =
        checkPlacement(payload.parentThread, payload.anchorBlock, payload.positionIntent, state, &thread);
    if (!std::holds_alternative<Applied>(placement)) {
        return placement;
    }
    // §4.7: "Its thread MUST NOT be one of its own descendants — cycles MUST be
    // refused." Refused, and §4.7 says so in the word: a cycle is a request this
    // conversation cannot answer without describing its own shape, and the constant
    // response is the only thing that does not.
    //
    // §7.1's table lists "cycle in `block.move`" under *rejected*, which is the one
    // place in the two documents that disagrees with §4.7 and §7.3, both of which
    // say refused. The two outvote the one, and refusing is the safe direction.
    const auto *anchor = payload.anchorBlock ? state.block(*payload.anchorBlock) : nullptr;
    if (state.wouldCycle(payload.block, thread)
        || (anchor && (anchor->id == payload.block || state.wouldCycle(payload.block, anchor->thread)))) {
        return denied();
    }
    return OperationOutcome{Applied{NoSeq}};
}

OperationOutcome HostValidator::validateSetDeleted(const SetDeleted &payload,
                                                   const Actor &actor,
                                                   const ProjectionState &state)
{
    Q_UNUSED(actor)
    // §4.8: "Block MUST exist." Nothing else. A tombstone is reversible by
    // construction, and deleting is permitted to a reader's *supervisor* rather than
    // the owner — §3.1 puts block mutation in the participant column, which is where
    // the role check for this operation happens.
    if (!state.hasBlock(payload.block)) {
        return rejectedOutcome(Rejected::Reason::BlockMissing, payload.block.value);
    }
    return OperationOutcome{Applied{NoSeq}};
}

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

OperationOutcome HostValidator::validate(const Operation &operation,
                                         const Actor &actor,
                                         const ProjectionState &state)
{
    if (std::holds_alternative<ApplyDelta>(operation) && !mayWriteBlocks(state, actor)) {
        return denied();
    }
    if (!identifiersWellFormed(operation)) {
        return rejectedOutcome(Rejected::Reason::MalformedIdentifier,
                               QStringLiteral("identifier is not the shape §1.1 requires"));
    }

    return std::visit(
        [&actor, &state](const auto &payload) -> OperationOutcome {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, CreateConversation>) {
                return validateCreate(payload, actor, state);
            } else if constexpr (std::is_same_v<T, RenameConversation>) {
                // §4.2: "Actor holds `owner`." Not being a participant and not being
                // an owner are the same refusal, and §7.3's constant is what keeps
                // them the same.
                if (!mayAdminister(state, actor)) {
                    return denied();
                }
                return validateRename(payload, actor, state);
            } else if constexpr (std::is_same_v<T, AddParticipant>) {
                return validateAddParticipant(payload, actor, state);
            } else if constexpr (std::is_same_v<T, RemoveParticipant>) {
                return validateRemoveParticipant(payload, actor, state);
            } else {
                // §3.1: every remaining operation needs write access to blocks.
                if (!mayWriteBlocks(state, actor)) {
                    return denied();
                }
                if constexpr (std::is_same_v<T, InsertBlock>) {
                    return validateInsert(payload, actor, state);
                } else if constexpr (std::is_same_v<T, ReplaceBody>) {
                    return validateReplaceBody(payload, actor, state);
                } else if constexpr (std::is_same_v<T, MoveBlock>) {
                    return validateMove(payload, actor, state);
                } else if constexpr (std::is_same_v<T, ApplyDelta>) {
                    const auto *row = state.block(payload.block);
                    if (row == nullptr) return rejectedOutcome(Rejected::Reason::BlockMissing, payload.block.value);
                    if (row->deleted) return rejectedOutcome(Rejected::Reason::BlockDeleted, payload.block.value);
                    if (payload.documentEpoch != 1)
                        return rejectedOutcome(Rejected::Reason::MalformedPayload, QStringLiteral("invalid document update envelope"));
                    if (payload.format) {
                        if (!payload.update.isEmpty() || payload.reply)
                            return rejectedOutcome(Rejected::Reason::MalformedPayload, QStringLiteral("format mutation must be format-only"));
                        const FormatMutation &format = *payload.format;
                        static const QRegularExpression uuid(QStringLiteral("^[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}$"));
                        const bool knownAction = format.action == FormatMutationAction::Create
                            || format.action == FormatMutationAction::SetDeleted;
                        const bool knownKind = format.kind == InlineFormatKind::Bold
                            || format.kind == InlineFormatKind::Italic || format.kind == InlineFormatKind::Link;
                        if (!knownAction || !knownKind || !uuid.match(format.spanId).hasMatch())
                            return rejectedOutcome(Rejected::Reason::MalformedPayload, QStringLiteral("invalid format span id"));
                        if (format.action == FormatMutationAction::Create) {
                            const auto targetValid = [&format]() {
                                if (format.kind != InlineFormatKind::Link) return format.target.isNull() || format.target.isEmpty();
                                if (format.target.toUtf8().size() > 2048
                                    || std::any_of(format.target.cbegin(), format.target.cend(),
                                        [](QChar c) { return c.category() == QChar::Other_Control; })) return false;
                                const QUrl url(format.target);
                                return url.isValid() && (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("mailto"));
                            };
                            if (!targetValid() || !format.startBoundary.startsWith("wpos1:") || !format.endBoundary.startsWith("wpos1:"))
                                return rejectedOutcome(Rejected::Reason::MalformedPayload, QStringLiteral("invalid format span fields"));
                        }
                    } else if (!deltaEnvelopeWellFormed(payload.update)) {
                        return rejectedOutcome(Rejected::Reason::MalformedPayload, QStringLiteral("invalid document update envelope"));
                    }
                    if (payload.reply) {
                        const ReplyMutation &reply = *payload.reply;
                        const ThreadId threadId = ProjectionState::threadIdFor(std::nullopt, payload.block);
                        const ThreadProjection *thread = state.thread(threadId);
                        const BlockProjection *replyBlock = state.block(reply.block);
                        if (reply.block == payload.block || reply.anchorPosition.isNull()
                            || !reply.anchorPosition.token().startsWith("wpos2:"))
                            return rejectedOutcome(Rejected::Reason::MalformedPayload,
                                                   QStringLiteral("invalid inline reply marker reference"));
                        if (reply.action == ReplyMutationAction::Create) {
                            if (replyBlock)
                                return rejectedOutcome(Rejected::Reason::BlockAlreadyExists, reply.block.value);
                            if ((thread && thread->anchorBlock != std::optional<BlockId>(payload.block))
                                || (thread && !thread->anchorPosition.isNull()))
                                return rejectedOutcome(Rejected::Reason::DuplicateEvent,
                                                       QStringLiteral("reply thread already has an inline position"));
                            if (!BodyFormat::isRegisteredId(reply.bodyFormat.id()))
                                return rejectedOutcome(Rejected::Reason::UnregisteredFormat, reply.bodyFormat.id());
                            QString bodyError;
                            if (!BlockBody::fromCanonicalBody(reply.bodyFormat, reply.body,
                                                              &bodyError))
                                return rejectedOutcome(Rejected::Reason::MalformedPayload,
                                                       bodyError);
                        } else {
                            if (!thread || thread->anchorBlock != std::optional<BlockId>(payload.block)
                                || thread->anchorPosition != reply.anchorPosition || !replyBlock
                                || replyBlock->thread != threadId)
                                return rejectedOutcome(Rejected::Reason::BlockMissing, reply.block.value);
                            if (replyBlock->deleted == reply.deleted)
                                return rejectedOutcome(Rejected::Reason::StaleRevision,
                                                       QStringLiteral("reply deletion state changed"));
                        }
                    }
                    return OperationOutcome{Applied{NoSeq}};
                } else {
                    return validateSetDeleted(payload, actor, state);
                }
            }
        },
        operation);
}

OperationOutcome HostValidator::validateEncoded(const Actor &actor,
                                                const QString &typeId,
                                                const QByteArray &canonicalPayload,
                                                const ProjectionState &state)
{
    OperationType type = OperationType::CreateConversation;
    if (!Canonical::operationTypeFromId(typeId, &type)) {
        // §4.0. An operation type outside the closed set is not an operation this
        // protocol has, and §4 says the set is closed — which is what makes it
        // implementable twice.
        return rejectedOutcome(Rejected::Reason::MalformedPayload,
                               QStringLiteral("unknown operation type"));
    }
    // §4.9 requires authorization before payload inspection: don't decode an
    // opaque document update for an actor who cannot write this conversation.
    if (type == OperationType::ApplyDelta && !mayWriteBlocks(state, actor)) {
        return denied();
    }
    const auto payload = Canonical::decodePayload(type, canonicalPayload);
    if (!payload) {
        // §4.0, the sentence this function exists for: an unknown field, a missing
        // field, a field of the wrong type or a malformed one-of is *rejected*, not
        // ignored. Note what has not happened — nothing has been read out of those
        // bytes, so this rejection discloses nothing about the conversation.
        return rejectedOutcome(Rejected::Reason::MalformedPayload,
                               QStringLiteral("payload does not match the schema for its type"));
    }
    return validate(*payload, actor, state);
}

QList<OperationOutcome> HostValidator::validateBatch(const OperationBatch &batch,
                                                     const Actor &actor,
                                                     const ProjectionState &state) const
{
    QList<OperationOutcome> outcomes;
    outcomes.reserve(batch.operations.size());

    // The working copy. Each operation that validates is folded in so the next one
    // sees it; an operation that fails leaves the working copy alone, which is what
    // "does not affect its siblings" means when the sibling came *before* it. A
    // sibling after it sees the state as it was, because there is no state to see —
    // and the batch will not commit anyway, since `commits()` is false.
    ProjectionState working = state;
    for (const auto &operation : batch.operations) {
        const OperationOutcome outcome = validate(operation, actor, working);
        outcomes.append(outcome);
        if (std::holds_alternative<Applied>(outcome)) {
            Event event;
            event.conversation = batch.conversation;
            event.actor = actor;
            event.seq = Seq{working.seqHighWater.value + 1};
            event.recordedAt = event.seq.value; // only the shape matters to the fold
            event.operation = operation;
            working = fold(working, event);
        }
    }
    return outcomes;
}

bool HostValidator::commits(const QList<OperationOutcome> &outcomes)
{
    // §7.1: "If **any** operation in the batch fails validation, **none** are
    // committed. The whole batch is rejected." A refusal counts as a failure here,
    // and it does so without contributing any information: the batch's own outcome
    // is `refused`, and the client learns nothing about why.
    return std::none_of(outcomes.cbegin(), outcomes.cend(), [](const OperationOutcome &outcome) {
        return std::holds_alternative<Rejected>(outcome) || std::holds_alternative<Refusal>(outcome);
    });
}

} // namespace Wave
