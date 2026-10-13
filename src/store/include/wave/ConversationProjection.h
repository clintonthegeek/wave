// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Document.h"
#include "wave/Event.h"
#include "wave/EventStore.h"
#include "wave/Operation.h"
#include "wave/Types.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSqlDatabase>
#include <QString>

#include <memory>
#include <optional>

/// §5's read model, as a value, and the reducer that builds it.
///
/// ## Why this is a fold and not a class with methods
///
/// `fold(state, event) -> state'` reads nothing but its two arguments, writes
/// nothing but its result, and consults no clock, no counter, no database and no
/// random source. That is not tidiness; it is the property three separate
/// requirements need:
///
///   * §9.2 playback to an arbitrary `seq`, **without mutating the live
///     projection**. A pure fold makes that free: playback is a fold over a prefix
///     into a fresh value, and there is no live object it could have disturbed.
///   * §5's "a rebuild MUST be achievable by dropping the derived tables and
///     replaying", and the test that does exactly that. Byte-identical output is a
///     claim about determinism, and determinism is only testable if the state
///     transition is a function.
///   * AGENTS.md's rule that every table here is a cache over replay. A cache that
///     is written by an impure step is a second source of truth wearing a cache's
///     name.
///
/// The fold is also **total**: it has no failure path, because §4's preconditions
/// are enforced when an event is *admitted* (`HostValidator`) and the log only
/// ever holds events that passed. Replay therefore never has to decide whether an
/// event is legal, which is what makes replay and admission separable at all.
///
/// ## Total, not defensive
///
/// `ConversationProjection` is the mutable carrier: it holds a `ProjectionState`,
/// owns a `Document` for body materialization, optionally owns a connection to
/// materialise the read cache into, and knows its own applied frontier. It is
/// constructible in two forms, and the difference is whether the structural
/// result is written to disk:
///
///   * **live** — folds in place over the real projection tables and keeps
///     `appliedSeq()`.
///   * **throwaway** — folds and applies bodies to its private `Document`, but
///     writes no SQL. `StoreConversationSource` builds one per playback read
///     (T-117), so §9.2's "playback MUST NOT mutate the live projection" is a
///     property of construction rather than a flag somebody has to remember.
///
///     It used to say `LocalTransport`, and it was true then: playback arrived at
///     the shell as a transport operation, so the transport built the throwaway.
///     ADR 0007 moved playback behind `ConversationSource`, and the header kept
///     the old sentence — a comment naming the wrong owner is worse than none,
///     because the next reader goes looking for the flag in a class that has
///     nothing to do with it.
namespace Wave
{

/// One block as §5's read model holds it.
///
/// `sortKey` is here because this is the manifest projection's physical storage (§5, schema
/// §0 rule 3), and conversation-model code must not read it. It is not the field
/// any query above this type should touch; it is the field `ORDER BY` needs.
struct BlockProjection
{
    BlockId id;
    ThreadId thread;
    /// Defaulted to a null key, via the same factory the decoder uses. `SortKey`
    /// deliberately has no public constructor so that *conversation-model* code
    /// cannot invent one; this is the manifest projection's physical storage (§5, schema §0
    /// rule 3), and a row genuinely has no key yet for the moment between
    /// insertion and assignment. No new public surface, and `isNull()` already
    /// exists for the gap.
    SortKey sortKey = SortKey::adoptFromStorage(QByteArray());

    QString body;
    BodyFormat bodyFormat = BodyFormat::textPlain();
    /// `Canonical::attrsJson` bytes, verbatim. Stored as bytes rather than as a
    /// `BlockAttrs` so that a rebuild reproduces the column byte-for-byte instead
    /// of re-serialising a map in whatever order it feels like.
    QByteArray attrsJson;

    Actor author;
    Revision revision = NoRevision;
    bool deleted = false;
    Seq createdSeq;
    /// The highest `seq` that changed this block in any way. §4.6 sets it on a body
    /// replacement and §5 lists it as a block field, so a move sets it too: a move
    /// changed the block. It is what makes "what changed in this conversation"
    /// answerable without scanning the log.
    Seq lastChangedSeq;

    friend bool operator==(const BlockProjection &, const BlockProjection &) = default;
};

struct ThreadProjection
{
    ThreadId id;
    /// Null for the root thread; §4.5.1's derived id for a reply thread.
    std::optional<BlockId> anchorBlock;
    Seq createdSeq;
    /// Null for whole-block replies; immutable once the first inline reply is accepted.
    Position anchorPosition = Position::null();

    friend bool operator==(const ThreadProjection &, const ThreadProjection &) = default;
};

struct ParticipantProjection
{
    Actor actor;
    Role role = Role::Participant;
    Seq joinedSeq;
    /// Null while a member. Schema §1.4 keeps the row after removal precisely so
    /// "when did Bob join and leave" is answerable from replay.
    std::optional<Seq> leftSeq;

    bool isMember() const { return !leftSeq.has_value(); }
    /// The highest `seq` that changed this membership, from the schema's own two
    /// columns rather than from a third one. Used for §11's inversion check.
    Seq lastTouchedSeq() const
    {
        return leftSeq && leftSeq->value > joinedSeq.value ? *leftSeq : joinedSeq;
    }

    friend bool operator==(const ParticipantProjection &, const ParticipantProjection &) = default;
};

/// One row of `block_contributor`, folded from the log.
///
/// Schema §1.4 is emphatic that this is never self-declared: Wave had no author
/// field at all and `<contributor>` was document content that resolved first-wins
/// by transform order, so authorship was forgeable. §4.6 folds the editing actor
/// in and `block.insert` folds the author in, and nothing else can.
struct ContributorProjection
{
    Actor actor;
    Seq firstSeq;
    Seq lastSeq;

    friend bool operator==(const ContributorProjection &, const ContributorProjection &) = default;
};

/// §5's read model for one conversation, complete and in memory.
struct ProjectionState
{
    /// Identity, and immutable after creation — schema §0 rule 2. Everything
    /// mutable lives in the fields below, which is what makes "the log is
    /// canonical" structurally true rather than aspirational.
    ConversationId conversation;
    Host host;
    Actor creator;
    qint64 createdAt = 0;

    QString title;
    /// The highest `seq` folded in. §5: "the high-water mark of applied events, not
    /// an independent field".
    Seq seqHighWater;
    /// §2.1's durably-persisted frontier. It equals `seqHighWater` after a replay
    /// and that is not a coincidence: every append is committed transactionally
    /// before it is applied, so a rebuild from `committed_seq` is a rebuild of
    /// everything. The distinction exists for the window between commit and apply,
    /// and §2.1's crash rule — rebuild from `committed_seq`, discard or re-apply
    /// beyond it — is what closes it.
    Seq committedSeq;

    QHash<QString, ThreadProjection> threads;        ///< by thread id
    QHash<QString, BlockProjection> blocks;          ///< by block id
    QHash<QString, QList<ContributorProjection>> contributors; ///< by block id
    QHash<QString, ParticipantProjection> participants;       ///< by actor address

    friend bool operator==(const ProjectionState &, const ProjectionState &) = default;

    // --- lookups, all of which answer "absent" rather than "empty" ------------

    const ThreadProjection *thread(const ThreadId &id) const;
    const BlockProjection *block(const BlockId &id) const;
    const ParticipantProjection *participant(const Actor &actor) const;
    bool hasThread(const ThreadId &id) const { return thread(id) != nullptr; }
    bool hasBlock(const BlockId &id) const { return block(id) != nullptr; }
    bool hasParticipant(const Actor &actor) const { return participant(actor) != nullptr; }
    /// A *current* member, which is the only thing §3.1's authorisation reads.
    bool isMember(const Actor &actor) const
    {
        const auto *row = participant(actor);
        return row != nullptr && row->isMember();
    }
    bool isOwner(const Actor &actor) const
    {
        const auto *row = participant(actor);
        return row != nullptr && row->isMember() && row->role == Role::Owner;
    }

    /// Blocks of one thread in canonical order: schema §1.5's
    /// `ORDER BY sort_key, block_id COLLATE BINARY`, with `block_id` breaking ties
    /// so two replicas cannot disagree on placement.
    QList<BlockId> threadOrder(const ThreadId &id) const;

    /// Threads with at least one block. §4.8: deleting the last block in a thread is
    /// legal and "the thread becomes empty and is discarded by the read model", so
    /// the row stays (a live anchor may still name it) and the *reader* drops it.
    QList<ThreadId> visibleThreads() const;

    /// The thread a block sits in, and the derived thread for an anchor. §4.5.1:
    /// `thread_id = "t:" + first 16 hex of sha256(anchor_block_id)`, so two replies
    /// to one block share a thread and a reply thread outlives its anchor.
    static ThreadId threadIdFor(const std::optional<ThreadId> &parent,
                                const std::optional<BlockId> &anchor);

    /// §4.7: true when making `block` a member of `thread` would make a thread its
    /// own ancestor. Walks the thread tree by anchor blocks rather than by a
    /// parent column, because §5 keeps the tree as blocks and threads, not as a
    /// nested structure.
    bool wouldCycle(const BlockId &moved, const ThreadId &target) const;

    /// §4.5.2: the ordering key an intent resolves to against *this* state. The
    /// named neighbour must be in the same thread; an empty thread's first block
    /// gets `OrderKeys::first()`.
    QByteArray resolveIntent(const ThreadId &thread, const std::optional<InsertIntent> &intent) const;
};

/// The fold. `(state, event) -> state'`, and nothing else.
ProjectionState fold(const ProjectionState &before, const Event &event);

/// The mutable carrier. See the namespace comment for why it exists separately
/// from `fold`.
class ConversationProjection
{
public:
    /// A projection that materialises into the projection tables of `database`.
    /// `database` must already have the schema applied.
    ConversationProjection(QSqlDatabase database,
                           ProjectionState state,
                           std::unique_ptr<Document> document = {});

    ConversationProjection(const ConversationProjection &) = delete;
    ConversationProjection &operator=(const ConversationProjection &) = delete;

    /// A throwaway over `state`: folds, and never writes. This is §9.2's playback.
    static ConversationProjection throwaway(ProjectionState state = {},
                                             std::unique_ptr<Document> document = {});

    /// Builds a throwaway by folding the log of `conversation` in `store` up to and
    /// including `toSeq`. Never touches `store`'s tables and never touches any
    /// other projection. A gap in `seq` is not an error: §2 says a gap is what an
    /// ACL-filtered event looks like from outside.
    static ProjectionState replayTo(const EventStore &store,
                                    const ConversationId &conversation,
                                    Seq toSeq);

    /// Folds `event` in and returns the new state. Also materialises the change if
    /// this projection is live; the return value is the same either way, which is
    /// what makes the two forms interchangeable.
    ProjectionState apply(const Event &event);

    /// Folds a range in submission order, as a batch commits (§7.1).
    ProjectionState applyAll(const QList<Event> &events);

    /// SQL failures leave both the stored and in-memory projection unchanged.
    QString lastError() const { return m_error; }

    const ProjectionState &state() const { return m_state; }
    /// Body content is projected through the neutral document seam. Structure
    /// remains in `state()` and the SQL manifest tables.
    Document &document() { return *m_document; }
    const Document &document() const { return *m_document; }
    Seq appliedSeq() const { return m_state.seqHighWater; }
    bool isLive() const { return m_live; }

    /// Transactionally replaces only this conversation's projection rows from
    /// verified history. Failure leaves its previous rows/state intact; lastError
    /// carries the diagnosis. Other conversations and canonical rows are untouched.
    bool rebuild(const EventStore &store, const ConversationId &conversation);

    /// Rebuilds this conversation's projection using an already-open transaction
    /// on `database`. Used when a complete replica page and its projection must
    /// commit or roll back together.
    bool rebuildInTransaction(const EventStore &store,
                              const ConversationId &conversation);

    /// The tables this class owns, in the order the byte-comparison test walks them.
    static QList<QByteArray> projectionTables();

private:
    bool rebuildImpl(const EventStore &store, const ConversationId &conversation,
                     bool manageTransaction);
    ProjectionState applyUnchecked(const Event &event);
    void applyDocumentEvent(const ProjectionState &before, const Event &event);
    void rebuildDocument(const ProjectionState &state);
    QString m_error;
    /// Upserts `conversation_state`. One row, whole-row replace, because the fold
    /// owns all three of its columns and a partial update would be a second writer.
    void writeConversationState();

    QSqlDatabase m_database;
    bool m_live = false;
    ProjectionState m_state;
    std::unique_ptr<Document> m_document;
};

} // namespace Wave
