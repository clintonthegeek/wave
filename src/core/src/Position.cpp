// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Position.h"

namespace Wave
{

QByteArray Position::versionPrefix()
{
    return QByteArrayLiteral("wpos1:");
}

Position Position::fromToken(const QByteArray &token)
{
    Position position;
    position.m_token = token;
    if (token.startsWith(versionPrefix())) {
        position.m_body = token.mid(versionPrefix().size());
    }
    return position;
}

QByteArray Position::token() const
{
    return m_token;
}

QString describe(const Position &position)
{
    // Rendered, never parsed. The temptation to reverse this string in a test
    // is exactly the temptation the opaque Position exists to remove.
    return position.isNull() ? QStringLiteral("null")
                             : QStringLiteral("position(%1 serialized bytes)").arg(int(position.token().size()));
}

QString describe(const AnchorResolution &resolution)
{
    if (const auto *offset = std::get_if<ResolvedOffset>(&resolution)) {
        return QStringLiteral("resolved(%1)").arg(qlonglong(offset->offset));
    }
    switch (std::get<AnchorStatus>(resolution)) {
    case AnchorStatus::Resolved:
        return QStringLiteral("resolved");
    case AnchorStatus::Stale:
        return QStringLiteral("stale");
    case AnchorStatus::Detached:
        return QStringLiteral("detached");
    case AnchorStatus::Gone:
        return QStringLiteral("gone");
    }
    Q_UNREACHABLE();
}

} // namespace Wave
