// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"
#include "wave/Position.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

/// The GUI's read side: what conversations exist, what one of them looks like,
/// and when any of that changed. It also reports a local pending-operation count
/// for status text; pending work never becomes part of `ConversationView`.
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
///   * **No `digest` derivation above this line.** Same argument as `unread`: the
///     consumer asks for the latest change this actor may see and does not decide
///     which event that is, how long an excerpt of it should be, or which
///     operations count as activity at all. A list model that picks the newest event
///     out of a view it was handed is a widget reading the log, and §7.3's
///     "not visible" and "no change" would quietly become the same row.
///
/// ## Why the view is a value
///
/// `ConversationView` is a snapshot, not a handle. A pane cannot write through
/// it, so "the GUI mutated conversation state without appending an event" is not
/// a mistake available here — the only way to change anything is `WaveTransport`.
namespace Wave
{

/// The most recent change a conversation has had, as something a row can show.
///
/// ## Why this is a value and not a rendering
///
/// `wave-impetus.md` is the argument: "that matters because if Alice changes three
/// paragraphs and Bob adds a participant, those are all *new activity*, despite no new
/// 'message' necessarily existing." A list that shows a title per conversation cannot
/// express that, which is why the middle pane had become a column of bare titles.
///
/// The *shape* is here and the *presentation* is not. `text` is a bounded excerpt with
/// no formatting, and the pane decides how to paint it. The reason it is bounded **here**
/// is that a `BlockSummary::body` can be arbitrarily long and a list row must not ship a
/// whole paragraph to the middle pane; the reason it is *not* elided to a pixel width here
/// is that the source does not know the row's width and must not be told.
///
/// ## What "the latest change" means
///
/// The highest-`seq` event **this actor may see**. That qualifier is §3.1, not caution:
/// `visible_seq` is what bounds this actor's view of the conversation, so a digest computed
/// without it would describe an event the actor has no right to read. At stage 1, where the
/// only writer is the local actor, the two are always equal, which is exactly why an
/// implementation that forgot the bound would pass every test here.
///
/// A `None` digest means **"nothing this actor may see"**, which is not the same as "nothing
/// happened". A pane must render those differently: an empty conversation the actor cannot see
/// is a different thing from a conversation that has never changed.
struct ConversationDigest
{
    /// Which kind of change it was, so a pane can pick a verb without parsing text.
    ///
    /// A pane that inferred the verb from `text` would be translating a protocol fact back
    /// into English with a substring test, and `block.insert` and `block.replace_body` carry
    /// the same field.
    enum class Kind : std::uint8_t {
        /// Nothing this actor may see. See the note above.
        None,
        /// §4.1. `text` is the title it was created with, which may legitimately be empty.
        Created,
        /// §4.2. `text` is the new title.
        Renamed,
        /// §4.3. `text` is the address that was granted, and the granted role.
        ParticipantAdded,
        /// §4.4. `text` is the address that was revoked.
        ParticipantRemoved,
        /// §4.5, §4.6. `text` is the body's first line.
        Body,
        /// §4.8. `text` is empty — the flag is the whole of the operation, and §4.8 is why
        /// the content is still there.
        BlockDeleted,
        /// §4.7. Reserved. Nothing sends it at stage 1, and a `None` must not be used to
        /// mean "moved", because that would make "invisible" and "moved" the same row.
        BlockMoved,
    };

    Kind kind = Kind::None;

    /// Who caused it. The source knows; a pane must not read it out of `text`.
    Actor actor;

    /// The excerpt, as a bounded single line. Empty when the change had no text to show —
    /// a deletion, and a creation with an empty title.
    QString text;

    /// The event this came from.
    ///
    /// Present so "the latest change" is checkable rather than asserted about, and so a
    /// pane can reason about *what it has already shown*. `None` carries a null `seq`,
    /// because there is no event to point at.
    std::optional<Seq> seq;

    friend bool operator==(const ConversationDigest &, const ConversationDigest &) = default;
};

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

    /// Filed away with Done: **this is what the Inbox filter is.** Not `unread`.
    ///
    /// The two are independent, and ADR 0008 is why that matters. Unread means activity past
    /// `last_seen_seq`; archived means the user pressed Done. A wave can be archived and still
    /// unread — somebody edits it afterwards — and a wave can be unarchived and read. The filter
    /// used to be `unread`, which meant *looking at* a wave took it out of the Inbox, because
    /// opening a wave marked it read. That is a filter answering a question nobody asked.
    bool archived = false;

    /// The latest change this actor may see. Computed by the source, never by the
    /// list model: a digest derived in a widget is a widget reading the log.
    ConversationDigest digest;

    friend bool operator==(const ConversationSummary &, const ConversationSummary &) = default;
};

/// A private child that the current actor may read, anchored into this parent.
/// This is a visibility projection from two independently authorized objects,
/// never an event or a grant of access in either direction.
struct SubConversationLink
{
    ConversationId conversation;
    Position position = Position::null();

    friend bool operator==(const SubConversationLink &, const SubConversationLink &) = default;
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
    QList<InlineFormatRun> formattedRuns;
    QList<AttachmentReference> attachments;
    std::optional<ChecklistData> checklist;
    QString unsupportedBody;
    QString canonicalBody;
    QList<SubConversationLink> subConversations;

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
    /// The durable identity inside the anchor block, or null for whole-block.
    Position anchorPosition = Position::null();
    /// Current local resolution; `Detached` still keeps the thread and token.
    AnchorResolution positionResolution = ResolvedOffset{0};
    QList<BlockSummary> blocks;

    friend bool operator==(const ThreadSummary &, const ThreadSummary &) = default;
};

/// One open conversation, whole. A value: see the header.
struct ConversationView
{
    ConversationId id;
    QString title;
    Actor creator;
    /// Present only to a current member when this conversation is an anchored
    /// private child. It lets the shell enforce ADR 0018's one-level limit.
    std::optional<ConversationAnchor> subConversationAnchor;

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

    /// Where **this view** is cut. At the head it equals `headActivity`; scrubbed back, it is the
    /// sequence the view was folded to, which is what makes it the scrubber's position.
    ///
    /// Named for what it is rather than for what it usually is, because the two differ exactly
    /// when the interesting thing is happening. A field that is "the head, except when you are
    /// looking at the past" is a field nobody can reason about.
    Seq lastActivity;

    /// The conversation's high-water mark: the highest `seq` this actor may see. The *other* end
    /// of the scrubber.
    ///
    /// Present so the control has both ends from one value and the pane keeps no remembered copy
    /// of where the head was. That matters because a remembered head is a second source of truth
    /// that goes stale the moment somebody else writes — and a scrubber whose maximum is stale
    /// cannot reach the state the user is in.
    Seq headActivity;

    /// Whether this conversation has been filed away with Done, so the pane can say so.
    ///
    /// On the view as well as the summary because the *header* is where Done lives, and a
    /// button that must guess whether the wave is already filed is a button that guesses.
    /// `ConversationSummary::archived` is the same fact for the list; this is the same fact for
    /// the open wave.
    bool archived = false;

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

    /// The conversation as it stood at `upTo` — T-117, §9.2, and the replacement for T-109's
    /// slider. "Nothing" means the same thing it means above: not visible.
    ///
    /// ## Why this is a read on the source
    ///
    /// Playback was cancelled as a *widget* and reinstated as a *method*. T-109 proposed a
    /// slider wired from the pane, which could only replay by reaching past this seam — and
    /// `AGENTS.md`'s first rule is that the seams are the product. The alternative that was
    /// rejected is not "do it in the store", it is "hand the shell a store pointer and let it
    /// fold", which is ADR 0007's exact failure. The cut happens behind here.
    ///
    /// ## What `upTo` is bounded by, and who bounds it
    ///
    /// `upTo` is a *request*. The answer is bounded by **both** it and what this actor may see,
    /// and the source takes the smaller. Asking for a sequence past `visible_seq` yields the head,
    /// not a disclosure — §3.1 does not care that the sequence number came from a local widget.
    ///
    /// A `upTo` of zero, or `NoSeq`, means "before anything happened": a conversation with an
    /// identity and no content. That is a legitimate moment to scrub to and it is **not** the
    /// same answer as "not visible".
    ///
    /// ## The head is this method
    ///
    /// The default implementation returns `conversation(id)` when `upTo` is the head and folds a
    /// prefix otherwise, and a source with no history answers the head for every `upTo`. So the
    /// single-renderer promise holds: `NoSeq` and `seq 0` are the two ends, and "everything" is
    /// one end of one control.
    ///
    /// Nothing here writes. Playback reads, and the log is not a place a viewer leaves marks.
    virtual std::optional<ConversationView> conversation(const ConversationId &id, Seq upTo) const
    {
        Q_UNUSED(upTo)
        return conversation(id);
    }

    /// Find the next event of `kind` after `after`, bounded by current access.
    /// Sources without history return no result.
    virtual std::optional<SemanticEventResult> nextSemanticEvent(
        const ConversationId &id, Seq after, SemanticEventKind kind) const
    {
        Q_UNUSED(id)
        Q_UNUSED(after)
        Q_UNUSED(kind)
        return std::nullopt;
    }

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

    /// T-116, ADR 0008: files `conversation` away — `archived` set **and** the cursor advanced
    /// to the visible high-water mark.
    ///
    /// This is what the Inbox filter reads, and the reason it exists as a verb rather than as
    /// `markRead` plus a flag is that the two halves must land together. "Filed away but still
    /// unread" hides a wave the user wants; "caught up but still in the Inbox" nags them about
    /// a wave they filed.
    ///
    /// **Opening a wave does not call this, and does not call `markRead` either.** Read state is
    /// paint; Done is the action. The old product rule was "opening advances the cursor", and it
    /// meant the wave you had just chosen to read dropped out of the Inbox in the same gesture —
    /// so the list you were scanning changed under you as you read it.
    ///
    /// §3.1 first: a conversation this actor may not see must answer false, because recording a
    /// cursor or an archive flag for content this client was never sent is the state §6
    /// describes as arising from an ACL change and must not be manufactured.
    ///
    /// Like `markRead`, the default is a no-op returning true so a source with no durable read
    /// state behaves rather than refusing, and a failure is reported and never fatal.
    virtual bool markDone(const ConversationId &conversation)
    {
        Q_UNUSED(conversation)
        return true;
    }

    /// Number of durably queued operations waiting for the host. This is a local
    /// status hint, never part of the shared conversation view or its history.
    /// Sources without a durable outgoing queue report zero.
    virtual std::optional<int> pendingOperationCount() const { return 0; }

    /// A human-readable name for logs and diagnostics. **Never branch on this.**
    virtual QString describe() const = 0;

Q_SIGNALS:
    /// The local outgoing queue count changed; it does not imply shared history changed.
    void pendingChangesChanged();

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
