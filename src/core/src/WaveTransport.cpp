// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/WaveTransport.h"

namespace Wave
{

WaveTransport::WaveTransport(QObject *parent)
    : QObject(parent)
{
}

WaveTransport::~WaveTransport() = default;

std::optional<Failed> WaveTransport::replaceRecovery(const QString &, const OperationBatch &)
{
    return Failed{QStringLiteral("this transport does not support local recovery replacement"), false};
}

std::optional<Failed> WaveTransport::discardRecovery(const QString &)
{
    return Failed{QStringLiteral("this transport does not support local recovery discard"), false};
}

QString connectionStateId(ConnectionState state)
{
    switch (state) {
    case ConnectionState::Offline:
        return QStringLiteral("offline");
    case ConnectionState::Connecting:
        return QStringLiteral("connecting");
    case ConnectionState::Online:
        return QStringLiteral("online");
    case ConnectionState::Suspended:
        return QStringLiteral("suspended");
    }
    return QStringLiteral("offline");
}

} // namespace Wave
