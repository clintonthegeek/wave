// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Position.h"

namespace Wave
{

QByteArray Position::versionPrefix()
{
    // The contract is the prefix, not the body. Bump the digit when an engine
    // changes its encoding; tokens written under an older prefix keep decoding
    // to the null Position, which is the safe direction because a null position
    // is valid at every stage (§1, §12).
    return QByteArrayLiteral("wpos1:");
}

Position Position::fromToken(const QByteArray &token)
{
    if (!token.startsWith(versionPrefix())) {
        return Position();
    }
    return Position(token.mid(versionPrefix().size()));
}

QByteArray Position::token() const
{
    if (isNull()) {
        return QByteArray();
    }
    return versionPrefix() + m_body;
}

QString describe(const Position &position)
{
    // Rendered, never parsed. The temptation to reverse this string in a test
    // is exactly the temptation the opaque Position exists to remove.
    return position.isNull() ? QStringLiteral("null")
                             : QStringLiteral("position(wpos1, %1 bytes)").arg(int(position.body().size()));
}

} // namespace Wave
