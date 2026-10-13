// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/QueuedWaveTransport.h"

#include "wave/LogCache.h"

#include <QLoggingCategory>

namespace Wave
{

namespace
{
Q_LOGGING_CATEGORY(lcQueuedTransport, "wave.queuedtransport")
}

QueuedWaveTransport::QueuedWaveTransport(WaveTransport &inner, LocalStore &local, Actor actor,
                                         LogCache *cache, QObject *parent)
    : WaveTransport(parent)
    , m_inner(inner)
    , m_local(local)
    , m_actor(std::move(actor))
    , m_cache(cache)
{
    connect(&m_inner, &WaveTransport::batchResolved, this,
            &QueuedWaveTransport::onBatchResolved);
    connect(&m_inner, &WaveTransport::operationsDelivered, this,
            &QueuedWaveTransport::onOperationsDelivered);
    connect(&m_inner, &WaveTransport::historyMismatch, this,
            [this](const ConversationId &conversation, Seq requestedAfter,
                   const HistoryHash &expected, const HistoryHash &served) {
                m_catchupPending.remove(conversation.value);
                m_caughtUp.remove(conversation.value);
                m_blocked.insert(conversation.value);
                Q_EMIT historyMismatch(conversation, requestedAfter, expected, served);
            });
    connect(&m_inner, &WaveTransport::connectionStateChanged, this,
            [this](ConnectionState state) {
                if (state != ConnectionState::Online) {
                    m_authorized.clear();
                    m_catchupPending.clear();
                    m_caughtUp.clear();
                    m_sending.clear();
                    m_activeBatch.clear();
                }
                Q_EMIT connectionStateChanged(state);
            });
    connect(&m_inner, &WaveTransport::membershipAnnounced, this,
            &QueuedWaveTransport::onMembershipAnnounced);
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
    Q_EMIT pendingWorkChanged();

    // Appending to the durable queue is the local recovery boundary. While offline,
    // keep the writer's optimistic action pending; no failed socket attempt is needed.
    if (m_cache && m_inner.isOffline())
        return;

    const bool createsConversation = std::any_of(
        batch.operations.cbegin(), batch.operations.cend(), [](const Operation &operation) {
            return std::holds_alternative<CreateConversation>(operation);
        });
    if (!m_cache || createsConversation) {
        submitStored(batch);
        return;
    }
    const QString key = batch.conversation.value;
    if (!m_membershipKnown || !m_authorized.contains(key) || !m_caughtUp.contains(key))
        return;
    pump(batch.conversation);
}

void QueuedWaveTransport::submitStored(const OperationBatch &batch)
{
    const QString key = batch.conversation.value;
    if (m_sending.contains(key))
        return;
    if (const auto failure = m_local.markOutgoingInFlight(m_actor, batch.batchId)) {
        QList<OperationOutcome> outcomes;
        outcomes.reserve(batch.operations.size());
        for (qsizetype i = 0; i < batch.operations.size(); ++i)
            outcomes.append(Failed{failure->reason, true});
        Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
        return;
    }
    m_sending.insert(key);
    m_activeBatch.insert(key, batch.batchId);
    Q_EMIT pendingWorkChanged();
    m_inner.submit(batch);
}

void QueuedWaveTransport::requestOperations(const ConversationId &conversation, Seq afterSeq,
                                            const HistoryExpectation &history)
{
    if (m_cache) {
        m_caughtUp.remove(conversation.value);
        if (m_membershipKnown && m_authorized.contains(conversation.value))
            m_catchupPending.insert(conversation.value);
    }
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

void QueuedWaveTransport::onMembershipAnnounced(const QList<ConversationId> &conversations)
{
    m_membershipKnown = true;
    m_authorized.clear();
    m_catchupPending.clear();
    m_caughtUp.clear();
    for (const ConversationId &conversation : conversations)
        m_authorized.insert(conversation.value);
    Q_EMIT membershipAnnounced(conversations);
}

void QueuedWaveTransport::onOperationsDelivered(const ConversationId &conversation,
                                                Seq fromSeq, Seq toSeq,
                                                const QList<Event> &events,
                                                const HistoryHash &historyHashAtToSeq)
{
    // LogCache is connected to this decorator, so its slot verifies and folds
    // the accepted events synchronously before this signal returns.
    Q_EMIT operationsDelivered(conversation, fromSeq, toSeq, events, historyHashAtToSeq);
    const QString key = conversation.value;
    if (!m_cache || !m_catchupPending.remove(key))
        return;
    const Seq folded = m_cache->projectionFor(conversation).appliedSeq();
    if (!m_cache->lastError().isEmpty() || folded != toSeq) {
        qCWarning(lcQueuedTransport).noquote()
            << "catch-up did not reach the delivered frontier for" << conversation.value
            << "expected" << toSeq.value << "got" << folded.value
            << m_cache->lastError();
        m_caughtUp.remove(key);
        m_blocked.insert(key);
        return;
    }
    m_blocked.remove(key);
    m_caughtUp.insert(key);
    pump(conversation);
}

void QueuedWaveTransport::pump(const ConversationId &conversation)
{
    const QString key = conversation.value;
    if (!m_cache || m_inner.isOffline() || !m_membershipKnown
        || !m_authorized.contains(key) || !m_caughtUp.contains(key)
        || m_blocked.contains(key) || m_sending.contains(key))
        return;

    const OutgoingBatchList result = m_local.outgoingBatches(m_actor);
    if (const auto *failure = std::get_if<Failed>(&result)) {
        qCWarning(lcQueuedTransport).noquote() << "cannot read outgoing batches:" << failure->reason;
        return;
    }
    const auto &batches = std::get<QList<StoredOutgoingBatch>>(result);
    for (const StoredOutgoingBatch &stored : batches) {
        if (stored.batch.conversation != conversation)
            continue;
        if (stored.state == OutgoingBatchState::Applied)
            continue;
        if (stored.state == OutgoingBatchState::Rejected
            || stored.state == OutgoingBatchState::Refused)
            return; // Later same-conversation edits depend on this terminal batch.
        submitStored(stored.batch);
        return; // One in flight per conversation; later batches wait for its receipt.
    }
}

void QueuedWaveTransport::onBatchResolved(const ConversationId &conversation,
                                          const QString &batchId,
                                          const QList<OperationOutcome> &outcomes)
{
    if (const auto failure = m_local.resolveOutgoingBatch(m_actor, batchId, outcomes)) {
        qCWarning(lcQueuedTransport).noquote() << "cannot persist outgoing batch receipt:" << failure->reason;
        QList<OperationOutcome> retryable;
        retryable.reserve(outcomes.size());
        for (qsizetype i = 0; i < outcomes.size(); ++i)
            retryable.append(Failed{failure->reason, true});
        Q_EMIT batchResolved(conversation, batchId, retryable);
        Q_EMIT pendingWorkChanged();
        return;
    }

    const QString key = conversation.value;
    if (m_activeBatch.value(key) == batchId) {
        m_activeBatch.remove(key);
        m_sending.remove(key);
    }
    const bool retryable = std::any_of(outcomes.cbegin(), outcomes.cend(), [](const auto &outcome) {
        const auto *failed = std::get_if<Failed>(&outcome);
        return failed && failed->retryMeaningful;
    });
    if (retryable)
        m_blocked.insert(key);
    Q_EMIT pendingWorkChanged();
    if (!retryable)
        Q_EMIT batchResolved(conversation, batchId, outcomes);
    if (!retryable && std::all_of(outcomes.cbegin(), outcomes.cend(), [](const auto &outcome) {
            return std::holds_alternative<Applied>(outcome);
        }))
        pump(conversation);
}

} // namespace Wave
