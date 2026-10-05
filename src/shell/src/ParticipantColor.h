// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QString>

namespace Wave
{

/// A stable color for an address. Display only: not stored, not a role, and not
/// an authorisation input (ADR 0008). The same address is the same color in the
/// gutter, the digest, and later the cursor.
inline QColor participantColor(const QString &address)
{
    static const QColor palette[] = {
        QColor(QStringLiteral("#1d4e89")),
        QColor(QStringLiteral("#0f6e56")),
        QColor(QStringLiteral("#8a4b08")),
        QColor(QStringLiteral("#8f2430")),
        QColor(QStringLiteral("#5c3d8f")),
        QColor(QStringLiteral("#3d5a14")),
        QColor(QStringLiteral("#8a3412")),
        QColor(QStringLiteral("#0f5f6b")),
    };
    const uint index = qHash(address) % std::size(palette);
    return palette[index];
}

} // namespace Wave
