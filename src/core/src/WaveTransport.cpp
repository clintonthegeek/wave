// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/WaveTransport.h"

namespace Wave
{

WaveTransport::WaveTransport(QObject *parent)
    : QObject(parent)
{
}

WaveTransport::~WaveTransport() = default;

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
