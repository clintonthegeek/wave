// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Event.h"

#include <QByteArray>
#include <QString>

#include <memory>
#include <cstdint>

namespace Wave::CollabTextAdapter
{

/// Deterministic, disposable translation of legacy whole-body events for one
/// text stream. Each instance starts with the candidate's versioned
/// ProjectionAllocator and must replay the complete canonical prefix in order.
/// It is not a writable device producer and its operation bytes are only stable
/// under this translator version and pinned Core candidate.
class LegacyBodyTranslator
{
public:
    static constexpr std::uint32_t Version = 1;

    LegacyBodyTranslator(const ConversationId &conversation, const BlockId &block, std::uint32_t epoch);
    ~LegacyBodyTranslator();

    LegacyBodyTranslator(const LegacyBodyTranslator &) = delete;
    LegacyBodyTranslator &operator=(const LegacyBodyTranslator &) = delete;

    bool isValid() const;
    QString error() const;

    /// Returns true for both a translated operation and a structural event that
    /// does not change this body. `encoded` is empty for the latter.
    bool apply(const Event &event, QByteArray &encoded);

    QString plainText() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace Wave::CollabTextAdapter
