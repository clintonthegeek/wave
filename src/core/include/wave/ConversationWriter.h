// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/WaveTransport.h"
#include "wave/ConversationRecovery.h"
#include "wave/Document.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>

#include <optional>

namespace Wave
{

/// The write side: appending and editing a conversation's content.
///
/// ## Why this exists at all, given `WaveTransport` can already carry an operation
///
/// Because somebody has to decide *what the operation is*. `WaveTransport` carries
/// `OperationBatch` and is deliberately ignorant of what is in it; the code that turns
/// "the user typed this and pressed return" into an `InsertBlock` naming a thread and
/// an anchor has choices the protocol does not make for it — which thread, what
/// position intent, which id. Collecting those choices here means the GUI never
/// assembles an operation by hand.
///
/// ## Why it is not part of `ConversationSource`
///
/// The read side and the write side are different in kind. `ConversationSource` hands
/// out values that cannot be written through; this produces operations that are
/// submitted and may be rejected. Merging them would give the widget layer something
/// that both reads state and decides how to change it, which is the shape of thing
/// `AGENTS.md`'s first rule is about.
///
/// ## It owns nothing durable
///
/// Every write here becomes an `OperationBatch` handed to a `WaveTransport`. No queue,
/// no cache, no undo stack. Stage 5's outgoing queue is a separate decision and a
/// separate class, and adding one now would be a guess about where it belongs.
class ConversationWriter : public QObject
{
    Q_OBJECT

public:
    /// Takes a transport it does not own; `transport` must outlive this. A null
    /// transport is legal and every method returns `false` with `lastError()` set,
    /// because "no way to write" is a configuration state rather than a crash.
    explicit ConversationWriter(WaveTransport *transport, QObject *parent = nullptr);
    ~ConversationWriter() override;

    /// Who submissions are made as. The same identity the read side uses, and it
    /// must be set: §7.1 says a batch carries no actor because the *envelope* is
    /// authenticated, so a transport has to be told who it is speaking for.
    void setActor(const Actor &actor);
    const Actor &actor() const { return m_actor; }

    /// Optional engine-neutral local editor path. When installed, ordinary body
    /// edits are converted to an opaque update against the expected revision.
    /// An unsupported result falls back to ReplaceBody for compatibility.
    using TextUpdateFactory = std::function<DocumentUpdateResult(
        const ConversationId &, const BlockId &, Revision, const QString &)>;
    void setTextUpdateFactory(TextUpdateFactory factory) { m_textUpdateFactory = std::move(factory); }

    /// What happened to one submission, as far as the caller can know *now*.
    ///
    /// `InFlight` is the honest answer for a transport that has not answered yet, and it
    /// is the case stage 2 makes ordinary. It exists because the previous shape — a
    /// `bool` meaning "applied", with "the host answered nothing" folded into failure —
    /// could not tell a pending submission from a refused one, so a caller had to either
    /// block or treat every network round trip as an error.
    ///
    /// `Failed` is T-204 and is here because **`Refused` was quietly doing two jobs.** A
    /// `Refused` verdict means §7.3's authorisation refusal: the host says no and may not say
    /// why. A `Failed` outcome means the opposite — the batch was well-formed, the host broke,
    /// and a retry may well commit it. Folding that into `Refused` would tell a user their
    /// paragraph was not allowed, which is a false statement about an authorisation, and the
    /// distinction is one a UI phrases very differently.
    ///
    /// It also **aborts a process** if it is not handled: `judge()` had an assertion for
    /// "unhandled `OperationOutcome` alternative" and `Failed` is one of the four the protocol
    /// defines. It was unreachable while every write was synchronous and local — and
    /// `WebSocketTransport` produces exactly `Failed` outcomes for every batch submitted while
    /// offline, so the first stage-2 client to lose its network would have hit it.
    enum class Submission : std::uint8_t {
        Applied,  ///< The host committed it.
        Refused,  ///< The host said no, and said why (§7.3).
        Failed,   ///< The host erred, or never reached. Nothing committed, nothing ruled on.
        InFlight, ///< Submitted; no answer yet. `lastError()` is empty.
    };

    /// A stable, unique `batch_id` for each call. Fresh on every call, never reused:
    /// §7.1 makes the id the identity of a *submission*, and reusing one would make a
    /// new action look like a retry of an old one and be silently ignored.
    ///
    /// Exposed as a static so the tests can assert its shape and its uniqueness.
    static QString newSubmissionId();

    /// Appends `body` as a new block at the end of `conversation`'s root thread.
    ///
    /// §4.5.1: the root thread is named `root` literally, and §4.5 requires exactly
    /// one of `parent_thread_id` / `anchor_block_id`, so a root append names the
    /// thread and no anchor. Passing neither is `AmbiguousTarget`, which is not a
    /// subtle way to say "root".
    ///
    /// No position intent is sent. `InsertIntent` (§4.5.2) is for "immediately after
    /// this named block", and "at the end" needs no named neighbour — sending an intent
    /// naming the last block would be a claim that could become wrong between the read
    /// and the write, and `NamedBlockMissing` would reject it for no good reason.
    ///
    /// The returned id is the new block's and is generated *before* submission, so an
    /// optimistic render can carry the id the log will hold. Empty only when the
    /// submission was refused outright.
    ///
    /// `submission()` reports whether the host has committed it yet: `Applied`,
    /// `Refused`, or `InFlight`. At stage 1's synchronous transport the third cannot
    /// happen; at stage 2 it is the common case and the caller keeps its optimistic copy
    /// until `submitted` or `submissionFailed`.
    std::optional<BlockId> appendToRoot(const ConversationId &conversation, const QString &body);

    /// Appends a validated structured body at the end of the root thread.
    /// The operation is still the existing `block.insert`; only its explicit
    /// body format differs from a plain-text contribution.
    std::optional<BlockId> appendTypedToRoot(const ConversationId &conversation,
                                             const QString &body,
                                             BodyFormat format);

    /// §4.1: `conversation.create`. The id is generated here, 32 lowercase hex
    /// then `@` then `host.domain`, so the shell never invents one.
    ///
    /// The actor becomes the owner inside the host. This method does not also
    /// send `add_participant`. An empty title is legal (§4.2's never-renamed
    /// state). A null host is refused locally: there is no authority to name.
    ///
    /// Empty only when the submission was refused. `InFlight` still returns the
    /// id, on the same terms as `appendToRoot`.
    std::optional<ConversationId> createConversation(const Host &host, const QString &title);

    /// §4.1.1: create a one-level private child on the parent's home and invite
    /// selected actors in the same atomic batch. The home rechecks parent
    /// membership, the live root anchor and provider trust; a replica forwards
    /// this anchored-create batch under ADR 0030.
    std::optional<ConversationId> createSubConversation(const Host &home,
                                                        const ConversationId &parent,
                                                        const BlockId &anchor,
                                                        const QString &title,
                                                        const QList<Actor> &invitees);

    /// §4.5 plus §4.5.2: a new block in an existing thread, placed by intent.
    ///
    /// `parent_thread_id` is set and `anchor_block_id` is not. A reply thread is
    /// born with `appendReply`, which is the call that has an anchor and no
    /// position. This call is how a paragraph lands between two neighbours.
    ///
    /// `InsertIntent::end()` is legal. `appendToRoot` still sends no intent,
    /// because "at the end" must not name the current tail: that name can be
    /// stale by the time the host reads it.
    std::optional<BlockId> insertInThread(const ConversationId &conversation,
                                          const ThreadId &thread,
                                          const InsertIntent &intent,
                                          const QString &body);

    Submission submission() const { return m_lastSubmission; }
    QString lastSubmittedBatchId() const { return m_lastSubmittedBatchId; }

    /// §4.6: `ReplaceBody(expected_revision, body)`.
    ///
    /// `expectedRevision` is mandatory and must be the revision the caller was shown.
    /// That is the whole of §4.6's conflict detection: a stale revision is rejected
    /// rather than silently overwritten, which is what T-205 turns into a user-visible
    /// conflict at stage 2. Sending `NoRevision` would be a client asserting it expects
    /// the block not to exist, and it would be rejected — correctly.
    bool replaceBody(const ConversationId &conversation,
                     const BlockId &block,
                     Revision expectedRevision,
                     const QString &body);

    /// Whole-body typed replacement. This deliberately bypasses the shared-text
    /// update factory because the payload is declarative structured state.
    bool replaceTypedBody(const ConversationId &conversation,
                          const BlockId &block,
                          Revision expectedRevision,
                          const QString &body,
                          BodyFormat format);

    /// Publishes one opaque Document update. The caller creates and retains the
    /// exact update bytes from its local document session; the writer does not
    /// reinterpret engine data or mint an event-local producer identity.
    bool applyTextUpdate(const ConversationId &conversation,
                         const BlockId &block,
                         const QByteArray &update,
                         std::uint64_t documentEpoch = 1);

    /// Publishes one identity-bounded formatting mutation in the same closed
    /// block.apply_delta operation used by shared text.
    bool applyFormatMutation(const ConversationId &conversation,
                             const BlockId &block,
                             const FormatMutation &mutation,
                             std::uint64_t documentEpoch = 1);

    /// Ephemeral editor presentation, forwarded through the neutral transport.
    /// The caret is a QString/Qt UTF-16 code-unit offset for drawing only; it is
    /// never an ADR 0009 position. Offline previews are dropped by transport.
    void publishDraft(const DraftPreview &draft);
    void withdrawDraft(const ConversationId &conversation, const BlockId &block);

    /// §4.6's conflict is `Rejected(StaleRevision)`. The pane turns that into the
    /// conflict the user resolves; this flag is how it tells a stale revision from
    /// every other rejection. The reason code is read here because it is the writer's.
    bool lastWasAStaleRevision() const { return m_lastWasStaleRevision; }

    /// §4.2: `conversation.rename { title }`.
    ///
    /// The cheapest operation in the protocol and the cheapest proof that a conversation
    /// is an object rather than a stream: a rename is not a block, not a reply and not
    /// content, yet it has to move the title in the header *and* in the wave list, and
    /// §4.2 makes it owner-only while `AppendBlock` is not. A wave you can name is a
    /// different object from a mailbox you receive into.
    ///
    /// §4.2 says last write wins by `seq` with no merge, so there is no
    /// `expected_revision` here — unlike `replaceBody`, and deliberately: renaming is not
    /// concurrently editable, and pretending otherwise would invent a conflict this
    /// operation does not have.
    ///
    /// An empty title is *not* special-cased into a fallback. §4.2's precondition is the
    /// owner's and nothing else, and a conversation that has never been renamed has an
    /// empty title (T-102's note); renaming it back to empty means exactly that.
    bool rename(const ConversationId &conversation, const QString &title);

    /// §4.3: `conversation.add_participant { participant, role }`.
    ///
    /// `role` is a parameter rather than being hard-coded, because §4.3's inverse is "restore
    /// the previous role with `add_participant`" — a writer that could only ever grant
    /// `Participant` could not express its own inverse, and the inverse is what undo needs.
    ///
    /// Owner-only, and the refusal is *refusal* rather than rejection: §3.1's rule that a
    /// conversation always has at least one owner is stated as a refusal precisely because
    /// refusing discloses strictly less. `HostValidator` already gets that right and this
    /// does not second-guess it.
    ///
    /// Returns false with `lastError()` set when refused. There is no optimistic copy: a
    /// participant that was not granted must not appear in the header, and the alternative —
    /// showing a name the log does not hold — is the same lie as showing a block the host
    /// refused.
    bool addParticipant(const ConversationId &conversation, const Actor &participant, Role role);

    /// §4.4: `conversation.remove_participant { participant }`.
    ///
    /// Revokes *future* disclosure and does not recall what was already delivered. §4.4 says
    /// so in a blockquote about the network, and the GUI must not pretend otherwise: removing
    /// somebody from a wave does not unsend them the conversation, and a UI that implied it
    /// would be lying in a direction nobody can undo.
    bool removeParticipant(const ConversationId &conversation, const Actor &participant);

    /// §4.8: `block.set_deleted { block_id, deleted }`.
    ///
    /// One method taking the flag rather than a `delete` and a `restore`, because §4.8 is
    /// a *boolean setter* on an existing block and the spec says so for a reason: content
    /// is retained, so nothing about a restore differs from a delete except the flag. Two
    /// methods would let a caller learn the difference where there is none, and would each
    /// need their own tests to prove they are the same operation.
    ///
    /// This is Wave's `<blip deleted="true">` **without** Wave's destruction of inline
    /// replies — the part that makes deleting a block safe to do here at all, and the
    /// reason "delete" in this codebase never means the content is gone.
    bool setDeleted(const ConversationId &conversation, const BlockId &block, bool deleted);

    /// Inserts `body` as a reply anchored to `anchorBlock`.
    ///
    /// §4.5.1: `anchor_block_id` alone, so the reply thread is derived from the
    /// anchor's id. **No character offset appears anywhere in this call**, which is
    /// the whole point: text inserted anywhere else in the conversation cannot move
    /// this reply, because nothing about it refers to a position.
    ///
    /// Returns the new block's id, or empty with `lastError()` set. A reply to a
    /// deleted anchor is legal (§4.8) and this does not check for one.
    std::optional<BlockId> appendReply(const ConversationId &conversation,
                                       const BlockId &anchorBlock,
                                       const QString &body);

    /// Edits one durable recovery item and links a fresh immutable batch at its
    /// logical dependency position. `rebaseToRoot` is an explicit user choice for
    /// a reply whose predecessor was discarded.
    Submission replaceRecoveryContribution(const ConversationRecoveryItem &item,
                                           const QString &body,
                                           bool rebaseToRoot = false);
    Submission replaceRecoveryBody(const ConversationRecoveryItem &item,
                                   Revision currentRevision,
                                   const QString &body);
    std::optional<Failed> discardRecoveryItem(const QString &sourceBatchId);

    /// Whether a submission is in flight. False at stage 1, whose transport answers
    /// before `submit` returns; true as soon as the transport does not. The GUI uses it
    /// to disable its input rather than queueing a second batch behind one it knows
    /// nothing about.
    bool isBusy() const { return m_inFlight > 0; }

    /// Why the last submission failed, or empty. Empty is not a diagnosis, so this is
    /// only ever set with text.
    QString lastError() const { return m_error; }

Q_SIGNALS:
    /// An operation committed and the caller may refresh. Carries the conversation so
    /// a listener can ignore changes to a wave it is not showing.
    ///
    /// Stage 1's transport is synchronous, so this fires before the call returns. It
    /// is a signal rather than a return value because stage 2's is not, and a caller
    /// written against the return value alone would have to be rewritten.
    void submitted(const Wave::ConversationId &conversation);

    /// A submission was rejected or refused — immediately, or later for one that was
    /// `InFlight`. `reason` is for logs and a status line; §7.3's refusal carries no
    /// detail and this does not invent any.
    ///
    /// Emitted exactly once per submission, whether the answer was immediate or late.
    /// A caller that already withdrew on an immediate `Refused` will not see this for
    /// that submission, because the immediate path reports through `submission()`.
    void submissionFailed(const Wave::ConversationId &conversation, const QString &reason);

    /// Settlement correlated to the immutable batch id. Shell overlays use this to
    /// withdraw exactly the optimistic contribution that received this answer.
    void batchSettled(const Wave::ConversationId &conversation, const QString &batchId,
                      Submission verdict, const QString &reason);
    /// A body-edit batch is about to enter the transport. The block identity
    /// lets its editor correlate local progress without exposing operation
    /// contents or queue records.
    void bodyEditBatchSubmitted(const Wave::ConversationId &conversation,
                                const Wave::BlockId &block, const QString &batchId);
    /// A batch owned by this writer has been durably committed to a local queue.
    /// No payload is exposed, and this is not a host settlement.
    void batchDurablyQueued(const Wave::ConversationId &conversation, const QString &batchId);
    void optimisticBatchStarted(const Wave::ConversationId &conversation, const QString &batchId, bool isReply);
    void recoveryBatchStored(const Wave::OperationBatch &replacement);

    /// A text-edit answer (ReplaceBody or ApplyDelta), including synchronous
    /// LocalTransport answers.
    /// Separate from the generic signal so an editor keeping text open during
    /// autosave can match its own block instead of consuming another operation's
    /// answer in the same conversation.
    void bodyEditResolved(const Wave::ConversationId &conversation, const Wave::BlockId &block,
                          Submission verdict, bool staleRevision);
    void subConversationSettled(const Wave::ConversationId &parent,
                               const Wave::ConversationId &child,
                               const Wave::BlockId &anchor,
                               Submission verdict, const QString &reason);

    void draftPreviewed(const Wave::Actor &author, const Wave::DraftPreview &draft);
    void draftWithdrawn(const Wave::Actor &author, const Wave::ConversationId &conversation,
                        const Wave::BlockId &block);
    void draftConnectionLost();

private:
    /// Submits operations and reports what the host said, or that it has not said.
    ///
    /// The single path every write goes through, because §7.2's outcome handling — one
    /// outcome per submitted operation, in submission order — must not be reimplemented
    /// per call site.
    ///
    /// The answer is matched to the submission by `batch_id`, held in `m_pending`.
    /// Matching rather than a per-call lambda is what makes an answer arriving after
    /// the call returned belong to the right operation: at stage 1 every answer is
    /// synchronous and this is invisible, and at stage 2 a lambda that died with its
    /// stack frame would silently drop every outcome.
    Submission submitOne(const ConversationId &conversation, const Operation &operation,
                         const QString &recoverySourceBatchId = {}, bool optimisticContribution = false,
                         bool optimisticReply = false);
    Submission submitOperations(const ConversationId &conversation,
                                const QList<Operation> &operations,
                                const QString &recoverySourceBatchId,
                                std::optional<BlockId> bodyEditBlock,
                                bool optimisticContribution,
                                bool optimisticReply);

    /// One submission whose answer has not arrived.
    ///
    /// Only submission identity and an optional edited block id are kept. The
    /// operation body is deliberately *not*: the caller holds its optimistic
    /// copy. The block id routes a pause answer to the editor that owns it;
    /// storing a second body here would create competing accounts of the edit.
    struct Awaiting
    {
        ConversationId conversation;
        QString batchId;
        std::optional<BlockId> bodyEditBlock;
    };

    /// Dispatches `batchResolved` for a submission this writer made.
    void onBatchResolved(const ConversationId &conversation,
                         const QString &batchId,
                         const QList<OperationOutcome> &outcomes);

    /// A fresh block id.
    ///
    /// §1.1: UUIDv4, canonical hyphenated form, and it MUST NOT encode creation time,
    /// position or authorship — it is public and must leak nothing. `QUuid` gives
    /// exactly that, and `HostValidator` enforces the whole shape rather than
    /// normalising, so a readable `block-0001` would be rejected. That is correct: a
    /// counter leaks creation order.
    static BlockId newBlockId();

    WaveTransport *m_transport = nullptr;
    TextUpdateFactory m_textUpdateFactory;
    Actor m_actor;
    int m_inFlight = 0;
    QString m_error;
    QString m_lastSubmittedBatchId;
    /// Submissions whose answer has not arrived, keyed by `batch_id`. A `QHash`, not a
    /// list: lookup is by id and a scan would be O(n) per answer for no benefit.
    QHash<QString, Awaiting> m_pending;
    struct PendingSubConversation
    {
        ConversationId parent;
        BlockId anchor;
    };
    QHash<QString, PendingSubConversation> m_pendingSubConversations;
    /// The outcome of the most recent `submitOne` call, for the caller that made it.
    Submission m_lastSubmission = Submission::Refused;
    /// What the dispatcher decided about the answer it just handled. Set so an immediate
    /// answer can be reported to the caller that is still on the stack; not a general
    /// record, and `submission()` is what callers read.
    Submission m_lastAnswer = Submission::Refused;
    bool m_lastWasStaleRevision = false;
};

} // namespace Wave
