// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Refusal.h"
#include "wave/Operation.h"
#include "wave/ConversationRecovery.h"
#include "wave/Types.h"

#include <QByteArray>
#include <QSqlDatabase>
#include <QString>

#include <cstdint>
#include <optional>
#include <variant>

namespace Wave
{

enum class DocumentPrimitive : std::uint8_t { Text, Format };

/// One independently allocated writer stream. The epoch is positive and is
/// included even while Stage 4 uses only epoch 1, so future retirement cannot
/// accidentally inherit an old actor or counter.
struct DocumentStream
{
    ConversationId conversation;
    BlockId block;
    DocumentPrimitive primitive;
    qint64 epoch;
};

struct ProducerReservation
{
    QByteArray actorId; // exactly 16 random bytes
    std::uint64_t firstCounter;
    std::uint64_t count;
};

struct DocumentProducerIdentity
{
    QByteArray actorId;
    std::uint64_t nextCounter;
};

using ProducerReservationResult = std::variant<ProducerReservation, Failed>;
using DocumentProducerIdentityResult = std::variant<DocumentProducerIdentity, Failed>;
using DocumentLocalHistoryResult = std::variant<QByteArray, Failed>;
using ConversationSnapshotRead = std::variant<std::optional<QByteArray>, Failed>;

enum class OutgoingBatchState : std::uint8_t { Pending, InFlight, Applied, Rejected, Refused };
enum class OutgoingRecoveryDisposition : std::uint8_t { Replaced, Discarded };

struct StoredOutgoingBatch
{
    Actor actor;
    OperationBatch batch;
    OutgoingBatchState state;
    QList<OperationOutcome> outcomes;
    std::optional<OutgoingRecoveryDisposition> recoveryDisposition;
    QString replacementBatchId;
};

using OutgoingBatchList = std::variant<QList<StoredOutgoingBatch>, Failed>;
using PendingOutgoingCount = std::variant<int, Failed>;

/// `local.db`: per-device read state and recovery metadata, never canonical history.
///
/// The read cursor and accepted-view snapshots are disposable local conveniences.
/// Producer identities/counters and committed outgoing batches are recovery
/// authority: losing or recreating them can reuse identities or lose user work.
///
/// ## Why this is a separate file and a separate class
///
/// Protocol §6 and schema §2. `read_state` is **strictly local, per-device, never
/// federated, and never in the log**. Two reasons, both load-bearing:
///
///   * §3.1's authorisation is enforced by the host, so "what you have seen" is a
///     statement about the viewer's device, not about the shared object. Wave put
///     this in a per-user wavelet that was never federated at all, and paid for a
///     second object with its own host and provider to avoid federating one
///     integer. We get the same property by not putting it in the log.
///   * It is the only part of the read model that is *deliberately disposable*.
///     A conversation you have not opened is unread again after a reinstall, and
///     that is correct: the log remembers what happened, not what you saw.
///
/// ## Why `open()` takes a directory
///
/// `wave.db` and `local.db` sit in the same place, and schema §3.1's attach
/// convention depends on both being derivable from one root. Taking a directory
/// rather than two paths makes it impossible to construct a `local.db` that
/// belongs to a different installation than the `wave.db` beside it — which is
/// the shape of a bug where read state is written into one install and read from
/// another.
class LocalStore
{
public:
    /// `directory` must already exist; this class does not create it, because
    /// "where does this installation live" is `main.cpp`'s decision and
    /// `QStandardPaths` is not this layer's business.
    explicit LocalStore(QString directory);
    ~LocalStore();

    LocalStore(const LocalStore &) = delete;
    LocalStore &operator=(const LocalStore &) = delete;

    /// Opens/creates `local.db` and applies its versioned schema changes.
    ///
    /// Empty on success, and the reason is a diagnosis rather than "failed".
    ///
    /// ## The version gate, which used to be a stamp
    ///
    /// This stamped `PRAGMA user_version = 1` on every open and said read state was disposable.
    /// That stopped being true when `archived` was added: the cursor inside the table is the only
    /// record of what an actor has read, so recreating the table would silently mark every
    /// conversation unread. Version 3 adds producer authority and version 4 adds actor-local
    /// document undo metadata, each in a separate table without touching that cursor.
    ///
    /// The stamp is now a gate. An older file is migrated transactionally while preserving
    /// cursors; a **newer** one is refused rather than downgraded. See schema §2's migration note
    /// and §7's refusal rule.
    std::optional<Failed> open();

    /// Returns or creates the stable per-stream actor and committed next counter.
    DocumentProducerIdentityResult documentProducerIdentity(const DocumentStream &stream);

    /// Commits a fresh counter range before returning it. A failed later edit
    /// or submission consumes the range permanently. `count` must be positive.
    ProducerReservationResult reserveDocumentProducer(const DocumentStream &stream,
                                                       std::uint64_t count);

    /// Advances a matching local producer after replay observes its accepted
    /// operation counter. A different actor or an absent local row is ignored.
    std::optional<Failed> observeDocumentProducerCounter(const DocumentStream &stream,
                                                        const QByteArray &actorId,
                                                        std::uint64_t observedCounter);

    /// Actor-local CollabText undo metadata, stored beside producer authority
    /// and restored only after the shared document prefix has been replayed.
    DocumentLocalHistoryResult documentLocalHistory(const DocumentStream &stream);
    std::optional<Failed> saveDocumentLocalHistory(const DocumentStream &stream,
                                                   const QByteArray &snapshot);

    /// Reads an actor-scoped accepted conversation-view snapshot. The caller
    /// validates its codec envelope and frontier against EventStore before use.
    ConversationSnapshotRead conversationSnapshot(const Actor &actor,
                                                   const ConversationId &conversation,
                                                   Seq &seq,
                                                   QByteArray &historyHash) const;

    /// Atomically replaces the disposable view snapshot for this actor and
    /// conversation. Hashes are the exact 21-byte accepted event frontier.
    std::optional<Failed> saveConversationSnapshot(const Actor &actor,
                                                    const ConversationId &conversation,
                                                    Seq seq,
                                                    const QByteArray &historyHash,
                                                    const QByteArray &snapshot);

    /// Atomically stores one immutable batch before network submission.
    std::optional<Failed> enqueueOutgoingBatch(const Actor &actor, const OperationBatch &batch);
    /// Returns pending/in-flight batches in local creation order for retry.
    OutgoingBatchList retryableOutgoingBatches(const Actor &actor) const;
    /// Returns all batch states in creation order so the sender can enforce
    /// that terminal work blocks later dependent batches after a restart.
    OutgoingBatchList outgoingBatches(const Actor &actor) const;

    /// Typed actor-local projection for the shell-safe recovery capability.
    ConversationRecoveryItems conversationRecoveryItems(const Actor &actor) const;

    /// Atomically persist a fresh immutable replacement and resolve its source barrier.
    std::optional<Failed> replaceOutgoingRecovery(const Actor &actor,
                                                  const QString &sourceBatchId,
                                                  const OperationBatch &replacement);
    std::optional<Failed> discardOutgoingRecovery(const Actor &actor,
                                                  const QString &sourceBatchId);
    /// Counts queued operations without exposing their contents to the shell.
    PendingOutgoingCount pendingOutgoingOperationCount(const Actor &actor) const;
    /// Marks a batch in flight, or records its final receipt idempotently.
    std::optional<Failed> markOutgoingInFlight(const Actor &actor, const QString &batchId);
    std::optional<Failed> resolveOutgoingBatch(const Actor &actor,
                                               const QString &batchId,
                                               const QList<OperationOutcome> &outcomes);

    bool isOpen() const;
    QString path() const { return m_path; }

    /// §6: `last_seen_event_seq` for `(actor, conversation)`, or nothing when this
    /// device has never recorded one. Nothing and zero mean the same thing to the
    /// unread comparison, but they are different facts and this reports the
    /// difference: "never seen" is worth telling apart from "seen nothing", because
    /// only one of them is a row that exists.
    std::optional<Seq> lastSeen(const Actor &actor, const ConversationId &conversation) const;

    /// §6: advances `last_seen_event_seq` to `seq`.
    ///
    /// **Monotonic, and never decreases.** §6 is explicit that re-reading an old
    /// conversation MUST NOT un-advance it, and the reason is worth restating
    /// because it looks like a missing feature: `last_seen_seq` is a *cursor*, not
    /// a receipt. Walking back through a conversation is normal reading, and if it
    /// moved the cursor then walking backwards would mark everything you read as
    /// unread again.
    ///
    /// A `seq` below the current value is therefore accepted and ignored, not
    /// rejected — re-reading is legal, not an error. `Seq` above the conversation's
    /// high-water mark is also accepted, because §6 says so explicitly: it means
    /// the actor saw events a later ACL change removed from their view.
    ///
    /// Returns false and leaves the stored value untouched on a SQL failure.
    bool markSeen(const Actor &actor, const ConversationId &conversation, Seq seq);

    /// §6: `visible_seq > last_seen_event_seq`, where `visible` is the highest
    /// sequence this actor may see.
    ///
    /// The caller supplies `visible` rather than this class looking it up, and that
    /// is not an inconvenience to be tidied later. **What the actor may see is not
    /// a fact `local.db` holds** — it is a fact about the host's ACL, and at stage
    /// 2 it is *less* than a conversation's high-water mark for an actor who does
    /// not participate. Putting the lookup here would need a wave.db connection this
    /// class deliberately does not have, and would have produced a method that
    /// returned the wrong answer the moment ACL filtering exists.
    ///
    /// A missing `last_seen_seq` counts as seen nothing, so an actor who has never
    /// opened a conversation with a non-zero `visible` finds it unread — which is
    /// the definition, not a default.
    bool isUnreadIn(const Actor &actor, const ConversationId &conversation, Seq visible) const;

    /// Whether `(actor, conversation)` has been filed away with Done.
    ///
    /// **Independent of `isUnreadIn`, and the two are not the same question.** Inbox membership
    /// is this; unread is the comparison above. A wave can be archived and still unread — an
    /// edit arrives after you filed it — and a wave can be unarchived and read. Conflating them
    /// is what ADR 0008 replaced: it is why looking at a wave used to take it out of the Inbox,
    /// which is a filter answering a question nobody asked.
    ///
    /// No row means not archived, which is the definition rather than a default: an actor who
    /// has never pressed Done has not filed anything away.
    bool isArchivedIn(const Actor &actor, const ConversationId &conversation) const;

    /// Files `conversation` away for `actor`: sets `archived` **and** advances the cursor to
    /// `visible`, in one statement and one transaction.
    ///
    /// Both facts together, and the reason is a pair of unusable states. "Filed away but still
    /// unread" hides a wave the user wants; "caught up but still in the Inbox" nags them about a
    /// wave they filed. Either alone is a bug a user cannot act on.
    ///
    /// The cursor part is monotonic, exactly as `markSeen`'s is: a Done against a stale view
    /// must not un-read what a later read already covered. `visible` is supplied by the caller
    /// for the same reason `isUnreadIn` takes it — what an actor may see is an ACL fact and not
    /// something `local.db` can look up.
    ///
    /// Returns false and leaves the stored values untouched on a SQL failure.
    bool markDone(const Actor &actor, const ConversationId &conversation, Seq visible);

    /// The empty statement of why the last operation failed, or empty if none has.
    /// An empty string is not a diagnosis, so this is only ever set with text.
    QString lastError() const { return m_error; }

private:
    QString m_directory;
    QString m_path;
    QString m_connectionName;
    bool m_open = false;
    /// Mutable because the read methods are `const` and a failed read is still a
    /// failure the caller has to be able to see. `std::nullopt` from `lastSeen`
    /// cannot distinguish "no row" from "could not ask", and collapsing those two
    /// is how a broken query reports a conversation as never-read.
    mutable QString m_error;
};

} // namespace Wave
