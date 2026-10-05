// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"
#include "wave/WaveTransport.h"

#include <QHash>
#include <QSqlDatabase>
#include <QList>
#include <QObject>
#include <map>

namespace Wave
{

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
/// gets optimistic behaviour for free, because `submit` returns immediately after
/// appending: at stage 1 the round trip is a database write, and §7.4's optimism is a
/// property of not blocking rather than of not being in-process.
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
    explicit LocalTransport(EventStore &store, QObject *parent = nullptr);
    ~LocalTransport() override;

    void submit(const OperationBatch &batch) override;
    void requestOperations(const ConversationId &conversation,
                           Seq afterSeq,
                           const HistoryExpectation &history) override;
    void subscribe(const ConversationId &conversation) override;
    void unsubscribe(const ConversationId &conversation) override;

    ConnectionState connectionState() const override { return ConnectionState::Online; }
    bool isOffline() const override { return false; }
    QString describe() const override;

    // -------------------------------------------------------------------------
    // The store side, which is not part of the seam
    // -------------------------------------------------------------------------

    EventStore &store() { return m_store; }

    /// The live projection for `conversation`, created on first use and owned here.
    ///
    /// Deliberately a plain `QSqlDatabase` connection of its own rather than the
    /// store's: the store is the log, and the projection is a cache over it. Sharing
    /// a connection would make "the projection does not write to the log" a matter of
    /// which statements somebody remembered.
    ConversationProjection &projectionFor(const ConversationId &conversation);

    /// This transport's own connection to the store's file, opened on demand.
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

    /// The projection as it stands, rebuilt from the log if this is the first time we
    /// have seen the conversation. Never a partially-applied one.
    ProjectionState stateFor(const ConversationId &conversation);

    EventStore &m_store;
    QString m_connectionName;
    /// `std::map` rather than `QHash`: a QHash of `unique_ptr` cannot be
    /// instantiated, because QHash requires its values to be copyable.
    std::map<QString, std::unique_ptr<ConversationProjection>> m_projections;
    QList<ConversationId> m_subscriptions;
    /// What each subscriber has already been told, so `operationsDelivered` never
    /// re-sends and never skips. §9.1's `from_seq` in other words.
    QHash<QString, Seq> m_delivered;
    Actor m_actor;
    qint64 m_hostClock = 0;
};

} // namespace Wave
