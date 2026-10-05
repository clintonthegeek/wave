// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Canonical.h"
#include "wave/Event.h"
#include "wave/Operation.h"
#include "wave/Refusal.h"
#include "wave/Types.h"

#include <QList>
#include <QSqlDatabase>
#include <QString>

#include <optional>

namespace Wave
{

/// The outcome of a store call. §7.3's four outcomes rather than a parallel
/// result type: an append that trips a precondition is a `Rejected` (the actor
/// was entitled, the event was wrong), an append against a conversation this
/// store does not hold is the one `Refusal` (which carries nothing, because it
/// must not disclose that the conversation exists), and a database error is a
/// `Failed` with retry meaning something.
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

    bool committed() const { return outcome == QLatin1String("applied"); }
};

/// The result of appending a batch that passed validation.
struct BatchAppend
{
    bool appended = false; ///< False for a repeat: §7.1, and nothing was written.
    Seq firstSeq;
    Seq lastSeq;
    QList<Applied> assignments; ///< Per operation, in submission order.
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
    explicit EventStore(QString databasePath);
    ~EventStore();

    EventStore(const EventStore &) = delete;
    EventStore &operator=(const EventStore &) = delete;

    /// Opens `wave.db`, creating it and applying the schema if it is not there.
    /// Idempotent: opening an existing store changes nothing. Empty on success.
    std::optional<Failed> open();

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
    void recordBatchOutcome(const QString &batchId,
                            const Actor &actor,
                            qint64 receivedAt,
                            const QString &outcome,
                            Seq firstSeq = NoSeq,
                            Seq lastSeq = NoSeq);

    /// The recorded answer for `batchId`, if this store has one.
    std::optional<BatchRecord> batchRecord(const QString &batchId) const;

    // -----------------------------------------------------------------------
    // Reads
    // -----------------------------------------------------------------------

    /// Events with `seq` strictly greater than `afterSeq`, in `seq` order.
    /// Gaps are normal and are not reported: a gap is what an ACL-filtered event
    /// looks like to an actor who cannot see it (§2).
    QList<Event> eventsAfter(const ConversationId &conversation, Seq afterSeq) const;

    std::optional<Event> eventAt(const ConversationId &conversation, Seq seq) const;

    /// `H(seq)`, or `H(0)` — 21 zero bytes — for `NoSeq`.
    std::optional<HistoryHash> historyHashAt(const ConversationId &conversation, Seq seq) const;

    /// §2.1's `committed_seq`: durably persisted, and the frontier reads are
    /// served from. Distinct from `lastSeq` only when a commit is in flight; the
    /// column it reads is `conversation_state.committed_seq`, so the answer comes
    /// from the same place the schema puts it.
    Seq committedSeq(const ConversationId &conversation) const;

    /// The highest `seq` in the log, whether or not it is marked committed.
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
    bool exec(QSqlQuery &query, const QByteArray &sql);
    bool applySchema();
    QList<Event> readRange(const ConversationId &conversation, Seq afterSeq, bool inclusive) const;

    QString m_path;
    QString m_connectionName;
    bool m_open = false;
};

} // namespace Wave