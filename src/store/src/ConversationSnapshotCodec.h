// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QByteArray>

namespace Wave
{

QByteArray encodeConversationSnapshot(const Actor &actor,
                                     const ConversationView &view,
                                     const QByteArray &historyHash);
bool decodeConversationSnapshot(const QByteArray &bytes,
                               const Actor &actor,
                               const ConversationId &conversation,
                               Seq frontier,
                               const QByteArray &historyHash,
                               ConversationView &view);

} // namespace Wave
