// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/QueuedWaveTransport.h"

namespace Wave
{

QueuedWaveTransport::QueuedWaveTransport(WaveTransport &inner, LocalStore &local, Actor actor,
                                         QObject *parent)
    : WaveTransport(parent)
    , m_inner(inner)
    , m_local(local)
    , m_actor(std::move(actor))
{
    connect(&m_inner, &WaveTransport::batchResolved, this,
            &QueuedWaveTransport::onBatchResolved);
    connect(&m_inner, &WaveTransport::operationsDelivered, this,
            &WaveTransport::operationsDelivered);
    connect(&m_inner, &WaveTransport::historyMismatch, this,
            &WaveTransport::historyMismatch);
    connect(&m_inner, &WaveTransport::connectionStateChanged, this,
            &WaveTransport::connectionStateChanged);
    connect(&m_inner, &WaveTransport::membershipAnnounced, this,
            &WaveTransport::membershipAnnounced);
    connect(&m_inner, &WaveTransport::draftPreviewed, this,
            &WaveTransport::draftPreviewed);
    connect(&m_inner, &WaveTransport::draftWithdrawn, this,
            &WaveTransport::draftWithdrawn);
}

void QueuedWaveTransport::submit(const OperationBatch &batch)
{
    if (const auto failure = m_local.enqueueOutgoingBatch(m_actor, batch)) {
        QList<OperationOutcome> outcomes;
        outcomes.reserve(batch.operations.size());
        for (qsizetype i = 0; i < batch.operations.size(); ++i)
            outcomes.append(Failed{failure->reason, failure->retryMeaningful});
        Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
        return;
    }
    if (const auto failure = m_local.markOutgoingInFlight(m_actor, batch.batchId)) {
        QList<OperationOutcome> outcomes;
        outcomes.reserve(batch.operations.size());
        for (qsizetype i = 0; i < batch.operations.size(); ++i)
            outcomes.append(Failed{failure->reason, true});
        Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
        return;
    }
    m_inner.submit(batch);
}

void QueuedWaveTransport::requestOperations(const ConversationId &conversation, Seq afterSeq,
                                            const HistoryExpectation &history)
{
    m_inner.requestOperations(conversation, afterSeq, history);
}

void QueuedWaveTransport::subscribe(const ConversationId &conversation, Seq afterSeq,
                                    const HistoryExpectation &history)
{
    m_inner.subscribe(conversation, afterSeq, history);
}

void QueuedWaveTransport::unsubscribe(const ConversationId &conversation)
{
    m_inner.unsubscribe(conversation);
}

void QueuedWaveTransport::publishDraft(const DraftPreview &draft)
{
    m_inner.publishDraft(draft);
}

void QueuedWaveTransport::withdrawDraft(const ConversationId &conversation, const BlockId &block)
{
    m_inner.withdrawDraft(conversation, block);
}

ConnectionState QueuedWaveTransport::connectionState() const
{
    return m_inner.connectionState();
}

bool QueuedWaveTransport::isOffline() const
{
    return m_inner.isOffline();
}

QString QueuedWaveTransport::describe() const
{
    return QStringLiteral("queued %1").arg(m_inner.describe());
}

void QueuedWaveTransport::onBatchResolved(const ConversationId &conversation,
                                          const QString &batchId,
                                          const QList<OperationOutcome> &outcomes)
{
    if (const auto failure = m_local.resolveOutgoingBatch(m_actor, batchId, outcomes)) {
        qWarning().noquote() << "cannot persist outgoing batch receipt:" << failure->reason;
        QList<OperationOutcome> retryable;
        retryable.reserve(outcomes.size());
        for (qsizetype i = 0; i < outcomes.size(); ++i)
            retryable.append(Failed{failure->reason, true});
        Q_EMIT batchResolved(conversation, batchId, retryable);
        return;
    }
    Q_EMIT batchResolved(conversation, batchId, outcomes);
}

} // namespace Wave
