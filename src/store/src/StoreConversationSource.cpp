// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/StoreConversationSource.h"

#include "wave/Bind.h"
#include "wave/EventStore.h"
#include "wave/LogCache.h"
#include "ConversationSnapshotCodec.h"

#include <algorithm>

#include <QHash>
#include <QSqlError>
#include <QSet>
#include <QSqlQuery>
#include <QVariant>

namespace Wave
{

namespace
{

/// §5's `conversation_state` plus the identity fields, one row per conversation the
/// actor is a *current member* of.
///
/// The `left_seq IS NULL` predicate is §3.1's authorisation read: it is what keeps
/// a conversation the local user has left out of their list. At stage 1 the local
/// user cannot receive events for a conversation they are not in anyway (there is
/// no server), but the predicate is written as the rule rather than left to
/// assumption, because T-206 turns it into a security property.
const QByteArray kListQuery = QByteArrayLiteral(
    "SELECT c.id, s.title, s.seq_high_water\n"
    "FROM conversation AS c\n"
    "JOIN conversation_state AS s ON s.conversation_id = c.id\n"
    "WHERE EXISTS (SELECT 1 FROM participant AS p\n"
    "              WHERE p.conversation_id = c.id AND p.actor = ?1 AND p.left_seq IS NULL)\n"
    // §3.3's ordering: unread count descending, then high-water mark. The unread
    // count is not available as a column here because `read_state` lives in
    // local.db and this connection has only wave.db — see the note at the top of
    // `conversations()`. The high-water mark is the tiebreak instead, which is
    // what the spec's own second ORDER BY term is for.
    "ORDER BY s.seq_high_water DESC, c.id COLLATE BINARY ASC");

/// Every current member of `ids`, in one query.
const QByteArray kParticipantsQuery = QByteArrayLiteral(
    "SELECT conversation_id, actor FROM participant\n"
    "WHERE left_seq IS NULL AND conversation_id IN (%1)\n"
    "ORDER BY conversation_id, joined_seq, actor COLLATE BINARY ASC");

/// Manifest metadata for blocks of one conversation, in manifest order. Body
/// content comes from the neutral `Document` projection.
///
/// The ordering is spelled out here rather than taken from the view so the ORDER BY that
/// §1.2 calls a total order is visible at the call site, and so there is no
/// question of which index SQLite chose.
const QByteArray kBlocksQuery = QByteArrayLiteral(
    "SELECT block_id, thread_id, author, revision, deleted, created_seq, last_changed_seq\n"
    "FROM block WHERE conversation_id = ?1\n"
    "ORDER BY thread_id, sort_key, block_id COLLATE BINARY ASC");

/// Threads for one conversation, with their anchor.
const QByteArray kThreadsQuery = QByteArrayLiteral(
    "SELECT thread_id, anchor_block_id, anchor_position, created_seq FROM thread\n"
    "WHERE conversation_id = ?1\n"
    "ORDER BY thread_id COLLATE BINARY ASC");

/// The newest event in each of a page of conversations, bounded by what *that*
/// conversation's actor may see.
///
/// One query for the whole page, and the bound is per conversation rather than global —
/// which is the whole point and the reason it is not a simple `ORDER BY seq DESC LIMIT 1`.
///
/// The visibility ceiling arrives as an inlined `VALUES` list because it differs per
/// conversation and is computed in `visibleSeqFor`, which is §3.1's ACL question. Writing
/// it as a correlated `MAX(seq)` over a joined pair means the ceiling cannot be forgotten for
/// one conversation and applied to another, which is the failure a scalar subquery would
/// invite: at stage 1 every actor has seen everything, so a version that ignored `vseq`
/// entirely would pass every test in this repo and describe events a second actor is not
/// allowed to read.
const QByteArray kDigestQuery = QByteArrayLiteral(
    "WITH vis(conversation_id, vseq) AS (VALUES %1)\n"
    "SELECT e.conversation_id, e.seq, e.type, e.actor, e.payload\n"
    "FROM event AS e\n"
    "JOIN vis ON vis.conversation_id = e.conversation_id\n"
    "WHERE e.seq = (SELECT MAX(seq) FROM event AS inner_e\n"
    "                WHERE inner_e.conversation_id = e.conversation_id\n"
    "                  AND inner_e.seq <= vis.vseq)");

/// How long a digest excerpt may be.
///
/// A bound, and it exists for a concrete reason rather than taste: a `block.insert` payload
/// carries a whole paragraph, and the middle pane is a list of rows. Without this the list
/// would ship every body in every conversation to a pane that shows one line of each.
///
/// 160 is chosen to fit a typical row without eliding and to be obviously long enough that
/// the common case is untouched. The *pixel* elision is the delegate's — the source does not
/// know how wide a row is and must not be told.
constexpr int kDigestExcerptLimit = 160;

/// Trims an excerpt to one line and to `kDigestExcerptLimit`.
///
/// Whitespace is collapsed first, because a body may contain newlines and a list row cannot
/// show them; the collapse has to come before the cut or the cut can land inside a run of
/// newlines and leave the row blank.
QString digestExcerpt(const QString &body)
{
    // `simplified()` alone, and the explicit `\n`/`\r`/`\t` replacements it used to be preceded
    // by were dead weight — `simplified()` collapses *every* run of whitespace to one space,
    // newlines included. Removing them changed no test, which is how that was found; the mutation
    // pass exists to answer "is this line load-bearing" and the answer here was no.
    //
    // The order still matters in one direction: a body with newlines has to be collapsed
    // *before* the cut, or the cut can land inside a run of line breaks and leave the row blank.
    QString flat = body.simplified();

    if (flat.size() <= kDigestExcerptLimit)
        return flat;

    // Cut on a word boundary when there is one near the end, so the excerpt does not end in
    // half a word. `lastIndexOf` returning -1 means the limit fell inside the first word —
    // a very long unbroken token — and a hard cut is the only honest answer there.
    int cut = flat.lastIndexOf(QLatin1Char(' '), kDigestExcerptLimit);
    if (cut < kDigestExcerptLimit / 2)
        cut = kDigestExcerptLimit;
    return flat.left(cut) + QStringLiteral("…");
}

/// Reads one field out of a canonical JSON payload.
///
/// Deliberately not `QJsonDocument`. The payloads are canonical JSON written by
/// `Canonical.cpp`, and a summary line must not become a second parser for them: an event
/// whose payload this cannot read is an event whose digest is `None`, and quietly swallowing
/// a parse failure would report a stale line rather than an absent one.
///
/// The scan is a prefix match on `"key":` followed by the value. That is enough for a
/// top-level field of a payload whose keys are all strings, which every schema in §4 is.
QString payloadField(const QByteArray &payload, const QByteArray &key)
{
    const QByteArray needle = QByteArrayLiteral("\"") + key + QByteArrayLiteral("\":");
    const qsizetype at = payload.indexOf(needle);
    if (at < 0)
        return QString();

    qsizetype i = at + needle.size();
    while (i < payload.size() && (payload.at(i) == ' '))
        ++i;
    if (i >= payload.size() || payload.at(i) != '"')
        return QString(); // not a string field: absent, not empty

    const qsizetype end = payload.indexOf('"', i + 1);
    if (end < 0)
        return QString();
    return QString::fromUtf8(payload.mid(i + 1, end - i - 1));
}

/// The digest for one event, by §4's operation set.
///
/// Returns `None` for an event whose type is not in the set, which is a real possibility and
/// not a bug: a log written by a later version carries events this one has never heard of,
/// and the honest row is "the latest change I understand" rather than a fabricated one.
ConversationDigest digestForEvent(const QByteArray &type,
                                  const QByteArray &actor,
                                  const QByteArray &payload,
                                  qint64 seq)
{
    ConversationDigest digest;
    digest.actor = Actor{QString::fromUtf8(actor)};
    digest.seq = Seq{seq};

    const QByteArray kind = type;

    if (kind == QByteArrayLiteral("conversation.create")) {
        digest.kind = ConversationDigest::Kind::Created;
        digest.text = digestExcerpt(payloadField(payload, QByteArrayLiteral("title")));
    } else if (kind == QByteArrayLiteral("conversation.rename")) {
        digest.kind = ConversationDigest::Kind::Renamed;
        digest.text = digestExcerpt(payloadField(payload, QByteArrayLiteral("title")));
    } else if (kind == QByteArrayLiteral("conversation.add_participant")) {
        digest.kind = ConversationDigest::Kind::ParticipantAdded;
        digest.text = payloadField(payload, QByteArrayLiteral("participant"));
    } else if (kind == QByteArrayLiteral("conversation.remove_participant")) {
        digest.kind = ConversationDigest::Kind::ParticipantRemoved;
        digest.text = payloadField(payload, QByteArrayLiteral("participant"));
    } else if (kind == QByteArrayLiteral("block.insert") || kind == QByteArrayLiteral("block.replace_body")) {
        // §4.5 and §4.6 carry the same field, and a reader cannot tell them apart from the
        // excerpt alone — so they share a kind. T-115's row does not claim otherwise: what a
        // reader wants to know is what the conversation now says and who said it, not which
        // of the two operations moved it there.
        digest.kind = ConversationDigest::Kind::Body;
        digest.text = digestExcerpt(payloadField(payload, QByteArrayLiteral("body")));
    } else if (kind == QByteArrayLiteral("block.set_deleted")) {
        // No excerpt: §4.8's whole content is the flag, and the text is still in the log.
        digest.kind = ConversationDigest::Kind::BlockDeleted;
    } else if (kind == QByteArrayLiteral("block.move")) {
        digest.kind = ConversationDigest::Kind::BlockMoved;
    } else {
        // Defence in depth, and **not** covered by a test, which is worth saying plainly.
        //
        // This branch is unreachable through a store whose projections folded: `Canonical`
        // resolves an event's type on the way in, so an event this version cannot parse never
        // reaches the projection, never reaches `seq_high_water`, and so never becomes the newest
        // event here. Reaching it would take a raw row in the `event` table — a log this version
        // cannot replay, i.e. a corrupt store rather than a newer feature.
        //
        // It exists anyway because the failure it avoids is not "a blank row" but "a *plausible*
        // row": without it an unrecognised event would fall through to whichever branch ran last,
        // and §4.6's payload would be rendered as somebody's paragraph. `None` says "I do not
        // understand this", which is the truth. The reachable half of that distinction — `None`
        // versus a change with no text — is pinned by `aRowWithNoDigestIsStillARow`.
        digest.kind = ConversationDigest::Kind::None;
        digest.seq.reset();
        digest.actor = Actor{};
    }

    return digest;
}

/// `read_state` is joined in C++ rather than in SQL.
///
/// Schema §3.1 says the inbox query spans two databases and therefore "CANNOT be a
/// view", and gives it with `ATTACH`. This source keeps two separate connections —
/// one per file, which is what makes "read state is never in the log" structural
/// rather than a convention — so it cannot use the attached form. The trade is one
/// extra round trip per list query, not per row: §3.3's N+1 warning is about
/// per-row work, and none of this is per-row.
QString placeholdersFor(int count)
{
    QString out;
    for (int i = 0; i < count; ++i)
        out += (i == 0 ? QStringLiteral("?") : QStringLiteral(",?"));
    return out;
}

/// One thread row, as either source of ordered rows produces it.
struct ThreadRow
{
    QString id;
    std::optional<QString> anchorBlock;
    Position anchorPosition = Position::null();
};

/// One block row, as either source of ordered rows produces it.
struct BlockRow
{
    QString id;
    QString threadId;
    QString body;
    QString author;
    Revision revision = NoRevision;
    bool deleted = false;
};

using VisibleChildLinks = QHash<QString, QList<SubConversationLink>>;

/// The only source of a parent-side child link is an anchored create event in
/// a conversation the actor currently reads. Parent membership was checked by
/// the caller before this query, so the resulting links require both ACLs.
VisibleChildLinks visibleChildLinks(EventStore &store, const Actor &actor,
                                    const ConversationId &parent, const LogCache *cache)
{
    VisibleChildLinks links;
    const auto conversations = store.conversationsFor(actor);
    if (!conversations)
        return links;

    for (const ConversationId &child : *conversations) {
        if (child == parent)
            continue;
        if (cache && cache->membershipKnown() && !cache->isAuthorized(child))
            continue;
        const QList<Event> firstEvent = store.eventsUpTo(child, Seq{1});
        if (firstEvent.isEmpty())
            continue;
        const auto *create = std::get_if<CreateConversation>(&firstEvent.first().operation);
        if (!create || !create->anchor || create->anchor->conversation != parent)
            continue;
        links[create->anchor->anchor.block.value].append(
            SubConversationLink{child, create->anchor->anchor.position});
    }
    return links;
}

std::optional<ConversationAnchor> authorizedConversationAnchor(
    EventStore &store, const Actor &actor, const ConversationId &conversation)
{
    if (!store.actorMayRead(conversation, actor))
        return std::nullopt;
    const QList<Event> firstEvent = store.eventsUpTo(conversation, Seq{1});
    if (firstEvent.isEmpty())
        return std::nullopt;
    const auto *create = std::get_if<CreateConversation>(&firstEvent.first().operation);
    return create ? create->anchor : std::nullopt;
}

/// The ordered thread and block metadata for one conversation, read from the live
/// structural projection tables. Body text comes from `document`.
///
/// SQL rather than the in-memory `ProjectionState`, on purpose. `AGENTS.md`'s "every table here
/// is a cache over replay" and `tst_store_source`'s `readsProjectionsNotRawEvents` both insist
/// the read side answers from projections, and reading the state would make the fast path
/// and the shipped path the same path by accident. T-117's playback folds in memory for a
/// different reason — it is asking about a moment no projection row describes — and says so
/// where it does it.
bool readProjectionRows(QSqlDatabase &db,
                        const ConversationId &id,
                        const Document &document,
                        QList<ThreadRow> &threads,
                        QList<BlockRow> &blocks,
                        QString &error)
{
    // Threads first, so blocks can be attached to one and the ordering is the manifest's rather
    // than the block query's incidental row order.
    QHash<QString, int> threadIndex;
    QSqlQuery threadQuery(db);
    threadQuery.prepare(QString::fromUtf8(kThreadsQuery));
    threadQuery.addBindValue(id.value);
    if (!threadQuery.exec()) {
        error = QStringLiteral("thread query failed for %1: %2").arg(id.value, threadQuery.lastError().text());
        return false;
    }
    while (threadQuery.next()) {
        ThreadRow thread;
        thread.id = threadQuery.value(0).toString();
        if (!threadQuery.value(1).isNull())
            thread.anchorBlock = threadQuery.value(1).toString();
        if (!threadQuery.value(2).isNull())
            thread.anchorPosition = Position::fromToken(threadQuery.value(2).toString().toLatin1());
        threadIndex.insert(thread.id, threads.size());
        threads.append(thread);
    }

    QSqlQuery blockQuery(db);
    blockQuery.prepare(QString::fromUtf8(kBlocksQuery));
    blockQuery.addBindValue(id.value);
    if (!blockQuery.exec()) {
        error = QStringLiteral("block query failed for %1: %2").arg(id.value, blockQuery.lastError().text());
        return false;
    }
    while (blockQuery.next()) {
        BlockRow block;
        block.id = blockQuery.value(0).toString();
        block.threadId = blockQuery.value(1).toString();
        const auto projectedBody = document.body(BlockId{block.id});
        if (!projectedBody.has_value()) {
            error = QStringLiteral("document projection is missing block %1 in conversation %2")
                        .arg(block.id, id.value);
            return false;
        }
        block.body = projectedBody->toPlainText();
        block.author = blockQuery.value(2).toString();
        block.revision = Revision{blockQuery.value(3).toLongLong()};
        block.deleted = blockQuery.value(4).toInt() != 0;

        if (!threadIndex.contains(block.threadId)) {
            // A block naming a thread row that does not exist. §1.4's foreign keys should make
            // this impossible, so it is real corruption rather than a case to tolerate: skipping
            // the block silently would render a conversation that is missing content.
            error = QStringLiteral("block %1 names thread %2, which has no row in conversation %3")
                        .arg(block.id, block.threadId, id.value);
            return false;
        }
        blocks.append(block);
    }

    return true;
}

/// Fills `view`'s threads and blocks from ordered rows, and applies §4.8's emptied-thread rule.
///
/// **One copy, two sources.** The head path's rows come from the projection tables and the
/// playback path's come from a folded prefix, and the rules deciding what a reader sees — which
/// threads survive, what a reply anchors to, the order of a thread's blocks — are the same rules
/// in both. Two copies would drift, and the drift would be invisible: a scrub would render a
/// conversation the head does not, which is exactly what §9.2's single-document promise exists
/// to prevent.
bool assembleView(const ProjectionState &state,
                  const QList<ThreadRow> &threadRows,
                  const QList<BlockRow> &blockRows,
                  const VisibleChildLinks &childLinks,
                  const Document &document,
                  ConversationView &view,
                  QString &error)
{
    for (const ThreadRow &row : threadRows) {
        ThreadSummary thread;
        thread.id = ThreadId{row.id};
        if (row.anchorBlock.has_value())
            thread.anchorBlock = BlockId{*row.anchorBlock};
        thread.anchorPosition = row.anchorPosition;
        if (thread.anchorBlock)
            thread.positionResolution = document.resolveAnchor(*thread.anchorBlock, thread.anchorPosition);
        view.threads.append(thread);
    }

    for (const BlockRow &row : blockRows) {
        const auto it = std::find_if(view.threads.begin(), view.threads.end(),
                                     [&row](const ThreadSummary &thread) {
                                         return thread.id.value == row.threadId;
                                     });
        if (it == view.threads.end()) {
            // Unreachable on the SQL path, which refuses such a block before it gets here. Kept
            // rather than asserted because `at()` would abort the process and a missing row would
            // take the window with it.
            error = QStringLiteral("block %1 names thread %2, which is not in conversation %3")
                        .arg(row.id, row.threadId, state.conversation.value);
            return false;
        }

        BlockSummary block;
        block.id = BlockId{row.id};
        block.body = row.body;
        if (const auto typedBody = document.body(block.id); typedBody) {
            block.body.clear();
            for (const TypedNode &node : typedBody->nodes()) {
                if (node.kind == TypedNodeKind::Attachment && node.attachment) {
                    block.attachments.append(*node.attachment);
                } else if (node.kind == TypedNodeKind::Checklist && node.checklist) {
                    block.checklist = *node.checklist;
                    block.canonicalBody = typedBody->canonicalBody();
                } else if (node.kind == TypedNodeKind::Unsupported) {
                    block.unsupportedBody = typedBody->canonicalBody();
                    block.canonicalBody = block.unsupportedBody;
                } else {
                    if (node.kind == TypedNodeKind::Text || node.kind == TypedNodeKind::Emphasis
                        || node.kind == TypedNodeKind::Link)
                        block.body += node.text;
                    else if (node.kind == TypedNodeKind::LineBreak)
                        block.body += QLatin1Char('\n');
                    block.formattedRuns.append(
                        InlineFormatRun{node.text, node.target, node.bold, node.italic});
                }
            }
        }
        block.author = Actor{row.author};
        block.revision = row.revision;
        block.deleted = row.deleted;
        for (const SubConversationLink &link : childLinks.value(block.id.value)) {
            const AnchorResolution resolution = document.resolveAnchor(block.id, link.position);
            const auto *status = std::get_if<AnchorStatus>(&resolution);
            if (status && *status != AnchorStatus::Detached)
                continue;
            block.subConversations.append(link);
        }
        it->blocks.append(block);
    }

    // Which blocks a reply thread anchors to, per §4.5.1's derived thread ids. Collected before
    // any thread is removed, because the answer depends on threads that may themselves be about
    // to go.
    QSet<QString> anchored;
    for (const ThreadSummary &thread : view.threads) {
        if (thread.anchorBlock.has_value())
            anchored.insert(thread.anchorBlock->value);
        for (const BlockSummary &block : thread.blocks) {
            if (!block.subConversations.isEmpty())
                anchored.insert(block.id.value);
        }
    }

    // A thread with no live blocks is dropped — unless something anchors to one of its blocks, in
    // which case it stays and its tombstones render struck through with the replies beneath it.
    //
    // §4.8 says a thread whose last block is deleted "becomes empty and is discarded by the read
    // model", and §4.5.1 says a tombstoned anchor "renders as a tombstone with its replies beneath
    // it". The second sentence is the more specific one and it is about the case the first does
    // not describe: §4.8's line is about a thread nothing points at, where dropping it and keeping
    // it differ only by an empty indentation. Where a reply *does* anchor, "discarded" would
    // delete the anchor out from under it — which is Wave's behaviour, and the thing this
    // codebase exists to not do.
    //
    // The previous version dropped such threads unconditionally. It passed every test, because
    // every test seeded a thread with a live block left in it or checked only that an emptied
    // thread went away; deleting the last live block of a block that had replies under it removed
    // the anchor from the view and left the replies orphaned at depth 0. It was found by clicking
    // the real Delete button against a real store and reading what came back, which is the only
    // way a fixture-seeded test could not have known to check.
    view.threads.erase(std::remove_if(view.threads.begin(), view.threads.end(),
                                      [&anchored](const ThreadSummary &thread) {
                                          if (std::any_of(thread.blocks.cbegin(),
                                                          thread.blocks.cend(),
                                                          [&anchored](const BlockSummary &block) {
                                                              return !block.deleted
                                                                     || anchored.contains(block.id.value);
                                                          }))
                                              return false;
                                          return true;
                                      }),
                       view.threads.end());

    return true;
}

} // namespace

StoreConversationSource::StoreConversationSource(EventStore &store,
                                                 LogCache *cache,
                                                 WaveTransport *transport,
                                                 LocalStore &local,
                                                 QObject *parent)
    : ConversationSource(parent)
    , m_store(store)
    , m_cache(cache)
    , m_transport(transport)
    , m_local(local)
{
    // The invalidation rule ADR 0007 requires, and the one a screenshot caught being
    // missing: without it a contribution written through the writer did not appear in the
    // conversation that had just been read. The read model is a cache over the log,
    // and a cache with no rule for "something was written" is a second source of truth
    // wearing a cache's name.
    //
    // Two sources, on purpose, and neither of them is `operationsDelivered`:
    //
    //   * `batchResolved` on the **seam**, for a submission this client made. Only an applied
    //     outcome invalidates: a rejection is reported to whoever submitted it and leaves the
    //     log alone, and re-reading the whole list because a submission failed would be a
    //     write amplification bug in exchange for nothing.
    //   * `LogCache::cacheAdvanced`, for events arriving from anywhere. This is the one that
    //     matters from stage 2 on, and it is the cache's signal rather than the transport's
    //     so that the fold has already happened. See the header: two listeners on one signal
    //     run in connection order, and a source that re-read before the fold would be
    //     intermittently stale in a way that reads as a rendering bug.
    //
    // No subscription is requested. A conversation list is derived from *every*
    // conversation the user is in, so subscribing to each one would be both wasteful and
    // incomplete — and §2's rule that gaps are normal means an ACL-filtered event looks
    // like a gap, so nothing downstream may assume it saw everything.
    if (m_transport) {
        connect(m_transport, &WaveTransport::pendingWorkChanged,
                this, &ConversationSource::pendingChangesChanged);
        connect(m_transport, &WaveTransport::membershipAnnounced, this,
                [this](const QList<ConversationId> &) {
                    // The server membership set is authoritative immediately, even if a
                    // revoked conversation's cached log still contains the old member row.
                    Q_EMIT conversationsChanged();
                });
        connect(m_transport, &WaveTransport::batchResolved, this,
                [this](const ConversationId &conversation, const QString &,
                       const QList<OperationOutcome> &outcomes) {
                    Q_EMIT pendingChangesChanged();
                    const bool applied = std::any_of(outcomes.cbegin(), outcomes.cend(),
                                                      [](const OperationOutcome &outcome) {
                                                          return std::holds_alternative<Applied>(outcome);
                                                      });
                    if (!applied)
                        return;
                    // Both, and the second is not implied by the first: the *list* may
                    // have moved, and the conversation this batch touched certainly has
                    // changed content. A listener that only watched the list would
                    // refresh the wave list and leave the open conversation stale.
                    Q_EMIT conversationsChanged();
                    Q_EMIT conversationChanged(conversation);
                });
    }

    if (m_cache) {
        connect(m_cache, &LogCache::cacheAdvanced, this,
                [this](const ConversationId &conversation, Seq) {
                    // The list may have moved — a rename, a participant change, a new
                    // conversation — and the open conversation's content certainly has.
                    // Coarse on purpose, for the reason the header gives.
                    Q_EMIT conversationsChanged();
                    Q_EMIT conversationChanged(conversation);
                });
    }
}

StoreConversationSource::~StoreConversationSource() = default;

void StoreConversationSource::setActor(const Actor &actor)
{
    if (m_actor == actor)
        return;

    m_actor = actor;

    // Every visible fact about this source is keyed by the actor: the list is the
    // conversations they are in, and unread is their cursor. A change of actor
    // therefore changes both, so the list must re-read.
    Q_EMIT conversationsChanged();
}

bool StoreConversationSource::markRead(const ConversationId &conversation)
{
    return markConversationRead(conversation);
}

bool StoreConversationSource::markDone(const ConversationId &conversation)
{
    if (m_actor.isNull()) {
        m_error = QStringLiteral("cannot file a conversation away without a local actor");
        return false;
    }

    const std::optional<Seq> visible = visibleSeqFor(conversation);
    if (!visible.has_value()) {
        // §3.1 again, and the same reasoning as `markRead` — with more at stake. An archive flag
        // is a statement the user made about a conversation, and manufacturing one for a
        // conversation this actor cannot see would put a fact about content that was never sent
        // into a table keyed by this actor. Return true: "not visible" is the same answer
        // everywhere on this interface, and a refusal here would be the one place it differs.
        m_error.clear();
        return true;
    }

    if (!m_local.markDone(m_actor, conversation, *visible)) {
        m_error = m_local.lastError();
        return false;
    }

    m_error.clear();
    Q_EMIT readStateChanged(conversation);
    // Two things changed and the list cares about both: the wave leaves the Inbox because
    // `archived` is the filter, and its digest stops being bold because the cursor moved. One
    // signal covers both — it is the coarse "re-read the list" the header already documents.
    Q_EMIT conversationsChanged();
    return true;
}

bool StoreConversationSource::markConversationRead(const ConversationId &conversation)
{
    if (m_actor.isNull()) {
        m_error = QStringLiteral("cannot mark read without a local actor");
        return false;
    }

    const std::optional<Seq> visible = visibleSeqFor(conversation);
    if (!visible.has_value()) {
        // Not an error: §3.1's answer for a non-member is "not visible", and
        // recording a cursor for a conversation you cannot see would be storing
        // read state for content that was never sent.
        m_error.clear();
        return true;
    }

    if (!m_local.markSeen(m_actor, conversation, *visible)) {
        // The store's own diagnosis is the useful one; repeating it here would only
        // add a layer that has to be kept in step.
        m_error = m_local.lastError();
        return false;
    }

    m_error.clear();
    Q_EMIT readStateChanged(conversation);
    // The unread column of the wave list has changed. Not optional: without this the
    // list keeps showing a conversation as unread after it has been read, which is
    // the exact symptom that makes read state look broken.
    Q_EMIT conversationsChanged();
    return true;
}

QList<ConversationSummary> StoreConversationSource::conversations() const
{
    if (m_actor.isNull()) {
        // Not an error and not a warning: an unset actor is a configuration state
        // the caller can ask about with `actorIsNull()`. Returning nothing is the
        // honest answer, because any conversation listed here would be attributed
        // to an actor that does not exist.
        m_error.clear();
        return {};
    }

    if (!m_store.isOpen()) {
        m_error = QStringLiteral("cannot list conversations: the event store is not open");
        return {};
    }

    QSqlDatabase db = m_cache ? m_cache->connection() : QSqlDatabase();

    QList<ConversationSummary> rows;

    if (db.isValid()) {
        QSqlQuery query(db);
        query.prepare(QString::fromUtf8(kListQuery));
        query.addBindValue(m_actor.address);

        if (!query.exec()) {
            m_error = QStringLiteral("conversation list query failed: %1").arg(query.lastError().text());
            return {};
        }
        while (query.next()) {
            ConversationSummary summary;
            summary.id = ConversationId{query.value(0).toString()};
            summary.title = query.value(1).toString();
            summary.lastActivity = Seq{query.value(2).toLongLong()};
            rows.append(summary);
        }
        m_error.clear();
    } else {
        // No transport, so no projection connection. `EventStore::conversations()`
        // is the durable frontier and needs no projection — which makes this a real
        // fallback rather than a stub, though the rows it yields have no title,
        // because a title only exists in the projection.
        for (const ConversationId &id : m_store.conversations()) {
            ConversationSummary summary;
            summary.id = id;
            rows.append(summary);
        }
        m_error.clear();
    }

    // Participants, in one query for the whole page.
    if (!rows.isEmpty() && db.isValid()) {
        QSqlQuery participants(db);
        participants.prepare(QString::fromUtf8(kParticipantsQuery)
                                .replace("%1", placeholdersFor(rows.size()).toUtf8()));
        for (const ConversationSummary &summary : rows)
            participants.addBindValue(summary.id.value);

        if (participants.exec()) {
            while (participants.next()) {
                const QString conversationId = participants.value(0).toString();
                for (ConversationSummary &summary : rows) {
                    if (summary.id.value == conversationId) {
                        summary.participants.append(participants.value(1).toString());
                        break;
                    }
                }
            }
        } else {
            m_error = QStringLiteral("participant query failed: %1").arg(participants.lastError().text());
        }
    }

    // The digest, on the same connection. It reuses the ACL answers
    // `visibleSeqFor` already gave above rather than re-querying them, because the bound is
    // per conversation and per actor and must be the *same* number the view was decided by.
    //
    // §7.3 is the reason this is here and not in the list model: what an actor may see is an
    // ACL fact, and an ACL fact computed in a widget is T-206's bug waiting to happen.
    fillDigests(db, rows);

    // Unread last, once per row: §6's comparison against this device's cursor. Then
    // the archive flag, which is the Inbox's predicate and is a different question — a wave can
    // be filed away and still unread. Both are per row and both are one query each; §3.3's N+1
    // warning is about per-*event* work, and neither is that.
    for (ConversationSummary &summary : rows) {
        summary.unread = m_local.isUnreadIn(m_actor, summary.id, summary.lastActivity);
        summary.archived = m_local.isArchivedIn(m_actor, summary.id);
    }

    return rows;
}

void StoreConversationSource::fillDigests(const QSqlDatabase &db,
                                          QList<ConversationSummary> &rows) const
{
    if (rows.isEmpty() || !db.isValid())
        return;

    // One `VALUES` row per conversation: the id, and the highest seq this actor may see in
    // it. A conversation with no visible event contributes no pair at all — `visibleSeqFor`
    // answering nullopt is §3.1 saying "not visible", and listing it with a ceiling of zero
    // would turn "you may not see this" into "you may see nothing yet", which are different
    // rows with different reasons.
    //
    // The ceilings are held rather than re-asked when binding, because `visibleSeqFor` is a
    // query and the digest must be bounded by *the same answer* the view was decided by. Two
    // calls means two chances to bound a conversation by a number that is no longer true.
    QByteArray pairs;
    QHash<QString, int> indexOfConversation;
    QHash<QString, Seq> ceilingByConversation;
    for (int row = 0; row < rows.size(); ++row) {
        const std::optional<Seq> visible = visibleSeqFor(rows.at(row).id);
        if (!visible.has_value())
            continue;
        pairs += pairs.isEmpty() ? QByteArrayLiteral("(") : QByteArrayLiteral(",(");
        pairs += QByteArrayLiteral("?,?");
        pairs += QByteArrayLiteral(")");
        indexOfConversation.insert(rows.at(row).id.value, row);
        ceilingByConversation.insert(rows.at(row).id.value, *visible);
    }
    if (ceilingByConversation.isEmpty())
        return;

    QSqlQuery query(db);
    query.prepare(QString::fromUtf8(kDigestQuery).replace("%1", pairs));
    for (int row = 0; row < rows.size(); ++row) {
        const QString id = rows.at(row).id.value;
        if (!ceilingByConversation.contains(id))
            continue;
        query.addBindValue(id);
        bindSeq(query, ceilingByConversation.value(id));
    }

    if (!query.exec()) {
        m_error = QStringLiteral("digest query failed: %1").arg(query.lastError().text());
        return;
    }

    while (query.next()) {
        const int row = indexOfConversation.value(query.value(0).toString(), -1);
        if (row < 0)
            continue; // a conversation no longer listed; the rows were rebuilt under us
        rows[row].digest = digestForEvent(query.value(2).toByteArray(),
                                          query.value(3).toByteArray(),
                                          query.value(4).toByteArray(),
                                          query.value(1).toLongLong());
    }
}

std::optional<ConversationView> StoreConversationSource::conversation(const ConversationId &id) const
{
    if (m_actor.isNull()) {
        m_error.clear();
        return std::nullopt;
    }

    // §3.1 before anything else. A conversation this actor does not currently
    // participate in must answer with nothing — not an empty view, and not an
    // error, because "not visible" and "no content" must be indistinguishable to
    // the caller.
    const std::optional<Seq> visible = visibleSeqFor(id);
    if (!visible.has_value()) {
        m_error.clear();
        return std::nullopt;
    }
    const VisibleChildLinks childLinks = visibleChildLinks(m_store, m_actor, id, m_cache);
    const auto subConversationAnchor = authorizedConversationAnchor(m_store, m_actor, id);

    // local.db is a disposable rendering cache. Current membership is checked
    // above and the snapshot is bound to the exact accepted prefix before any
    // cached content is returned.
    Seq snapshotSeq{0};
    QByteArray snapshotHash;
    const ConversationSnapshotRead cached = m_local.conversationSnapshot(m_actor, id,
                                                                         snapshotSeq, snapshotHash);
    if (const auto *failure = std::get_if<Failed>(&cached)) {
        Q_UNUSED(failure)
        m_error.clear(); // A cache read failure must not hide accepted content.
    } else if (const auto *payload = std::get_if<std::optional<QByteArray>>(&cached);
               childLinks.isEmpty() && payload && payload->has_value() && snapshotSeq == *visible) {
        const auto currentHash = m_store.historyHashAt(id, snapshotSeq);
        ConversationView restored;
        if (currentHash && *currentHash == HistoryHash{snapshotHash}
            && decodeConversationSnapshot(**payload, m_actor, id, snapshotSeq, snapshotHash, restored)) {
            restored.archived = m_local.isArchivedIn(m_actor, id);
            restored.subConversationAnchor = subConversationAnchor;
            m_error.clear();
            return restored;
        }
    }

    if (!m_cache)
        return conversation(id, *visible);

    ConversationProjection &projection = m_cache->projectionFor(id);
    if (!projection.lastError().isEmpty()) {
        m_error = QStringLiteral("projection for %1 is unusable: %2")
                      .arg(id.value, projection.lastError());
        return std::nullopt;
    }

    const ProjectionState &state = projection.state();

    ConversationView view;
    view.id = state.conversation;
    view.subConversationAnchor = subConversationAnchor;
    view.title = state.title;
    view.creator = state.creator;
    view.lastActivity = state.seqHighWater;
    // The same number twice, at the head: a live view is cut where the conversation is. Kept as
    // two fields rather than one so the scrubber has both ends from one value and the pane never
    // has to remember where the head was.
    view.headActivity = state.seqHighWater;
    // The header's Done needs to know whether the wave is already filed, and §3.1's visibility
    // has already been established above — so this is the same predicate `markDone` guards
    // with, and asking it here means the button and the write can never disagree about who may
    // act.
    view.archived = m_local.isArchivedIn(m_actor, state.conversation);

    // Membership, in **join order**. Sorted rather than taken as the hash map iterates, and
    // the sort is load-bearing rather than cosmetic.
    //
    // `state.participants` is a `QHash`, so iterating it yields an order that depends on the
    // hash seed — and Qt randomises `qHash`'s seed per process unless `QT_HASH_SEED` says
    // otherwise. So an unsorted list means the face strip in the header **reshuffles on every
    // launch**: two runs against one `wave.db` produced `clinton, sam` and `sam, clinton`.
    // Found by running the harness twice and diffing, not by any assertion: a face strip is a
    // row of chips where position is the index a reader uses ("the blue one"), and a strip
    // that reshuffles cannot be learned. Before the strip this was a column of full addresses
    // where order carried no meaning, which is why nothing caught it for as long as it did.
    //
    // `joinedSeq` rather than the address: the join order is a fact of the log and therefore
    // canonical, whereas sorting by address would be a second, invented order that also
    // reshuffles the strip every time somebody's address changes. T-115's digest colours need
    // the same treatment for the same reason.
    QStringList members;
    for (auto it = state.participants.cbegin(); it != state.participants.cend(); ++it) {
        // Members only. A row kept after removal exists so "when did Bob leave" is
        // answerable from replay (§1.4), and a left participant is not in the
        // conversation.
        if (it.value().isMember())
            members.append(it.key());
    }
    std::sort(members.begin(), members.end(), [&state](const QString &a, const QString &b) {
        return state.participants.value(a).joinedSeq.value < state.participants.value(b).joinedSeq.value;
    });
    view.participants = members;

    QSqlDatabase db = m_cache->connection();

    QList<ThreadRow> threadRows;
    QList<BlockRow> blockRows;
    if (!readProjectionRows(db, id, projection.document(), threadRows, blockRows, m_error))
        return std::nullopt;

    if (!assembleView(state, threadRows, blockRows, childLinks, projection.document(), view, m_error))
        return std::nullopt;

    if (view.headActivity == *visible) {
        const auto hash = m_store.historyHashAt(id, *visible);
        if (hash) {
            const QByteArray payload = encodeConversationSnapshot(m_actor, view, hash->bytes());
            if (!payload.isEmpty())
                m_local.saveConversationSnapshot(m_actor, id, *visible, hash->bytes(), payload);
        }
    }

    m_error.clear();
    return view;
}

std::optional<ConversationView> StoreConversationSource::conversation(const ConversationId &id,
                                                                       Seq upTo) const
{
    if (m_actor.isNull()) {
        m_error.clear();
        return std::nullopt;
    }

    // §3.1 first, and identically to the unbounded overload. A conversation this actor does not
    // participate in answers with nothing whatever `upTo` says, because §3.1 does not care that
    // the sequence number came from a local widget.
    const std::optional<Seq> visible = visibleSeqFor(id);
    if (!visible.has_value()) {
        m_error.clear();
        return std::nullopt;
    }
    const VisibleChildLinks childLinks = visibleChildLinks(m_store, m_actor, id, m_cache);

    // The head, through the live projection: no fold, no copy, and the answer is the same one the
    // ordinary read gives. That is the whole of "the head is this method", and it is why a scrub
    // back to the end is not a different code path with a possibly different answer.
    //
    // **Gated on the projection's own frontier, not on `upTo` alone.** The first version asked
    // only `upTo >= visible` and returned the live read — which was a disclosure, caught by
    // `aScrubCannotSeePastWhatTheActorMaySee`: when the two differ, the projection's *rows* still
    // describe events past the ceiling, so handing back the live read answers a question about
    // the head with content from beyond it.
    //
    // For a current member the two cannot differ — `visibleSeqFor` reads the very column the
    // projection maintains — so this is belt and braces rather than a fix for a reachable state.
    // It is here because the guard's soundness depended on an argument about two columns being
    // the same column, and a one-comparison check is worth more than the argument.
    if (m_cache && upTo.value >= visible->value
        && m_cache->projectionFor(id).state().seqHighWater.value == visible->value)
        return conversation(id);

    // §9.2, folded into a value that touches nothing.
    //
    // A throwaway `ConversationProjection`: no connection, so nothing is materialised, and its
    // state is a pure fold over the prefix. That is what makes "playback MUST NOT mutate the live
    // projection" a property of construction rather than a flag somebody has to remember to set —
    // and the live projection genuinely is not consulted here, so a scrub can neither leave a row
    // behind nor pull one out.
    // **The fold is bounded by `min(upTo, visible)`, not by `upTo`.** Clamping only the fast path
    // above was the second version of this bug: with the fast path gated, a `upTo` beyond the
    // ceiling fell through to a fold that read *every* event up to it, and
    // `aScrubCannotSeePastWhatTheActorMaySee` showed a second actor's private paragraph.
    //
    // The ceiling is applied to the fold itself so that §3.1's rule is a property of the answer
    // rather than a property of which branch was taken — which is the only way it stays true when
    // a third branch is added later.
    const Seq cut = upTo.value < visible->value ? upTo : *visible;
    const auto subConversationAnchor = authorizedConversationAnchor(m_store, m_actor, id);

    ConversationProjection replayed(QSqlDatabase{}, ProjectionState{}, m_store.createDocument(id));
    replayed.applyAll(m_store.eventsUpTo(id, cut));

    const ProjectionState &state = replayed.state();

    ConversationView view;
    view.id = state.conversation;
    view.subConversationAnchor = subConversationAnchor;
    view.title = state.title;
    view.creator = state.creator;
    // `seqHighWater` here is the highest seq *in this fold*, so `lastActivity` answers "how far
    // along is the view in front of me" rather than "how far along is the log". That is what lets
    // the scrubber's position be a fact about the rendered view instead of a second piece of
    // state the header has to keep in step with the document.
    view.lastActivity = state.seqHighWater;
    // The head, not the fold's frontier. `visibleSeqFor` already answered §3.1's question —
    // "the highest seq this actor may see" — and that *is* the head from this actor's side of the
    // screen. Using the projection's frontier instead would put the scrubber's maximum somewhere
    // this actor may not look; using the fold's frontier would make the maximum depend on where
    // the reader currently is, so dragging the slider would move its own end.
    view.headActivity = *visible;
    // Deliberately the *current* archive flag rather than a historical one. `archived` is read
    // state (schema §2), read state is not in the log, and so there is no version of it to
    // replay: a scrubbed view claiming a wave was filed then would be inventing a history that
    // does not exist. Nothing reads it off the head anyway — the header disables Done there.
    view.archived = m_local.isArchivedIn(m_actor, id);

    // Membership in join order, exactly as the head path does it: a `QHash` iteration order is
    // the hash seed's, and Qt randomises that per process.
    QStringList members;
    for (auto it = state.participants.cbegin(); it != state.participants.cend(); ++it) {
        if (it.value().isMember())
            members.append(it.key());
    }
    std::sort(members.begin(), members.end(), [&state](const QString &a, const QString &b) {
        return state.participants.value(a).joinedSeq.value < state.participants.value(b).joinedSeq.value;
    });
    view.participants = members;

    // Ordered rows out of the folded state, in the order the SQL would have produced them:
    // `visibleThreads()` and `threadOrder()` both sort by the manifest's own keys, which is what
    // §1.2 calls a total order and what the live path's
    // `ORDER BY sort_key, block_id COLLATE BINARY` reproduces.
    QList<ThreadRow> threadRows;
    QList<BlockRow> blockRows;

    for (const ThreadId &threadId : state.visibleThreads()) {
        const ThreadProjection *thread = state.thread(threadId);
        if (!thread)
            continue;
        ThreadRow row;
        row.id = threadId.value;
        if (thread->anchorBlock.has_value())
            row.anchorBlock = thread->anchorBlock->value;
        row.anchorPosition = thread->anchorPosition;
        threadRows.append(row);
    }

    for (const ThreadRow &thread : threadRows) {
        for (const BlockId &blockId : state.threadOrder(ThreadId{thread.id})) {
            const BlockProjection *block = state.block(blockId);
            if (!block)
                continue;
            BlockRow row;
            row.id = blockId.value;
            row.threadId = thread.id;
            const auto body = replayed.document().body(blockId);
            if (!body.has_value()) {
                m_error = QStringLiteral("document playback is missing block %1 in conversation %2")
                              .arg(blockId.value, id.value);
                return std::nullopt;
            }
            row.body = body->toPlainText();
            row.author = block->author.address;
            row.revision = block->revision;
            row.deleted = block->deleted;
            blockRows.append(row);
        }
    }

    if (!assembleView(state, threadRows, blockRows, childLinks, replayed.document(), view, m_error))
        return std::nullopt;

    if (view.lastActivity == *visible) {
        const auto hash = m_store.historyHashAt(id, *visible);
        if (hash) {
            const QByteArray payload = encodeConversationSnapshot(m_actor, view, hash->bytes());
            if (!payload.isEmpty())
                m_local.saveConversationSnapshot(m_actor, id, *visible, hash->bytes(), payload);
        }
    }

    m_error.clear();
    return view;
}

std::optional<SemanticEventResult> StoreConversationSource::nextSemanticEvent(
    const ConversationId &id, Seq after, SemanticEventKind kind) const
{
    // Check current access before reading or returning even the authorized head.
    const auto visible = visibleSeqFor(id);
    if (!visible) {
        m_error.clear();
        return std::nullopt;
    }
    m_error.clear();

    const Seq head = m_store.committedSeq(id);
    auto indexed = m_semanticIndex.constFind(id.value);
    if (indexed == m_semanticIndex.cend() || indexed->first != head) {
        // The index is derived data. Rebuild only from a verified canonical log;
        // a questionable or undecodable history yields no semantic answer.
        if (m_store.historyBreakpoint(id)) {
            m_error = QStringLiteral("cannot build semantic index from unverifiable history");
            return std::nullopt;
        }
        QList<QPair<Seq, SemanticEventKind>> entries;
        for (const Event &event : m_store.eventsUpTo(id, head)) {
            std::optional<SemanticEventKind> eventKind;
            if (std::holds_alternative<ReplaceBody>(event.operation)
                || std::holds_alternative<ApplyDelta>(event.operation))
                eventKind = SemanticEventKind::Edit;
            else if (std::holds_alternative<InsertBlock>(event.operation))
                eventKind = SemanticEventKind::Contribution;
            else if (std::holds_alternative<AddParticipant>(event.operation)
                     || std::holds_alternative<RemoveParticipant>(event.operation))
                eventKind = SemanticEventKind::ParticipantChange;
            if (eventKind)
                entries.append(qMakePair(event.seq, *eventKind));
        }
        m_semanticIndex.insert(id.value, qMakePair(head, entries));
        indexed = m_semanticIndex.constFind(id.value);
    }

    for (const auto &entry : indexed->second) {
        if (entry.first > after && entry.first <= *visible && entry.second == kind)
            return SemanticEventResult{*visible, entry.first};
    }
    return SemanticEventResult{*visible, std::nullopt};
}

std::optional<int> StoreConversationSource::pendingOperationCount() const
{
    if (m_actor.isNull())
        return 0;
    const PendingOutgoingCount count = m_local.pendingOutgoingOperationCount(m_actor);
    if (const auto *failure = std::get_if<Failed>(&count)) {
        m_error = failure->reason;
        return std::nullopt;
    }
    m_error.clear();
    return std::get<int>(count);
}

QString StoreConversationSource::describe() const
{
    // This is always a client-side cache diagnostic. The server's EventStore
    // remains canonical in network mode.
    return m_cache ? QStringLiteral("local cache (%1)").arg(m_store.path())
                   : QStringLiteral("local cache without projections (%1)").arg(m_store.path());
}

std::optional<Seq> StoreConversationSource::visibleSeqFor(const ConversationId &conversation) const
{
    if (!m_store.isOpen())
        return std::nullopt;

    if (m_cache && m_cache->membershipKnown() && !m_cache->isAuthorized(conversation))
        return std::nullopt;

    if (!m_cache) {
        if (!m_store.actorMayRead(conversation, m_actor))
            return std::nullopt;
        return m_store.committedSeq(conversation);
    }

    QSqlDatabase db = m_cache->connection();

    if (!db.isValid())
        return std::nullopt;

    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT s.seq_high_water FROM conversation_state AS s\n"
        "WHERE s.conversation_id = ?1\n"
        "  AND EXISTS (SELECT 1 FROM participant AS p\n"
        "              WHERE p.conversation_id = s.conversation_id AND p.actor = ?2\n"
        "                AND p.left_seq IS NULL)"));
    query.addBindValue(conversation.value);
    query.addBindValue(m_actor.address);

    if (!query.exec()) {
        m_error = QStringLiteral("visibility query failed for %1: %2")
                      .arg(conversation.value, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next())
        return std::nullopt;

    return Seq{query.value(0).toLongLong()};
}

} // namespace Wave
