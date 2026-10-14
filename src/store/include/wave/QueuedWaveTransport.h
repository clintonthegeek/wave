// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/LocalStore.h"
#include "wave/WaveTransport.h"

#include <QHash>
#include <QSet>

namespace Wave
{

class LogCache;

/// Persists immutable outgoing batches in `local.db` before handing them to an
/// underlying transport. History and membership traffic still flow directly
/// through that transport; this decorator owns only the local retry queue.
class QueuedWaveTransport final : public WaveTransport
{
    Q_OBJECT

public:
    QueuedWaveTransport(WaveTransport &inner, LocalStore &local, Actor actor,
                        LogCache *cache = nullptr,
                        QObject *parent = nullptr);

    void submit(const OperationBatch &batch) override;
    std::optional<Failed> replaceRecovery(const QString &sourceBatchId,
                                          const OperationBatch &replacement) override;
    std::optional<Failed> discardRecovery(const QString &sourceBatchId) override;
    void requestOperations(const ConversationId &conversation, Seq afterSeq,
                           const HistoryExpectation &history = HistoryExpectation{}) override;
    void subscribe(const ConversationId &conversation, Seq afterSeq = NoSeq,
                   const HistoryExpectation &history = HistoryExpectation{}) override;
    void unsubscribe(const ConversationId &conversation) override;
    void publishDraft(const DraftPreview &draft) override;
    void withdrawDraft(const ConversationId &conversation, const BlockId &block) override;
    ConnectionState connectionState() const override;
    bool isOffline() const override;
    QString describe() const override;

private:
    void onBatchResolved(const ConversationId &conversation, const QString &batchId,
                         const QList<OperationOutcome> &outcomes);
    void onOperationsDelivered(const ConversationId &conversation, Seq fromSeq, Seq toSeq,
                               const QList<Event> &events, const HistoryHash &historyHashAtToSeq);
    void onMembershipAnnounced(const QList<ConversationId> &conversations);
    void pump(const ConversationId &conversation);
    void submitStored(const OperationBatch &batch);

    WaveTransport &m_inner;
    LocalStore &m_local;
    Actor m_actor;
    LogCache *m_cache = nullptr;
    QSet<QString> m_authorized;
    QSet<QString> m_catchupPending;
    QSet<QString> m_caughtUp;
    QSet<QString> m_blocked;
    QSet<QString> m_sending;
    QHash<QString, QString> m_activeBatch;
    bool m_membershipKnown = false;
};

} // namespace Wave
