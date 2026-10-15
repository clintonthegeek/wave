// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"
#include "wave/LogCache.h"
#include "wave/WaveTransport.h"

#include <QCache>
#include <QHash>
#include <QSqlDatabase>
#include <QList>
#include <QObject>
#include <memory>

namespace Wave
{

class AttachmentBlobStore;

/// The stage-1 transport: the conversation model talks to itself, through the log.
///
/// T-003 left this out on purpose — "a local transport holding its own event buffer
/// would be a second event log". It arrives with T-006, and it arrives thin.
///
/// ## It owns no log
///
/// There is exactly one event log in a wave installation and it is the one
/// `EventStore` opens. This class keeps no queue of its own, no copy of an event and
/// no sequence counter: `submit` validates against the projection, hands the events
/// to the store, and applies whatever the store committed. Every durable write goes
/// through `event`, which is what makes "the log is canonical" (§0 rule 1) true of
/// the whole system rather than of the store alone. A transport with a buffer would
/// mean two answers to "what is in this conversation", and stage 5's reconnect
/// sweep would have to reconcile them.
///
/// ## It is the host, behind a client-shaped interface
///
/// `WaveTransport` is a *client* interface: the caller submits, and learns the
/// outcome from `batchResolved`. `LocalTransport` therefore plays the host's part
/// behind it — it assigns real sequence numbers, enforces §4's preconditions and
/// §7.3's refusals, and is the authority on `committed_seq` (§2.1). The caller still
/// uses a synchronous local path for stage 1. File I/O may block; stage 2 must
/// provide asynchronous submission and the UI must render its optimistic overlay
/// before sending. Synchronous completion is not a nonblocking guarantee.
///
/// ## The read model is not this class's, since T-204
///
/// It used to own the projections, and that was true while the client *was* the host: one
/// process committed and one object folded, so one object doing both was not two answers to
/// anything. From stage 2 they are different processes — `LocalTransport` is then on the
/// **server**, and the client's read model is a `LogCache` filled by what this host (or another)
/// delivered. A read model reachable only through `LocalTransport` is a read model no stage-2
/// client can have.
///
/// So `cache` is optional and defaults to a private one, which is what keeps every stage-1 caller
/// unchanged and honest: with no cache given, this transport is the whole of its own read model.
/// When one *is* given, this class folds through it and the projections are shared rather than
/// duplicated — two copies of a projection would be two answers to "what is in this conversation",
/// which is the thing §0 rule 1 exists to prevent.
///
/// ## What a caller must still do
///
/// Apply its own optimistic application before calling `submit`, and roll back or
/// discard on the outcome. That is T-204's job and deliberately not this class's: a
/// transport that also owned the caller's provisional state would be a second copy
/// of the conversation, in memory, un-replayable.
class LocalTransport : public WaveTransport
{
    Q_OBJECT

public:
    /// Takes a store it does not own. `store` must outlive this.
    ///
    /// `cache` is the read model to fold through; null means this transport owns a private
    /// `LogCache`. Either way the cache is owned here unless the caller kept it, so a stage-1
    /// caller has nothing to keep and a stage-2 caller has exactly one.
    explicit LocalTransport(EventStore &store, LogCache *cache = nullptr, QObject *parent = nullptr);
    ~LocalTransport() override;

    void submit(const OperationBatch &batch) override;
    void requestOperations(const ConversationId &conversation,
                           Seq afterSeq,
                           const HistoryExpectation &history) override;
    void subscribe(const ConversationId &conversation, Seq afterSeq = NoSeq,
                   const HistoryExpectation &history = HistoryExpectation{}) override;
    void unsubscribe(const ConversationId &conversation) override;
    void publishDraft(const DraftPreview &draft) override;
    void withdrawDraft(const ConversationId &conversation, const BlockId &block) override;

    ConnectionState connectionState() const override
    { return m_store.isOpen() ? ConnectionState::Online : ConnectionState::Offline; }
    bool isOffline() const override { return connectionState() != ConnectionState::Online; }
    QString describe() const override;

    // -------------------------------------------------------------------------
    // The store side, which is not part of the seam
    // -------------------------------------------------------------------------

    EventStore &store() { return m_store; }

    /// Enables the host's Stage-8 blob path. The store must outlive this transport.
    void setAttachmentBlobStore(AttachmentBlobStore *attachments)
    { m_attachments = attachments; }

    /// The read model this transport folds through. Never null: a private one is created when
    /// the caller supplies none.
    LogCache &cache() { return *m_cache; }

    /// The live projection for `conversation`, created on first use.
    ///
    /// A forward onto `LogCache`, kept because a caller that wants to *validate against* a
    /// conversation it holds should not have to know that the holder is a cache now.
    ConversationProjection &projectionFor(const ConversationId &conversation);

    /// This transport's cache's connection to the store's file, opened on demand.
    QSqlDatabase connection() const;

    /// The host's clock. Everything authoritative about time comes from here (§2), and
    /// a test sets it so that a log is reproducible byte-for-byte.
    void setHostClock(qint64 nowMsSinceEpoch) { m_hostClock = nowMsSinceEpoch; }
    qint64 hostClock() const { return m_hostClock; }

    /// Who this transport speaks as.
    ///
    /// `OperationBatch` deliberately carries no actor (§7.1 describes a batch as
    /// conversation, id and operations), because on a network the peer
    /// authenticates the envelope and the batch itself needs no name in it. A
    /// local transport has no envelope to authenticate against, so it is told
    /// once rather than per batch — there is exactly one local user, and a
    /// per-batch actor would be a field nothing could usefully disagree about.
    void setActor(const Actor &actor) { m_actor = actor; }
    const Actor &actor() const { return m_actor; }

private:
    /// §7.1's commit rule, applied. Writes nothing unless every operation validated.
    QList<OperationOutcome> admit(const OperationBatch &batch, const Actor &actor);

    /// Tells every subscriber about events this store just committed.
    void announceAppended(const ConversationId &conversation, Seq firstSeq, Seq lastSeq);

    EventStore &m_store;
    AttachmentBlobStore *m_attachments = nullptr;
    /// The read model. Never null; owned here only when the caller supplied none. A raw pointer
    /// rather than a `unique_ptr` alongside it because exactly one of the two owns it and a second
    /// owner would be a double free — the rule is written here so nobody has to infer it.
    LogCache *m_cache = nullptr;
    std::unique_ptr<LogCache> m_ownedCache;
    /// Bounded, disposable document projections used only to validate candidate
    /// operations. They are never a read source and are rebuilt from the canonical
    /// log if their frontier differs. Keep four recent conversations to avoid
    /// replaying an entire history for every operation without duplicating the
    /// unbounded read model.
    QCache<QString, ConversationProjection> m_validationProjections{4};
    QList<ConversationId> m_subscriptions;
    /// What each subscriber has already been told, so `operationsDelivered` never
    /// re-sends and never skips. §9.1's `from_seq` in other words.
    QHash<QString, Seq> m_delivered;
    Actor m_actor;
    qint64 m_hostClock = 0;
};

} // namespace Wave
