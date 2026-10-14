// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationRecovery.h"
#include "wave/LocalStore.h"

namespace Wave
{

class WaveTransport;

/// Store-backed adapter for actor-local rejected-work recovery. It translates
/// LocalStore queue contents into the transport-neutral recovery projection.
class StoreConversationRecovery final : public ConversationRecovery
{
    Q_OBJECT

public:
    StoreConversationRecovery(LocalStore &local, WaveTransport *transport = nullptr,
                              QObject *parent = nullptr);

    ConversationRecoveryItems items(const Actor &actor) const override;
    QString describe() const override;

private:
    LocalStore &m_local;
};

} // namespace Wave
