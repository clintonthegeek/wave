// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <optional>

/// The GUI's read side: what conversations exist, what one of them looks like,
/// and when any of that changed.
///
/// ## Why this is a fourth seam and not a method on an existing one
///
/// T-101 is the first task that puts widgets in front of conversation state, and
/// `EventStore::conversations()` is one call away. Calling it would make the
/// middle pane a database view, and ADR 0007 is the argument for why that is
/// rejected. The short form: the conversation list is derived from *every*
/// conversation the local user participates in, so a list maintained by
/// subscribing to one conversation's `operationsDelivered` signals has no
/// invalidation rule for the conversations it is not watching — and stage 2 is
/// exactly when somebody else starts changing those.
///
/// ## What may appear behind this interface
///
/// A SQLite handle, a replay of the event log, a verified snapshot cache, a
/// server connection's read API, a `QTimer`. All of it is the source's business
/// and none of it may be named above this line.
///
/// ## What must not
///
///   * **No storage identity.** No `QSqlDatabase`, no path, no `EventStore` and
///     no `LocalTransport` in a header that a widget includes.
///   * **No `SortKey`, ever.** ADR 0006 gives the manifest ownership of order and
///     `SortKey` has no public constructor so conversation-model code cannot
///     invent one. `ConversationView` therefore hands over *ordered block ids*.
///     A view that carried a sort key would put one field away from a
///     `QTreeWidget` with no type system left to stop it.
///   * **No `unread` derivation above this line.** The consumer asks; it does not
///     work it out from `last_seen_event_seq` and `seq_high_water` itself.
///     `wave-impetus.md` is explicit that the marker means activity you have not
///     seen — an edit to an old block and a participant change both count — and
///     T-110 implements it. If the shell computes it, T-110 arrives as a UI bug.
///   * **No branch on which source this is**, including `describe()`.
///
/// ## Why the view is a value
///
/// `ConversationView` is a snapshot, not a handle. A pane cannot write through
/// it, so "the GUI mutated conversation state without appending an event" is not
/// a mistake available here — the only way to change anything is `WaveTransport`.
namespace Wave
{

/// One row of the conversation list. Everything the middle pane renders, and
/// nothing it does not.
struct ConversationSummary
{
    ConversationId id;
    /// The conversation's own title. Empty when it has never been renamed (§4.2
    /// leaves the initial title empty), and a pane must say so rather than
    /// inventing "Untitled" that later disagrees with the log.
    QString title;

    /// §3.1's current member set, in a stable order — see the note on ordering
    /// below. Membership, not roles: the GUI has no authorisation decisions to
    /// make.
    QStringList participants;

    /// The conversation's high-water mark: the highest `seq` folded in (§5). The
    /// middle pane's ordering key and what `unread` is measured against.
    Seq lastActivity;

    /// `lastActivity` past this user's `last_seen_event_seq`, computed by the
    /// source. See the header's "what must not".
    bool unread = false;

    friend bool operator==(const ConversationSummary &, const ConversationSummary &) = default;
};

/// One ordered block, as the renderer receives it.
struct BlockSummary
{
    BlockId id;
    QString body;
    Actor author;
    Revision revision = NoRevision;
    /// §4.8's soft delete. A deleted block keeps its identity — anchored replies
    /// survive it — so the renderer shows it struck through rather than dropping
    /// it, which is Wave's `<blip deleted="true">`.
    bool deleted = false;

    friend bool operator==(const BlockSummary &, const BlockSummary &) = default;
};

/// One thread's ordered blocks. Order is established by the manifest (§5's
/// `ORDER BY sort_key, block_id COLLATE BINARY`); the GUI receives it resolved
/// and never learns how.
struct ThreadSummary
{
    ThreadId id;
    /// Set for a reply thread: the block it is anchored to. This is the anchor
    /// rule made visible — a reply attaches to a *block id*, so inserting text
    /// elsewhere never detaches it, and there is no offset in this struct to
    /// invalidate.
    std::optional<BlockId> anchorBlock;
    QList<BlockSummary> blocks;

    friend bool operator==(const ThreadSummary &, const ThreadSummary &) = default;
};

/// One open conversation, whole. A value: see the header.
struct ConversationView
{
    ConversationId id;
    QString title;
    Actor creator;

    /// §3.1's current member set. Membership, not roles — and **ordered**: join
    /// order, oldest member first.
    ///
    /// The order is part of the contract rather than an incidental detail, because a
    /// consumer is entitled to render it as a row of chips and let a reader learn where
    /// each person sits. This header said "a stable order" from the start while
    /// `StoreConversationSource` iterated a `QHash`, and Qt randomises `qHash`'s seed
    /// per process — so the participant strip came back in a different order in every
    /// launch. Found by running the same window against one database twice and
    /// comparing, which no test suite does about itself. `ConversationSummary` says the
    /// same thing in fewer words; T-115's digest colours depend on it.
    QStringList participants;

    Seq lastActivity;

    /// Root thread first, then reply threads (§4.5.1's derived ids). Ordered
    /// here, not by the widget.
    QList<ThreadSummary> threads;

    friend bool operator==(const ConversationView &, const ConversationView &) = default;
};

/// The read side of a conversation, and the only thing a widget may ask about
/// conversation state.
///
/// Implementations: `EmptyConversationSource` (T-101, ships with the shell and
/// reports nothing), `StoreConversationSource` (T-102, reads the event log),
/// and whatever a stage-5 snapshot cache needs.
class ConversationSource : public QObject
{
    Q_OBJECT

public:
    explicit ConversationSource(QObject *parent = nullptr);
    ~ConversationSource() override;

    ConversationSource(const ConversationSource &) = delete;
    ConversationSource &operator=(const ConversationSource &) = delete;

    /// Every conversation the local user participates in, newest activity first.
    ///
    /// Returning a list rather than exposing an index is deliberate: a
    /// conversation list is a projection, and a projection with no documented
    /// invalidation rule is a second source of truth wearing a cache's name
    /// (AGENTS.md). `conversationsChanged` is that rule.
    virtual QList<ConversationSummary> conversations() const = 0;

    /// The open conversation, or nothing. "Nothing" means the conversation is not
    /// visible to this user — which is the answer §3.1 requires for a
    /// non-participant, and is why it is an empty optional rather than a
    /// refusal or an empty view.
    virtual std::optional<ConversationView> conversation(const ConversationId &id) const = 0;

    /// §6: records that this user has read `conversation` up to what they can see.
    ///
    /// On this interface, beside the reads, and not as a separate "read state"
    /// seam. The reason is that `unread` is already computed behind this interface
    /// by contract — so a caller that can ask "is this unread" and cannot say "I
    /// have read it" would have to be handed the cursor too, and a widget holding
    /// `last_seen_event_seq` is how read state ends up computed in a pane. T-110
    /// makes the *semantics* precise; this is where the call goes.
    ///
    /// The default is a no-op returning true, so a source with no durable read
    /// state (a stage-1 fixture, a read-only mount) behaves as "everything stays
    /// unread" rather than refusing the call.
    ///
    /// Returns false when the cursor could not be advanced. Read state is local and
    /// disposable, so a failure here is reported and never fatal.
    virtual bool markRead(const ConversationId &conversation)
    {
        Q_UNUSED(conversation)
        return true;
    }

    /// A human-readable name for logs and diagnostics. **Never branch on this.**
    virtual QString describe() const = 0;

Q_SIGNALS:
    /// Anything behind `conversations()` changed: a conversation appeared, was
    /// removed, was renamed, gained or lost a participant, or moved in the list.
    ///
    /// Coarse on purpose. A pane that needed to know *which* thing changed would
    /// grow a protocol here, and the correct response to a list that shifted is
    /// to re-read it — it is small, and it is a cache over replay.
    void conversationsChanged();

    /// The open conversation's own content changed: new blocks, an edited body,
    /// a soft delete, a participant change. Emitted in addition to
    /// `conversationsChanged`, never instead of it.
    void conversationChanged(const Wave::ConversationId &conversation);
};

} // namespace Wave
