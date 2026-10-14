// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Event.h"
#include "wave/Operation.h"
#include "wave/Refusal.h"
#include "wave/Types.h"

#include <QList>
#include <QObject>
#include <QString>

namespace Wave
{

/// `isOffline()` is derived from this and nothing else, so the two can never
/// disagree. `Suspended` exists for XEP-0198-style resumption: the stream is
/// gone but the session may be resumable, which is neither "online" nor
/// "start again from nothing".
enum class ConnectionState : std::uint8_t {
    Offline,
    Connecting,
    Online,
    Suspended,
};

/// User-safe connection diagnostics. Implementations omit credentials and
/// server refusal detail; finer failures are mapped to these safe categories.
enum class ConnectionProblem : std::uint8_t {
    EndpointUnavailable,
    AuthenticationRejected,
    UnsupportedEndpoint,
    IncompatibleProtocol,
};

QString connectionStateId(ConnectionState state);

/// What the caller believes the history hash is at a given point. `verify` false
/// means "do not check"; the caller is asking for events and does not claim to
/// know what came before them.
struct HistoryExpectation
{
    bool verify = false;
    HistoryHash expected;

    static HistoryExpectation verifyAgainst(const HistoryHash &hash)
    {
        return HistoryExpectation{true, hash};
    }
};

/// How often a draft of one block may be sent. The stage-3 band is 50–150 ms.
/// One constant, at the middle, so the client and the server do not pick two
/// numbers and stack them. The first draft in a quiet window is not delayed.
inline constexpr int DraftPreviewIntervalMs = 100;

/// A preview is a paragraph someone is typing, not a document. Past this the
/// frame is not a draft and is not sent.
inline constexpr int DraftPreviewMaxChars = 64 * 1024;

/// One person's uncommitted text in one block (§9.4).
///
/// `cursor` is a Qt QString UTF-16 code-unit offset where to draw the caret.
/// It is a display offset, not a `Position`, and must not be stored as an
/// anchor (ADR 0009).
/// `baseRevision` is the block revision the text was typed against, so a
/// reader can drop a preview once that revision is no longer current. Neither
/// field is authoritative: the host relays them and does not check them.
struct DraftPreview
{
    ConversationId conversation;
    BlockId block;
    Revision baseRevision = NoRevision;
    QString text;
    int cursor = 0;
};

/// The seam between the conversation model and whatever carries operations to
/// the authoritative host.
///
/// Implementations: `LocalTransport` (stage 1, arrives with T-006 because a
/// local transport is defined by the store it commits to), `WebSocketTransport`
/// (stage 2, T-202), with durable queueing below the seam. ADR 0019 keeps
/// provider XMPP discovery/notices separate from client transport and from the
/// mutually authenticated HTTPS provider history/write service.
///
/// ## What may appear behind this interface
///
/// A socket, a database handle, a queue, a retry timer, a reconnect backoff, an
/// authorisation check, an idempotency table, an XMPP stream. All of it is the
/// transport's business and none of it may be named above this line.
///
/// ## What must not
///
///   * **Conversation-model code may not name a transport.** If a change
///     requires the model to ask "are we on a WebSocket?", the boundary is
///     wrong. Fix the boundary; do not work around it (AGENTS.md).
///   * **No branch on anything transport-shaped**, including `describe()`. That
///     method exists for logs and `--version` output, and using it in an `if` is
///     the exact leak this interface exists to prevent.
///   * **No refusal that varies.** See `Refusal`; §7.3 requires byte-identical
///     refusals and this header is where that is guaranteed.
///
/// ## What this interface deliberately does not expose
///
///   * Queue records, retry order, or persistence controls. Stage 5 places a
///     durable decorator below this seam, so the writer still submits immutable
///     batches without knowing how they survive a connection loss.
///
/// `publishDraft` is on this interface and is not a submission. A draft is a
/// rendering hint (§9.4). It has no outcome, no sequence number, and no path
/// into the event log. Calling `submit` to carry one would make a keystroke
/// durable, which is the mistake the method exists to keep separate.
///
/// Signalling is `QObject` signals because every operation here is asynchronous
/// and none of them may block the UI: optimistic UI is a property, not a
/// courtesy (§7.4).
class WaveTransport : public QObject
{
    Q_OBJECT

public:
    explicit WaveTransport(QObject *parent = nullptr);
    ~WaveTransport() override;

    WaveTransport(const WaveTransport &) = delete;
    WaveTransport &operator=(const WaveTransport &) = delete;

    /// Submits a batch for one conversation, and MUST NOT block: a caller renders
    /// from its own optimistic application and learns the outcome from
    /// `batchResolved`.
    ///
    /// Must not silently drop a batch it could not hand to the host. Either it
    /// retries internally or it emits an outcome of `Failed`; "queued nowhere,
    /// reported to no one" is the one behaviour this interface forbids.
    ///
    /// One final outcome per operation. An aborted batch has no Applied outcomes:
    /// valid siblings report Rejected(BatchAborted). A refusal makes every
    /// outcome the constant refusal. Retries replay retained results (§7.1).
    virtual void submit(const OperationBatch &batch) = 0;

    /// Atomically links an explicit user-edited replacement to a terminal or
    /// dependency-blocked local recovery item. The durable queue stores the new
    /// immutable batch and its predecessor link together before it may pump.
    /// Transports without durable recovery support return a non-retryable failure.
    virtual std::optional<Failed> replaceRecovery(const QString &sourceBatchId,
                                                   const OperationBatch &replacement);

    /// Records explicit local discard. This does not mean accepted and does not
    /// release later dependent batches; they remain recoverable behind the barrier.
    virtual std::optional<Failed> discardRecovery(const QString &sourceBatchId);

    /// Asks for events after `afterSeq`, optionally quoting the history hash the
    /// caller believes holds at that point (§9.1).
    ///
    /// When `history.verify` is true the host MUST check its own hash at
    /// `afterSeq` against `history.expected`, answer with `historyMismatch` if
    /// they differ, and MUST NOT deliver events in that case. Quoting both
    /// endpoints is taken directly from Wave, which did this from its first
    /// release; a bare sequence cursor cannot detect that the two ends disagree
    /// about the past.
    ///
    /// Gaps in `seq` are legal in the result and must not be treated as
    /// corruption: a gap is what an ACL-filtered event looks like to an actor
    /// who cannot see it (§2).
    virtual void requestOperations(const ConversationId &conversation,
                                   Seq afterSeq,
                                   const HistoryExpectation &history = HistoryExpectation{}) = 0;

    /// Starts delivering this conversation's events as they are appended.
    /// Subscribing twice for one conversation MUST be idempotent.
    ///
    /// `afterSeq` and `history` are the same quote `requestOperations` sends (§9.1).
    /// When `history.verify` is true the host checks its hash at `afterSeq` before
    /// it delivers a backlog and before it records the subscription. A mismatch is
    /// `historyMismatch` and nothing else: no events, and no subscription. A quote
    /// that is not checked is how a forked cache re-downloads a log it will only
    /// discard.
    virtual void subscribe(const ConversationId &conversation,
                           Seq afterSeq = NoSeq,
                           const HistoryExpectation &history = HistoryExpectation{}) = 0;

    virtual void unsubscribe(const ConversationId &conversation) = 0;

    /// Sends one uncommitted preview (§9.4). Not a submission: no outcome, no
    /// sequence number, and nothing is written. An implementation coalesces to
    /// the latest text per block inside `DraftPreviewIntervalMs`. Offline, the
    /// preview is dropped. It is not queued — a queue of keystrokes is a log.
    virtual void publishDraft(const DraftPreview &draft) = 0;

    /// The preview is gone: the editor committed, cleared, or closed. Sent at
    /// once, and it cancels a preview the throttle has not sent yet.
    virtual void withdrawDraft(const ConversationId &conversation, const BlockId &block) = 0;

    /// Connection state, observable and pollable. Stage 5's whole gate is "kill
    /// the network, keep editing, reconnect", which cannot be built on top of a
    /// transport that will not say it is offline.
    virtual ConnectionState connectionState() const = 0;

    /// Convenience for "will anything I submit be answered soon?". Must agree
    /// with `connectionState()`: a transport reporting `Online` while refusing
    /// submissions is broken, not offline.
    virtual bool isOffline() const = 0;

    /// A human-readable name for logs and diagnostics. **Never branch on this.**
    /// Conversation-model code that compares it has hard-coded a transport.
    virtual QString describe() const = 0;

Q_SIGNALS:
    /// One outcome per submitted operation, in submission order (§7.2 step 4).
    /// A repeated `batchId` re-emits the original outcomes; it does not apply
    /// the operations twice (§7.1).
    void batchResolved(const ConversationId &conversation,
                       const QString &batchId,
                       const QList<OperationOutcome> &outcomes);

    /// A local durable transport queue changed state. This carries no operation
    /// content; readers use it to refresh pending-work status.
    void pendingWorkChanged();

    /// This exact batch crossed the local durable-queue commit boundary.
    /// Local-only progress; contains no operation payload and is never a host
    /// acceptance signal. Direct transports without a durable queue do not emit it.
    void batchDurablyQueued(const Wave::ConversationId &conversation,
                            const QString &batchId);

    /// The durable queue committed a user-edited recovery replacement and is
    /// about to send it. The shell may now render its optimistic contribution.
    void recoveryReplacementStored(const Wave::OperationBatch &replacement);

    /// Events after `fromSeq` through `toSeq`, plus the hash at `toSeq` so the
    /// caller can quote it on its next request (§9.1).
    void operationsDelivered(const ConversationId &conversation,
                             Seq fromSeq,
                             Seq toSeq,
                             const QList<Event> &events,
                             const HistoryHash &historyHashAtToSeq);

    /// The caller's belief about the past and the host's disagree. The client
    /// has lost its place and must resynchronise from a snapshot or from zero —
    /// never by patching over the divergence.
    void historyMismatch(const ConversationId &conversation,
                         Seq requestedAfter,
                         const HistoryHash &expected,
                         const HistoryHash &served);

    void connectionStateChanged(ConnectionState state);
    void connectionProblem(Wave::ConnectionProblem problem);

    /// The conversation ids this actor may currently read. The host sends this
    /// once a session exists, and again when the set changes. Ids only: no title,
    /// no count, no hash. Absence is the whole answer for a conversation this
    /// actor may not read.
    ///
    /// This is how a client with an empty cache learns an id. It is not a second
    /// membership record — the log is the record, and this is which logs to ask for.
    void membershipAnnounced(const QList<ConversationId> &conversations);

    /// Someone else's uncommitted text. The author is whoever the host
    /// authenticated, never a name the publisher wrote into the preview.
    /// The publisher is not handed their own preview back.
    void draftPreviewed(const Actor &author, const DraftPreview &draft);

    /// A preview this client was shown has been withdrawn, or the publisher's
    /// session ended. There is no backlog: a preview missed while unsubscribed
    /// is gone.
    void draftWithdrawn(const Actor &author, const ConversationId &conversation, const BlockId &block);
};

} // namespace Wave
