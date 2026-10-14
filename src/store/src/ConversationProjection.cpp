// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Bind.h"
#include "wave/ConversationProjection.h"
#include "wave/WholeDocumentDocument.h"

#include "wave/Canonical.h"
#include "wave/OrderKeys.h"
#include "wave/Schema.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>

#include <algorithm>
#include <variant>
#include <stdexcept>
#include <QSet>

namespace Wave
{

namespace
{

void checkedExec(QSqlQuery &query)
{
    if (!query.exec()) {
        throw std::runtime_error(query.lastError().text().toStdString());
    }
}

constexpr auto kRootThread = "root";

/// The row every conversation has, spelled once. §4.5.1 and §1.1 both call it
/// `root` and both mean it literally.
ThreadId rootThread()
{
    return ThreadId{QString::fromLatin1(kRootThread)};
}

Seq higher(Seq a, Seq b)
{
    return a.value >= b.value ? a : b;
}

/// Writes only the rows a fold actually changed.
///
/// The alternative — rewriting a whole thread's blocks after every event — is
/// quadratic in the length of the log, and this store's whole reason for existing
/// is that the log can be long. Rows are only ever inserted or updated and never
/// removed: a tombstone is a row with `deleted = 1` (§4.8), and nothing else
/// disappears from a projection.
template<typename T, typename Binder>
void syncRows(QSqlDatabase &db,
              const QByteArray &table,
              const QByteArray &columns,
              const QHash<QString, T> &before,
              const QHash<QString, T> &after,
              Binder bind)
{
    for (auto it = after.cbegin(); it != after.cend(); ++it) {
        if (before.value(it.key()) == it.value()) {
            continue;
        }
        const int fieldCount = int(std::count(columns.cbegin(), columns.cend(), ',')) + 1;
        QStringList placeholders;
        placeholders.reserve(fieldCount);
        for (int i = 0; i < fieldCount; ++i) {
            placeholders.append(QStringLiteral("?"));
        }
        QSqlQuery query(db);
        query.prepare(QStringLiteral("INSERT OR REPLACE INTO %1 (%2) VALUES (%3)")
                          .arg(QString::fromUtf8(table),
                               QString::fromUtf8(columns),
                               placeholders.join(QLatin1Char(','))));
        bind(query, it.key(), it.value());
        checkedExec(query);
    }
}

/// `block_contributor` is keyed by (block_id, actor), so a contributor whose
/// `last_seq` moved is an update rather than a second row. Replacing one block's
/// rows is the simple correct thing, and a projection table is allowed to be
/// rewritten.
void syncContributors(QSqlDatabase &db,
                      const QHash<QString, QList<ContributorProjection>> &before,
                      const QHash<QString, QList<ContributorProjection>> &after)
{
    QSqlQuery query(db);
    for (auto it = after.cbegin(); it != after.cend(); ++it) {
        if (before.value(it.key()) == it.value()) {
            continue;
        }
        query.prepare(QStringLiteral("DELETE FROM block_contributor WHERE block_id = ?"));
        query.addBindValue(it.key());
        checkedExec(query);
        for (const auto &row : it.value()) {
            query.prepare(QStringLiteral(
                "INSERT INTO block_contributor (block_id, actor, first_seq, last_seq)"
                " VALUES (?, ?, ?, ?)"));
            query.addBindValue(it.key());
            query.addBindValue(row.actor.address);
            query.addBindValue(static_cast<qlonglong>(row.firstSeq.value));
            query.addBindValue(static_cast<qlonglong>(row.lastSeq.value));
            checkedExec(query);
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// ProjectionState
// ---------------------------------------------------------------------------

const ThreadProjection *ProjectionState::thread(const ThreadId &id) const
{
    const auto it = threads.constFind(id.value);
    return it == threads.cend() ? nullptr : &it.value();
}

const BlockProjection *ProjectionState::block(const BlockId &id) const
{
    const auto it = blocks.constFind(id.value);
    return it == blocks.cend() ? nullptr : &it.value();
}

const ParticipantProjection *ProjectionState::participant(const Actor &actor) const
{
    const auto it = participants.constFind(actor.address);
    return it == participants.cend() ? nullptr : &it.value();
}

ThreadId ProjectionState::threadIdFor(const std::optional<ThreadId> &parent,
                                      const std::optional<BlockId> &anchor)
{
    // §4.5.1: an anchor names the thread, derived from the block id so replicas
    // agree without coordinating and a reply thread outlives its anchor. Exactly
    // one of the two is non-null (HostValidator enforces §4.5's precondition), so
    // the fallback is a malformed operation rather than a case with a meaning.
    if (anchor) {
        return Canonical::threadIdForAnchor(*anchor);
    }
    if (parent) {
        return *parent;
    }
    return rootThread();
}

QList<BlockId> ProjectionState::threadOrder(const ThreadId &id) const
{
    struct OrderedBlock
    {
        const QString *id;
        const BlockProjection *projection;
    };
    QList<OrderedBlock> rows;
    for (auto it = blocks.cbegin(); it != blocks.cend(); ++it) {
        if (it.value().thread == id) {
            rows.append(OrderedBlock{&it.key(), &it.value()});
        }
    }
    // Schema §1.5: `ORDER BY sort_key, block_id COLLATE BINARY`. The tiebreak is not
    // decoration — §1.2 requires `(sort_key, block_id)` to be a total order so two
    // replicas cannot disagree about where equal keys put a block.
    // Keep references into the immutable hash while sorting. Resolving each id
    // back through QHash inside the O(n log n) comparator was also measured hot.
    // No mutation or detachment can invalidate these pointers before the sort ends.
    std::sort(rows.begin(), rows.end(), [](const OrderedBlock &a, const OrderedBlock &b) {
        const auto &lhs = *a.projection;
        const auto &rhs = *b.projection;
        if (lhs.sortKey != rhs.sortKey) {
            return lhs.sortKey < rhs.sortKey;
        }
        return *a.id < *b.id;
    });

    QList<BlockId> ordered;
    ordered.reserve(rows.size());
    for (const OrderedBlock &row : rows) {
        ordered.append(BlockId{*row.id});
    }
    return ordered;
}

QList<ThreadId> ProjectionState::visibleThreads() const
{
    QList<ThreadId> ids;
    ids.reserve(threads.size());
    for (auto it = threads.cbegin(); it != threads.cend(); ++it) {
        ids.append(it.value().id);
    }
    // §4.8: an emptied thread is discarded by the read model. The row survives,
    // because a live anchor may still name it and §1.4's tombstone policy exists
    // so anchored things keep resolving.
    std::sort(ids.begin(), ids.end(), [](const ThreadId &a, const ThreadId &b) {
        return a.value < b.value;
    });
    ids.erase(std::remove_if(ids.begin(), ids.end(), [this](const ThreadId &id) {
                  return threadOrder(id).isEmpty();
              }),
              ids.end());
    return ids;
}

bool ProjectionState::wouldCycle(const BlockId &moved, const ThreadId &target) const
{
    ThreadId at = target;
    QSet<QString> visited;
    while (!at.isNull()) {
        if (visited.contains(at.value)) {
            return true; // already malformed structure: never extend a cycle
        }
        visited.insert(at.value);
        const ThreadProjection *parent = thread(at);
        if (!parent || !parent->anchorBlock) {
            return false;
        }
        if (*parent->anchorBlock == moved) {
            return true;
        }
        const BlockProjection *anchor = block(*parent->anchorBlock);
        if (!anchor) {
            return false;
        }
        at = anchor->thread;
    }
    return false;
}

QByteArray ProjectionState::resolveIntent(const ThreadId &thread,
                                          const std::optional<InsertIntent> &intent) const
{
    // The overwhelmingly common insertion is at the end of a thread. Sorting
    // every existing block just to find its greatest key turns a long stream of
    // appends into repeated O(n log n) work. The total order's block-id tiebreak
    // does not affect the final key when sort keys tie, so a scan for the greatest
    // sort key preserves the exact key selected by threadOrder().
    if (!intent || intent->kind() == InsertIntent::Kind::End) {
        std::optional<QByteArray> greatest;
        for (auto it = blocks.cbegin(); it != blocks.cend(); ++it) {
            if (it.value().thread != thread)
                continue;
            const QByteArray candidate = it.value().sortKey.bytes();
            if (!greatest || *greatest < candidate)
                greatest = candidate;
        }
        return greatest ? OrderKeys::between(*greatest, QByteArray()) : OrderKeys::first();
    }

    const QList<BlockId> ordered = threadOrder(thread);
    if (ordered.isEmpty()) {
        return OrderKeys::first();
    }
    const auto keyOf = [this, &ordered](qsizetype at) {
        return blocks.constFind(ordered.at(at).value).value().sortKey.bytes();
    };

    const qsizetype at = ordered.indexOf(intent->neighbour());
    // §4.5.2 requires the named block to exist in the same thread and not be
    // deleted; HostValidator rejects it at admission. The fallbacks here exist so
    // that the fold stays total on a state built by something other than the
    // store, and they are deterministic, which is all purity requires.
    const BlockProjection *named = at >= 0 ? block(intent->neighbour()) : nullptr;
    if (named == nullptr || named->deleted || named->thread != thread) {
        return OrderKeys::between(keyOf(ordered.size() - 1), QByteArray());
    }
    if (intent->kind() == InsertIntent::Kind::After) {
        return OrderKeys::between(keyOf(at), at + 1 < ordered.size() ? keyOf(at + 1) : QByteArray());
    }
    return OrderKeys::between(at > 0 ? keyOf(at - 1) : QByteArray(), keyOf(at));
}

// ---------------------------------------------------------------------------
// The fold
// ---------------------------------------------------------------------------

ProjectionState fold(const ProjectionState &before, const Event &event)
{
    ProjectionState after = before;
    const Seq seq = event.seq;
    // §5: the high-water mark is the highest applied seq, not an independent field.
    after.seqHighWater = higher(after.seqHighWater, seq);
    after.committedSeq = higher(after.committedSeq, seq);

    std::visit(
        [&after, &event, seq](const auto &payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, CreateConversation>) {
                // §4.1: identity is created here and never changed again (schema §0
                // rule 2). `recorded_at` is the host clock, which §2 makes the
                // authoritative one — a creation time from a client clock would put
                // a conversation in the wrong order in any list sorted by date.
                after.conversation = payload.conversation;
                after.host = payload.host;
                after.creator = event.actor;
                after.createdAt = event.recordedAt;
                after.title = payload.title;
                after.threads.insert(rootThread().value,
                                     ThreadProjection{rootThread(), std::nullopt, seq});
                after.participants.insert(
                    event.actor.address,
                    ParticipantProjection{event.actor, Role::Owner, seq, std::nullopt});
            } else if constexpr (std::is_same_v<T, RenameConversation>) {
                // §4.2: last write wins by seq. Renaming is not concurrently
                // editable and does not pretend to be.
                after.title = payload.title;
            } else if constexpr (std::is_same_v<T, AddParticipant>) {
                // §4.3 replay is "idempotent by (participant): re-adding sets the role
                // again". `joined_seq` therefore tracks the *latest* join, and a
                // re-add revives the row by clearing `left_seq` — the schema keeps
                // one row per (conversation, actor), so the history of leaving is
                // overwritten by the fact of returning, which is what a member means.
                after.participants.insert(payload.participant.address,
                                          ParticipantProjection{payload.participant,
                                                               payload.role,
                                                               seq,
                                                               std::nullopt});
            } else if constexpr (std::is_same_v<T, RemoveParticipant>) {
                auto it = after.participants.find(payload.participant.address);
                if (it == after.participants.end()) {
                    // §4.4 requires a current member, so the store never admits this.
                    // Recording it anyway keeps the fold total; the role is a
                    // placeholder for a membership that never existed.
                    after.participants.insert(payload.participant.address,
                                              ParticipantProjection{payload.participant,
                                                                   Role::Participant,
                                                                   seq,
                                                                   Seq{seq.value}});
                } else {
                    it->leftSeq = seq;
                }
            } else if constexpr (std::is_same_v<T, InsertBlock>) {
                const ThreadId threadId =
                    ProjectionState::threadIdFor(payload.parentThread, payload.anchorBlock);
                if (!after.threads.contains(threadId.value)) {
                    // §4.5.1: the reply thread for an anchor is created implicitly.
                    after.threads.insert(threadId.value,
                                         ThreadProjection{threadId, payload.anchorBlock, seq});
                }
                BlockProjection row;
                row.id = payload.block;
                row.thread = threadId;
                row.sortKey = SortKey::adoptAsHostGenerated(
                    after.resolveIntent(threadId, payload.positionIntent));
                row.body = payload.body;
                row.bodyFormat = payload.bodyFormat;
                row.attrsJson = Canonical::attrsJson(payload.attrs);
                // §4.5: "Authors come from the log, not from the block."
                row.author = event.actor;
                row.revision = FirstRevision;
                row.deleted = false;
                row.createdSeq = seq;
                row.lastChangedSeq = seq;
                after.blocks.insert(payload.block.value, row);
                after.contributors.insert(payload.block.value,
                                          QList<ContributorProjection>{
                                              ContributorProjection{event.actor, seq, seq}});
            } else if constexpr (std::is_same_v<T, ReplaceBody>) {
                auto it = after.blocks.find(payload.block.value);
                if (it != after.blocks.end()) {
                    it->body = payload.body;
                    it->bodyFormat = payload.bodyFormat;
                    // §4.6: increments revision, updates last_changed_seq, folds the
                    // actor into the contributor set. Nothing else moves: a body is
                    // not a place in a thread.
                    it->revision = Revision{it->revision.value + 1};
                    it->lastChangedSeq = seq;
                }
                auto &list = after.contributors[payload.block.value];
                auto existing =
                    std::find_if(list.begin(), list.end(), [&event](const ContributorProjection &row) {
                        return row.actor == event.actor;
                    });
                if (existing == list.cend()) {
                    list.append(ContributorProjection{event.actor, seq, seq});
                } else {
                    existing->lastSeq = seq;
                }
            } else if constexpr (std::is_same_v<T, ApplyDelta>) {
                auto it = after.blocks.find(payload.block.value);
                if (it != after.blocks.end()) {
                    it->revision = Revision{it->revision.value + 1};
                    it->lastChangedSeq = seq;
                }
                auto &list = after.contributors[payload.block.value];
                auto existing = std::find_if(list.begin(), list.end(), [&event](const ContributorProjection &row) {
                    return row.actor == event.actor;
                });
                if (existing == list.cend()) list.append(ContributorProjection{event.actor, seq, seq});
                else existing->lastSeq = seq;
                if (payload.reply) {
                    const ReplyMutation &reply = *payload.reply;
                    const ThreadId threadId = ProjectionState::threadIdFor(std::nullopt, payload.block);
                    auto thread = after.threads.find(threadId.value);
                    if (thread == after.threads.end()) {
                        after.threads.insert(threadId.value,
                            ThreadProjection{threadId, payload.block, seq, reply.anchorPosition});
                    } else if (reply.action == ReplyMutationAction::Create) {
                        thread->anchorPosition = reply.anchorPosition;
                    }
                    auto replyBlock = after.blocks.find(reply.block.value);
                    if (reply.action == ReplyMutationAction::Create) {
                        BlockProjection row;
                        row.id = reply.block;
                        row.thread = threadId;
                        row.sortKey = SortKey::adoptAsHostGenerated(
                            after.resolveIntent(threadId, std::nullopt));
                        row.body = reply.body;
                        row.bodyFormat = reply.bodyFormat;
                        row.attrsJson = Canonical::attrsJson(reply.attrs);
                        row.author = event.actor;
                        row.revision = FirstRevision;
                        row.createdSeq = seq;
                        row.lastChangedSeq = seq;
                        after.blocks.insert(reply.block.value, row);
                        after.contributors.insert(reply.block.value,
                            QList<ContributorProjection>{ContributorProjection{event.actor, seq, seq}});
                    } else if (replyBlock != after.blocks.end()) {
                        replyBlock->deleted = reply.deleted;
                        replyBlock->lastChangedSeq = seq;
                    }
                }
            } else if constexpr (std::is_same_v<T, MoveBlock>) {
                const ThreadId threadId =
                    ProjectionState::threadIdFor(payload.parentThread, payload.anchorBlock);
                if (!after.threads.contains(threadId.value)) {
                    after.threads.insert(threadId.value,
                                         ThreadProjection{threadId, payload.anchorBlock, seq});
                }
                auto it = after.blocks.find(payload.block.value);
                if (it != after.blocks.end()) {
                    it->thread = threadId;
                    it->sortKey =
                        SortKey::adoptAsHostGenerated(after.resolveIntent(threadId, payload.positionIntent));
                    // §4.7: revision is deliberately NOT incremented. A move changes
                    // structure, and conflating the two would make an unrelated
                    // concurrent body edit collide with a move. Author, body and
                    // contributors are untouched for the same reason.
                    it->lastChangedSeq = seq;
                }
            } else if constexpr (std::is_same_v<T, SetDeleted>) {
                auto it = after.blocks.find(payload.block.value);
                if (it != after.blocks.end()) {
                    it->deleted = payload.deleted;
                    // §4.8: content is retained, not erased. That is what lets anything
                    // anchored to the block keep resolving, and it is what makes the
                    // inverse a flag flip.
                    it->lastChangedSeq = seq;
                }
            }
        },
        event.operation);

    return after;
}

// ---------------------------------------------------------------------------
// ConversationProjection
// ---------------------------------------------------------------------------

QList<QByteArray> ConversationProjection::projectionTables()
{
    // Schema §1.4's five projection tables. `conversation` is absent because it is
    // identity, not a projection; `event` is absent because it is canonical.
    return {QByteArrayLiteral("conversation_state"),
            QByteArrayLiteral("thread"),
            QByteArrayLiteral("block"),
            QByteArrayLiteral("block_contributor"),
            QByteArrayLiteral("participant")};
}

ConversationProjection::ConversationProjection(QSqlDatabase database,
                                             ProjectionState state,
                                             std::unique_ptr<Document> document)
    : m_database(std::move(database))
    , m_live(m_database.isValid())
    , m_state(std::move(state))
    , m_document(document ? std::move(document) : std::make_unique<WholeDocumentDocument>())
{
    rebuildDocument(m_state);
}

ConversationProjection ConversationProjection::throwaway(ProjectionState state,
                                                           std::unique_ptr<Document> document)
{
    return ConversationProjection(QSqlDatabase(), std::move(state), std::move(document));
}

ProjectionState ConversationProjection::replayTo(const EventStore &store,
                                                const ConversationId &conversation,
                                                Seq toSeq)
{
    // §9.2: the projection as of any seq, without touching the live one. There is
    // no connection, no transaction and no statement here that writes anything —
    // the live projection is unharmed because there is nothing here that could
    // reach it.
    ProjectionState state;
    for (const auto &event : store.eventsAfter(conversation, NoSeq)) {
        if (event.seq.value > toSeq.value) {
            break;
        }
        state = fold(state, event);
    }
    return state;
}

ProjectionState ConversationProjection::applyUnchecked(const Event &event)
{
    const ProjectionState before = m_state;
    m_state = fold(before, event);
    applyDocumentEvent(before, event);
    if (const auto *delta = std::get_if<ApplyDelta>(&event.operation)) {
        const auto body = m_document->body(delta->block);
        auto row = m_state.blocks.find(delta->block.value);
        // Inline spans are event-derived typed runs over the stable body
        // payload format. `block.apply_delta` does not replace that protocol
        // field; only insert/replace_body can change body_format.
        if (body && row != m_state.blocks.end())
            row->body = body->toPlainText();
    }
    if (!m_live) {
        return m_state;
    }

    auto &db = m_database;
    syncRows(db,
             QByteArrayLiteral("thread"),
             QByteArrayLiteral("thread_id, conversation_id, anchor_block_id, anchor_position, created_seq"),
             before.threads,
             m_state.threads,
             [this](QSqlQuery &query, const QString &, const ThreadProjection &row) {
                 query.addBindValue(row.id.value);
                 query.addBindValue(m_state.conversation.value);
                 if (row.anchorBlock) {
                     query.addBindValue(row.anchorBlock->value);
                 } else {
                     query.addBindValue(QVariant());
                 }
                 if (row.anchorPosition.isNull())
                     query.addBindValue(QVariant());
                 else
                     query.addBindValue(QString::fromLatin1(row.anchorPosition.token()));
                 query.addBindValue(static_cast<qlonglong>(row.createdSeq.value));
             });

    syncRows(db,
             QByteArrayLiteral("block"),
             QByteArrayLiteral("block_id, conversation_id, thread_id, sort_key, body, body_format,"
                               " attrs, author, revision, deleted, created_seq, last_changed_seq"),
             before.blocks,
             m_state.blocks,
             [this](QSqlQuery &query, const QString &, const BlockProjection &row) {
                 query.addBindValue(row.id.value);
                 query.addBindValue(m_state.conversation.value);
                 query.addBindValue(row.thread.value);
                 query.addBindValue(QString::fromUtf8(row.sortKey.bytes()));
                 bindText(query, row.body);
                 bindText(query, row.bodyFormat.id());
                 query.addBindValue(QString::fromUtf8(row.attrsJson));
                 query.addBindValue(row.author.address);
                 query.addBindValue(static_cast<qlonglong>(row.revision.value));
                 query.addBindValue(row.deleted ? 1 : 0);
                 query.addBindValue(static_cast<qlonglong>(row.createdSeq.value));
                 query.addBindValue(static_cast<qlonglong>(row.lastChangedSeq.value));
             });

    syncContributors(db, before.contributors, m_state.contributors);

    syncRows(db,
             QByteArrayLiteral("participant"),
             QByteArrayLiteral("conversation_id, actor, role, joined_seq, left_seq"),
             before.participants,
             m_state.participants,
             [this](QSqlQuery &query, const QString &, const ParticipantProjection &row) {
                 query.addBindValue(m_state.conversation.value);
                 query.addBindValue(row.actor.address);
                 query.addBindValue(roleId(row.role));
                 query.addBindValue(static_cast<qlonglong>(row.joinedSeq.value));
                 if (row.leftSeq) {
                     bindOptionalSeq(query, row.leftSeq);
                 } else {
                     query.addBindValue(QVariant());
                 }
             });

    writeConversationState();
    return m_state;
}

void ConversationProjection::applyDocumentEvent(const ProjectionState &before, const Event &event)
{
    std::visit([this, &before](const auto &payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, InsertBlock>) {
            QString error;
            const auto body = BlockBody::fromCanonicalBody(payload.bodyFormat,
                                                           payload.body, &error);
            if (!body)
                throw std::runtime_error(error.toStdString());
            m_document->createBlock(payload.block, *body, FirstRevision);
        } else if constexpr (std::is_same_v<T, ReplaceBody>) {
            const BlockProjection *previous = before.block(payload.block);
            if (!previous)
                return;
            if (payload.documentUpdate) {
                const DocumentUpdateResult result = m_document->applyAcceptedUpdate(
                    payload.block, *payload.documentUpdate);
                if (result.status != DocumentUpdateStatus::Applied)
                    throw std::runtime_error("Document rejected an accepted converted block.replace_body event");
                return;
            }
            QString error;
            const auto body = BlockBody::fromCanonicalBody(payload.bodyFormat,
                                                           payload.body, &error);
            if (!body)
                throw std::runtime_error(error.toStdString());
            const BodyWriteResult result = m_document->setBody(payload.block, previous->revision, *body);
            if (result != BodyWriteResult::Written)
                throw std::runtime_error("Document rejected an accepted block.replace_body event");
        } else if constexpr (std::is_same_v<T, ApplyDelta>) {
            if (payload.format) {
                const DocumentUpdateResult result = m_document->applyFormatMutation(payload.block, *payload.format);
                if (result.status != DocumentUpdateStatus::Applied)
                    throw std::runtime_error("Document rejected an accepted block.apply_delta format mutation");
                return;
            }
            const ReplyMutation *reply = payload.reply ? &*payload.reply : nullptr;
            AnchorResolution beforeResolution = AnchorStatus::Stale;
            if (reply) {
                const ThreadId threadId = ProjectionState::threadIdFor(std::nullopt, payload.block);
                const ThreadProjection *thread = before.thread(threadId);
                const BlockProjection *replyBlock = before.block(reply->block);
                if (reply->action == ReplyMutationAction::Create) {
                    if (reply->anchorPosition.isNull() || replyBlock
                        || (thread && !thread->anchorPosition.isNull()))
                        throw std::runtime_error("invalid atomic reply creation structure");
                    beforeResolution = m_document->resolveAnchor(payload.block, reply->anchorPosition);
                    if (beforeResolution != AnchorResolution{AnchorStatus::Detached})
                        throw std::runtime_error("reply marker is already present or its position is stale");
                } else {
                    if (!thread || thread->anchorPosition != reply->anchorPosition || !replyBlock
                        || replyBlock->thread != threadId || replyBlock->deleted == reply->deleted)
                        throw std::runtime_error("reply marker compensation conflicts with projected state");
                    beforeResolution = m_document->resolveAnchor(payload.block, reply->anchorPosition);
                    if (replyBlock->deleted) {
                        if (beforeResolution != AnchorResolution{AnchorStatus::Detached})
                            throw std::runtime_error("deleted reply marker is not detached");
                    } else if (!std::holds_alternative<ResolvedOffset>(beforeResolution)) {
                        throw std::runtime_error("reply marker is not resolved before compensation");
                    }
                }
            }
            const DocumentUpdateResult result = m_document->applyAcceptedUpdate(payload.block, payload.update);
            if (result.status != DocumentUpdateStatus::Applied)
                throw std::runtime_error("Document rejected an accepted block.apply_delta event");
            if (reply) {
                m_document->rememberAnchorPosition(payload.block, reply->anchorPosition);
                const AnchorResolution afterResolution = m_document->resolveAnchor(payload.block, reply->anchorPosition);
                const bool shouldResolve = reply->action == ReplyMutationAction::Create || !reply->deleted;
                if (shouldResolve != std::holds_alternative<ResolvedOffset>(afterResolution))
                    throw std::runtime_error("reply marker update and structural mutation are not atomic");
                if (reply->action == ReplyMutationAction::Create) {
                    QString error;
                    const auto body = BlockBody::fromCanonicalBody(reply->bodyFormat,
                                                                   reply->body, &error);
                    if (!body)
                        throw std::runtime_error(error.toStdString());
                    m_document->createBlock(reply->block, *body, FirstRevision);
                }
            }
        }
    }, event.operation);
}

void ConversationProjection::rebuildDocument(const ProjectionState &state)
{
    m_document->clear();
    for (auto it = state.blocks.cbegin(); it != state.blocks.cend(); ++it) {
        const BlockProjection &block = it.value();
        QString error;
        const auto body = BlockBody::fromCanonicalBody(block.bodyFormat, block.body, &error);
        if (!body)
            throw std::runtime_error(error.toStdString());
        m_document->createBlock(block.id, *body, block.revision);
    }
}

ProjectionState ConversationProjection::apply(const Event &event)
{
    return applyAll({event});
}

ProjectionState ConversationProjection::applyAll(const QList<Event> &events)
{
    m_error.clear();
    const ProjectionState before = m_state;
    if (m_live && !m_database.transaction()) {
        m_error = m_database.lastError().text();
        return m_state;
    }
    try {
        for (const auto &event : events) {
            applyUnchecked(event);
        }
        if (m_live && !m_database.commit()) {
            throw std::runtime_error(m_database.lastError().text().toStdString());
        }
    } catch (const std::exception &error) {
        if (m_live) {
            m_database.rollback();
        }
        m_state = before;
        rebuildDocument(before);
        m_error = QString::fromUtf8(error.what());
    }
    return m_state;
}

bool ConversationProjection::rebuild(const EventStore &store, const ConversationId &conversation)
{
    return rebuildImpl(store, conversation, true);
}

bool ConversationProjection::rebuildInTransaction(
    const EventStore &store, const ConversationId &conversation)
{
    return rebuildImpl(store, conversation, false);
}

bool ConversationProjection::rebuildImpl(const EventStore &store,
                                           const ConversationId &conversation,
                                           bool manageTransaction)
{
    m_error.clear();
    if (!m_live) {
        m_error = QStringLiteral("cannot materialise a throwaway projection");
        return false;
    }
    if (const auto broken = store.historyBreakpoint(conversation)) {
        m_error = QStringLiteral("history does not verify at seq %1").arg(broken->value);
        return false;
    }
    if (manageTransaction && !m_database.transaction()) {
        m_error = m_database.lastError().text();
        return false;
    }
    const ProjectionState before = m_state;
    try {
        QSqlQuery query(m_database);
        // Only this conversation's caches are replaced. Event and receipt rows
        // remain intact; deleting a cache cannot alter the durable frontier.
        query.prepare(QStringLiteral("DELETE FROM block_contributor WHERE block_id IN"
                                     " (SELECT block_id FROM block WHERE conversation_id = ?)"));
        query.addBindValue(conversation.value);
        checkedExec(query);
        for (const auto &table : projectionTables()) {
            if (table == QByteArrayLiteral("block_contributor")) {
                continue;
            }
            query.prepare(QStringLiteral("DELETE FROM %1 WHERE conversation_id = ?")
                              .arg(QString::fromUtf8(table)));
            query.addBindValue(conversation.value);
            checkedExec(query);
        }
        m_state = ProjectionState();
        m_document->clear();
        for (const auto &event : store.eventsAfter(conversation, NoSeq)) {
            applyUnchecked(event);
        }
        if (manageTransaction && !m_database.commit()) {
            throw std::runtime_error(m_database.lastError().text().toStdString());
        }
    } catch (const std::exception &error) {
        if (manageTransaction)
            m_database.rollback();
        m_state = before;
        rebuildDocument(before);
        m_error = QString::fromUtf8(error.what());
        return false;
    }
    return true;
}

void ConversationProjection::writeConversationState()
{
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT INTO conversation_state (conversation_id, title, seq_high_water, committed_seq)"
        " VALUES (?, ?, ?, ?)"
        " ON CONFLICT(conversation_id) DO UPDATE SET title = excluded.title,"
        " seq_high_water = excluded.seq_high_water, committed_seq = MAX(committed_seq, excluded.committed_seq)"));
    query.addBindValue(m_state.conversation.value);
    bindText(query, m_state.title);
    query.addBindValue(static_cast<qlonglong>(m_state.seqHighWater.value));
    query.addBindValue(static_cast<qlonglong>(m_state.committedSeq.value));
    checkedExec(query);
}

} // namespace Wave
