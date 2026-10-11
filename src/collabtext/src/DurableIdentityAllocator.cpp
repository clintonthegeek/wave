// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/DurableIdentityAllocator.h"

#include <algorithm>
#include <array>
#include <limits>

namespace Wave::CollabTextAdapter
{

namespace
{

QByteArray actorBytes(const CollabText::ActorId &actor)
{
    const auto bytes = actor.bytes();
    return QByteArray(reinterpret_cast<const char *>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

CollabText::Error error(CollabText::ErrorCode code, const QString &message)
{
    return CollabText::Error(code, message.toStdString());
}

} // namespace

std::shared_ptr<DurableIdentityAllocator> DurableIdentityAllocator::create(const QByteArray &actorId,
                                                                          std::uint64_t nextCounter,
                                                                          DurableReserve reserve,
                                                                          DurableObserve observe,
                                                                          QString &errorMessage)
{
    if (actorId.size() != static_cast<qsizetype>(CollabText::ActorId::kBytes)
        || nextCounter == 0 || !reserve || !observe) {
        errorMessage = QStringLiteral("invalid durable producer allocator configuration");
        return {};
    }

    std::array<std::uint8_t, CollabText::ActorId::kBytes> bytes{};
    std::copy_n(reinterpret_cast<const std::uint8_t *>(actorId.constData()), bytes.size(), bytes.begin());
    const CollabText::ActorId actor = CollabText::ActorId::from_bytes(bytes);
    if (!actor.valid()) {
        errorMessage = QStringLiteral("durable producer actor id is invalid");
        return {};
    }

    errorMessage.clear();
    return std::shared_ptr<DurableIdentityAllocator>(
        new DurableIdentityAllocator(actor, nextCounter, std::move(reserve), std::move(observe)));
}

DurableIdentityAllocator::DurableIdentityAllocator(CollabText::ActorId actor,
                                                   std::uint64_t nextCounter,
                                                   DurableReserve reserve,
                                                   DurableObserve observe)
    : m_actor(std::move(actor))
    , m_nextCounter(nextCounter)
    , m_reserve(std::move(reserve))
    , m_observe(std::move(observe))
{
}

CollabText::Result<std::uint64_t> DurableIdentityAllocator::reserve_run(std::uint64_t count)
{
    if (!m_error.isEmpty())
        return error(CollabText::ErrorCode::io_error, m_error);
    if (count == 0)
        return error(CollabText::ErrorCode::malformed, QStringLiteral("producer range must be positive"));

    const std::uint64_t exhausted = std::numeric_limits<std::uint64_t>::max();
    if (m_nextCounter == exhausted || count > exhausted - m_nextCounter)
        return error(CollabText::ErrorCode::counter_exhausted,
                     QStringLiteral("durable producer counter range is exhausted"));

    DurableReserveResult result = m_reserve(count);
    if (const auto *failure = std::get_if<DurableAllocatorFailure>(&result)) {
        m_error = failure->message;
        return error(CollabText::ErrorCode::io_error, m_error);
    }
    const DurableCounterRange &range = std::get<DurableCounterRange>(result);
    if (range.actorId != actorBytes(m_actor) || range.firstCounter < m_nextCounter
        || range.firstCounter == 0 || range.count != count
        || count > exhausted - range.firstCounter) {
        m_error = QStringLiteral("persistent producer returned a mismatched identity range");
        return error(CollabText::ErrorCode::actor_conflict, m_error);
    }

    const std::uint64_t first = range.firstCounter;
    m_nextCounter = first + count;
    return first;
}

void DurableIdentityAllocator::observe(std::uint64_t counter)
{
    if (!m_error.isEmpty())
        return;
    const std::uint64_t exhausted = std::numeric_limits<std::uint64_t>::max();
    if (counter == 0 || counter == exhausted) {
        m_error = QStringLiteral("observed producer counter is outside the issued range");
        return;
    }
    const std::uint64_t observedNext = counter + 1;
    if (observedNext <= m_nextCounter)
        return;
    const std::optional<QString> failure = m_observe(counter);
    if (failure.has_value()) {
        m_error = *failure;
        return;
    }
    m_nextCounter = observedNext;
}

} // namespace Wave::CollabTextAdapter
