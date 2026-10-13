// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Canonical.h"
#include "wave/Document.h"
#include "wave/Event.h"
#include "wave/Operation.h"
#include "wave/Refusal.h"
#include "wave/Types.h"

#include <QList>
#include <QSqlDatabase>
#include <QSet>
#include <QString>

#include <functional>
#include <memory>
#include <optional>

namespace Wave
{

/// Storage failures and assignment results. Admission/authorization belongs to
/// HostValidator/LocalTransport; direct append callers must supply valid events.
using StoreResult = std::variant<Applied, Rejected, Refusal, Failed>;

/// What a batch actually did, as §7.1 requires it to be recorded.
///
/// `wasRepeat` is the load-bearing field. A repeated `batch_id` MUST be treated
/// as success and return the original result, and MUST NOT apply the operations
/// twice. A batch that is rejected as a whole still gets a row, because §7.1
/// says the retry has to get the *original* answer — and a fresh evaluation
/// could legitimately differ now that `expected_revision` has moved on.
struct BatchRecord
{
    QString batchId;
    QString outcome; ///< `applied`, `rejected` or `refused`: the schema's closed three.
    Seq firstSeq;    ///< `NoSeq` for a batch that committed nothing.
    Seq lastSeq;
    qint64 receivedAt = 0;
    Actor actor;
    ConversationId conversation;
    QList<OperationOutcome> outcomes;
    QString contentHash;

    bool committed() const { return outcome == QLatin1String("applied"); }
};

/// The result of appending a batch that passed validation.
/// Why a batch wrote nothing, when it wrote nothing.
///
/// This distinction is load-bearing and was originally missing. §7.1 says a
/// repeated `batch_id` is **success** — the host returns the original result and
/// applies nothing. Collapsing that with "failed" made a correct retry look like
/// an error to the transport, which is how §7.1's idempotency requirement turned
/// out to be broken.
enum class BatchOutcome : std::uint8_t {
    Appended, ///< Written. `firstSeq`..`lastSeq` are new.
    Repeated, ///< §7.1 retry of a batch already applied. Success; nothing written.
    Failed,   ///< Nothing written because something went wrong. See `BatchAppend::failure`.
};

struct BatchAppend
{
    BatchOutcome outcome = BatchOutcome::Failed;

    /// True only for a fresh append. A repeat is a success but not an append, so
    /// this is not "did anything get written".
    bool appended() const { return outcome == BatchOutcome::Appended; }
    bool repeated() const { return outcome == BatchOutcome::Repeated; }

    Seq firstSeq;
    Seq lastSeq;
    QList<Applied> assignments; ///< Per operation, in submission order.

    /// The events as actually committed, with `seq`, `recorded_at`, `event_id` and
    /// the history chain filled in.
    ///
    /// A caller must fold *these*, not the ones it submitted. `appendBatch` assigns
    /// `seq` and `recorded_at` internally, so a caller folding its own copies is
    /// folding events with `seq == 0` — which silently poisons `seq_high_water`
    /// and every `created_seq`, `last_changed_seq` and `joined_seq` derived from it.
    /// That is precisely the defect that made a rebuild differ from a live
    /// projection, and it was invisible because both paths agreed on everything
    /// except the numbers.
    QList<Event> committed;

    /// Why nothing was written, when `appended` is false.
    ///
    /// Added because "appendBatch did not commit" is not a diagnosis. Every failure
    /// path in `appendBatch` used to return the same empty struct, so a UNIQUE
    /// violation on `event_by_id` and a failed transaction were indistinguishable
    /// from outside — and the test suite wasted a cycle guessing which it was.
    /// Empty when `appended` is true.
    QString failure;
};

/// The canonical event log.
///
/// ## Why this class is the only writer
///
/// AGENTS.md and protocol §0 rule 1: every other table in the system is a cache
/// over replay, and any code path that writes conversation state without
/// appending an event is a bug however plausible the optimisation looks. So
/// there is exactly one place a `QSqlDatabase` exists, and the only two ways to
/// add a row to `event` are `append` and `appendBatch`.
///
/// `conversation` is the one non-event table this class writes, and it writes it
/// for a reason that is not tidiness: `event` has a foreign key onto it, so the
/// identity of a conversation has to exist before its own first event can be
/// inserted. It is materialised from the `conversation.create` event in the same
/// transaction and never updated again — schema §0 rule 2 and §6's "conversation
/// is provably immutable after insert".
class EventStore
{
public:
    using DocumentFactory = std::function<std::unique_ptr<Document>(const ConversationId &)>;

    explicit EventStore(QString databasePath);
    ~EventStore();

    EventStore(const EventStore &) = delete;
    EventStore &operator=(const EventStore &) = delete;

    /// Opens/upgrades wave.db and recovers all disposable projections from verified
    /// history. Existing canonical bytes are preserved. Empty on success.
    std::optional<Failed> open();

    /// Construction policy for body projections. Set before `open`; the store
    /// owns only the factory, while every projection owns its fresh Document.
    void setDocumentFactory(DocumentFactory factory);
    /// Writer-backed document factory reserved for host-generated replacement
    /// conversions. It must use a durable server producer allocator. Normal
    /// projections never call local edit methods on this instance.
    void setHostDocumentFactory(DocumentFactory factory);
    std::unique_ptr<Document> createDocument(const ConversationId &conversation) const;
    std::unique_ptr<Document> createHostDocument(const ConversationId &conversation) const;
    bool hasHostDocumentFactory() const { return bool(m_hostDocumentFactory); }

    /// Checks whether an accepted producer identity is unclaimed or already
    /// bound to this authenticated principal and document stream. Call only
    /// after block-write authorization; appendBatch repeats and commits the
    /// claim atomically with the event.
    bool documentProducerClaimAllowed(const ConversationId &conversation,
                                      const BlockId &block,
                                      std::uint64_t epoch,
                                      const Actor &principal,
                                      const QByteArray &update) const;

    /// Whether canonical history has established the retained inline-reply pin.
    /// Pins are derived and rebuilt from accepted reply events; no release path
    /// is enabled during initial adoption.
    bool hasRetainedAnchorPin(const ConversationId &conversation, const ThreadId &thread) const;

    bool isOpen() const;
    QString path() const { return m_path; }

    // -----------------------------------------------------------------------
    // Writes
    // -----------------------------------------------------------------------

    /// Appends one event, assigning it the next `seq` and deriving `event_id`,
    /// `prev_hash` and `history_hash` from the canonical encoding (CE-1).
    ///
    /// `event.seq` is ignored: `seq` is the host's to assign (§2) and there is no
    /// sequence table to ask, because `(conversation_id, seq)` being the primary
    /// key *is* the constraint (schema §1.2). `recorded_at` is the host clock, so
    /// a zero is stamped with the current time and a non-zero is honoured — which
    /// is what lets a test, or a restore from a backup, be deterministic.
    StoreResult append(Event event);

    /// Appends every event in one transaction: all of them, or none of them
    /// (§7.1's commit rule). The caller has already validated, which is why
    /// validation being per-operation and commit being all-or-nothing are both
    /// satisfiable.
    ///
    /// A `batchId` already in `applied_batch` appends nothing and returns the
    /// recorded answer — the same `Applied` sequence numbers, not a fresh
    /// evaluation.
    BatchAppend appendBatch(const QString &batchId,
                            const Actor &actor,
                            const QList<Event> &events,
                            qint64 receivedAt);

    /// Records a batch that committed nothing. Needed because §7.1 requires a
    /// retry of a *rejected* batch to get the original rejection rather than a
    /// fresh evaluation, and the batch's `event_id`s never existed to be found
    /// again.
    std::optional<Failed> recordBatchOutcome(const OperationBatch &batch,
                                            const Actor &actor,
                                            qint64 receivedAt,
                                            const QList<OperationOutcome> &outcomes);

    /// The recorded answer for `batchId` **submitted by `actor`**, if this store has one.
    ///
    /// Scoped by actor, with immutable ordered-content fingerprint and retained
    /// per-operation results. New actions use new UUIDs; retries reuse their id.
    std::optional<BatchRecord> batchRecord(const QString &batchId, const Actor &actor) const;

    // -----------------------------------------------------------------------
    // Reads
    // -----------------------------------------------------------------------

    /// Events with `seq` strictly greater than `afterSeq`, in `seq` order.
    ///
    /// This read is not an authorisation check. A current member is sent the whole
    /// contiguous log; someone who is not is refused before this is called (T-206).
    /// The table itself has no holes. §2 allows a gap for an ACL-filtered event, and
    /// `ingestDelivered` still refuses one, because this host does not emit one.
    QList<Event> eventsAfter(const ConversationId &conversation, Seq afterSeq) const;

    /// A bounded contiguous prefix for provider replication. Authorization is
    /// still checked separately before this query; the database never skips
    /// rows to hide gaps.
    QList<Event> eventsAfterPage(const ConversationId &conversation, Seq afterSeq,
                                 int limit) const;

    /// §3.1: `actor` is a current member of `conversation` and may therefore read it.
    ///
    /// `owner`, `participant` and `reader` all may. A missing conversation, a member
    /// who has left (`left_seq` set), and a query that failed all answer false — the
    /// same answer, so a caller cannot tell those cases apart. That is what the
    /// socket needs: the refusal for "not yours" and the refusal for "not held" are
    /// one refusal.
    bool actorMayRead(const ConversationId &conversation, const Actor &actor) const;
    bool actorMayWrite(const ConversationId &conversation, const Actor &actor) const;

    /// True only when accepted history for this conversation contains the exact
    /// typed attachment reference. A historical reference remains valid after
    /// soft deletion or replacement so playback can still resolve its bytes.
    bool conversationReferencesAttachment(const ConversationId &conversation,
                                         const QString &digest) const;
    std::optional<AttachmentReference> conversationAttachmentReference(
        const ConversationId &conversation, const QString &digest) const;
    /// All digests reachable from accepted operation history, for fail-closed
    /// orphan collection. Soft-deleted and replaced bodies still count.
    std::optional<QSet<QString>> referencedAttachmentDigests() const;

    /// Whether the canonical identity table contains `conversation`.
    /// `nullopt` means the lookup could not be answered; callers handling a
    /// potentially private id must fail closed on that case.
    std::optional<bool> conversationExists(const ConversationId &conversation) const;

    /// The conversations `actor` may currently read, in join order.
    ///
    /// The same predicate as `actorMayRead`: `left_seq` unset, any role. Nothing
    /// when the store is closed, the actor is null, or the query failed — not an
    /// empty list, which would be the host claiming the actor is in nothing.
    /// Empty is a real answer and means exactly that.
    std::optional<QList<ConversationId>> conversationsFor(const Actor &actor) const;

    /// Conversations with at least one current member at `provider`. These
    /// provider-level queries fail closed and never expose object metadata.
    std::optional<QList<ConversationId>> conversationsForProvider(const Host &provider) const;
    bool providerMayRead(const ConversationId &conversation, const Host &provider) const;
    bool providerMayWrite(const ConversationId &conversation, const Host &provider) const;
    /// Distinct provider domains with at least one current member in this
    /// conversation. A missing result means the entitlement query failed.
    std::optional<QStringList> currentProviderDomains(const ConversationId &conversation) const;

    /// §6 and T-204: stores events the **host** assigned, without assigning anything.
    ///
    /// From stage 2 the client is not the writer. `append` computes `seq`, `recorded_at`,
    /// `event_id` and both chain hashes — it is a *host* operation wearing a client's interface —
    /// so a client that kept calling it would be authoring a second history alongside the one
    /// the server owns. This is the other door, and it is a door that **verifies**:
    ///
    ///   * `event_id` must equal `Canonical::eventId` of these bytes, so a tampered event is
    ///     caught at the point it would otherwise become permanent local history;
    ///   * `seq` must be the immediate successor of what is already held, or the event is
    ///     already present — which is §7.1's idempotent retry, not an error;
    ///
    /// **A gap is refused.** §2 says a gap is what an ACL-filtered event looks like, and
    /// a reader must tolerate one. T-206 settled which filter this host applies: membership
    /// is the whole conversation or nothing. A current member is sent every event, in order,
    /// with no holes. Someone who is not a member is refused and sent none. So this cache is
    /// not handed a range it cannot chain, and an event whose `prev_hash` does not meet the
    /// one it already holds is still a host to stop talking to. Recording an unverifiable
    /// link would be the other settlement, and it is not this one.
    ///   * `prev_hash` must be the chain hash this store already holds at `seq - 1` (genesis
    ///     for the first), and `history_hash` must be `chainHash` of that and these bytes.
    ///
    /// All of it in one transaction, and nothing is written unless all of it holds: a partially
    /// ingested prefix is a cache that will never converge.
    ///
    /// Returns `Applied{seq of the last event}` on success. Anything inconsistent is a `Failed`
    /// with `retryMeaningful = false` — not a `Rejected`, because a rejection is about *this*
    /// actor's request and there is no request here, and not a `Refusal`, because §3.1 is not
    /// what failed. A host that has sent an inconsistent log is a host to stop talking to.
    StoreResult ingestDelivered(const QList<Event> &events);

    /// Events in `[1, throughSeq]`, in `seq` order.
    ///
    /// The other half of `eventsAfter`, and the primitive T-117's playback needs: a read bounded
    /// at both ends, so "the conversation as it was at seq N" is one query rather than a full
    /// scan plus a filter. `NoSeq` and `seq 0` both mean "nothing", because seq numbers start at
    /// one (§1.2) and a zero cut is a conversation before it existed.
    ///
    /// A `throughSeq` beyond the log's head yields the whole log rather than an error, so a caller
    /// asking for "now" cannot be told no.
    QList<Event> eventsUpTo(const ConversationId &conversation, Seq throughSeq) const;

    /// Events in the closed sequence interval `[fromSeq, throughSeq]`.
    /// Returns empty for an inverted or non-positive range.
    QList<Event> eventsBetween(const ConversationId &conversation, Seq fromSeq,
                               Seq throughSeq) const;

    std::optional<Event> eventAt(const ConversationId &conversation, Seq seq) const;

    /// `H(seq)`, or `H(0)` — 21 zero bytes — for `NoSeq`.
    std::optional<HistoryHash> historyHashAt(const ConversationId &conversation, Seq seq) const;

    /// Highest durably committed event sequence. Derived from the canonical
    /// event table, so dropping a projection cannot hide durable history.
    Seq committedSeq(const ConversationId &conversation) const;

    /// Highest persisted event sequence; SQLite transactions publish only on commit.
    Seq lastSeq(const ConversationId &conversation) const;

    QList<ConversationId> conversations() const;

    /// §9.1 verification: walks the chain and returns the first `seq` whose
    /// `prev_hash` or `history_hash` does not match what the canonical bytes
    /// imply. Empty means the log verifies.
    std::optional<Seq> historyBreakpoint(const ConversationId &conversation) const;

    // -----------------------------------------------------------------------
    // Identity
    // -----------------------------------------------------------------------

    /// Materialises the `conversation` row a `conversation.create` event implies.
    ///
    /// Shared with the reducer rather than duplicated, because two writers
    /// computing an immutable row independently is a future divergence: both
    /// call this. It never updates an existing row, only inserts a missing one,
    /// which is how §6's "provably immutable after insert" is enforced rather
    /// than asserted.
    static bool ensureIdentity(QSqlQuery &query, const Event &createEvent);

private:
    bool recordDocumentProducerClaim(QSqlDatabase &db, const Event &event, QString *failure) const;
    bool rebuildDocumentProducerClaims();
    bool recordAnchorPin(QSqlDatabase &db, const Event &event, QString *failure) const;
    bool rebuildAnchorPins();
    bool exec(QSqlQuery &query, const QByteArray &sql);
    bool applySchema();
    /// Events in `(afterSeq, conversation]` or `[afterSeq, conversation]`, following `inclusive`
    /// at the low end and stopping at `throughSeq` when it is given.
    ///
    /// Both bounds are in the SQL rather than filtered in C++. The upper bound exists for T-117's
    /// scrub: the play timer asks for a prefix on every tick, and a full scan that throws most of
    /// it away makes the per-tick cost grow with the whole log instead of with the position.
    QList<Event> readRange(const ConversationId &conversation, Seq afterSeq, bool inclusive,
                           std::optional<Seq> throughSeq = std::nullopt,
                           std::optional<int> limit = std::nullopt) const;

    QString m_path;
    QString m_connectionName;
    DocumentFactory m_documentFactory;
    DocumentFactory m_hostDocumentFactory;
    bool m_open = false;
};

} // namespace Wave
