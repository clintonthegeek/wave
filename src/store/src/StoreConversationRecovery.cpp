// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/StoreConversationRecovery.h"

#include "wave/WaveTransport.h"

namespace Wave
{

StoreConversationRecovery::StoreConversationRecovery(LocalStore &local, WaveTransport *transport,
                                                     QObject *parent)
    : ConversationRecovery(parent)
    , m_local(local)
{
    if (transport) {
        connect(transport, &WaveTransport::pendingWorkChanged,
                this, &ConversationRecovery::recoveryItemsChanged);
    }
}

ConversationRecoveryItems StoreConversationRecovery::items(const Actor &actor) const
{
    return m_local.conversationRecoveryItems(actor);
}

QString StoreConversationRecovery::describe() const
{
    return QStringLiteral("local conversation recovery");
}

} // namespace Wave
