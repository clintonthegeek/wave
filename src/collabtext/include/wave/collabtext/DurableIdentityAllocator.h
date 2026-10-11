// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <collabtext/Engine.h>

#include <QByteArray>
#include <QString>

#include <functional>
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>

namespace Wave::CollabTextAdapter
{

struct DurableCounterRange
{
    QByteArray actorId;
    std::uint64_t firstCounter;
    std::uint64_t count;
};

struct DurableAllocatorFailure
{
    QString message;
};

using DurableReserveResult = std::variant<DurableCounterRange, DurableAllocatorFailure>;
using DurableReserve = std::function<DurableReserveResult(std::uint64_t)>;
using DurableObserve = std::function<std::optional<QString>(std::uint64_t)>;

/// Bridges Wave's persisted producer ranges to Core's public allocator seam.
/// Callbacks are supplied by Wave storage, keeping this target independent of
/// SQLite and Wave::Store while requiring persistence before Core receives an
/// identity range.
class DurableIdentityAllocator final : public CollabText::Crdt::IdentityAllocator
{
public:
    static std::shared_ptr<DurableIdentityAllocator> create(const QByteArray &actorId,
                                                            std::uint64_t nextCounter,
                                                            DurableReserve reserve,
                                                            DurableObserve observe,
                                                            QString &error);

    CollabText::Result<std::uint64_t> reserve_run(std::uint64_t count) override;
    void observe(std::uint64_t counter) override;
    std::uint64_t peek() const noexcept override { return m_nextCounter; }
    const CollabText::ActorId &actor() const noexcept override { return m_actor; }

    QString lastError() const { return m_error; }

private:
    DurableIdentityAllocator(CollabText::ActorId actor,
                             std::uint64_t nextCounter,
                             DurableReserve reserve,
                             DurableObserve observe);

    CollabText::ActorId m_actor;
    std::uint64_t m_nextCounter;
    DurableReserve m_reserve;
    DurableObserve m_observe;
    QString m_error;
};

} // namespace Wave::CollabTextAdapter
