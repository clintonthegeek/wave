// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QString>

namespace Wave
{

/// How one participant looks. Display only.
///
/// ## Nothing here is a role, and nothing here is stored
///
/// Both functions are pure functions of the address. A participant color is not
/// persisted anywhere: it is recomputed from the address every time it is painted, so
/// there is no stored color to drift out of step with the membership it was meant to
/// describe, and there is no column to migrate when the palette changes.
///
/// Neither function takes a `Role` and neither can be given one without changing its
/// signature, which is the point. `ConversationSource` documents `participants` as
/// "membership, not roles", and a widget that can tell an owner from a participant starts
/// deciding what to offer — which is a client's opinion about authorisation, and
/// `AGENTS.md` reserves that to the server. `ParticipantBar` is written against this
/// header precisely so that it cannot ask.
///
/// Three places paint a participant and all three read here: the gutter beside a
/// paragraph (`ConversationBody`), a face chip (`ParticipantBar`), and T-115's digest
/// line in the wave list.

/// A stable color for an address.
///
/// The same address is always the same color, which is what makes a face strip legible at
/// a glance and what lets a reader learn "the orange one said this" without reading a name.
/// Derived from the address rather than from the participant's position in the list, so it
/// does not change when somebody else joins: a color that re-shuffles on every membership
/// change is worse than no color.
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

/// The local part of an address, for display. §1.1's `<username>`.
///
/// A face strip has room for a name, not for `sam@waves.local`. Wave did the same: the
/// recognisable short form on the chip, the unambiguous full address on hover, which is
/// the useful pair.
///
/// Splitting an address is a *display* concern and lives in the widget layer, not in
/// `Types.h` — `Types.h` deliberately has no address parser, because splitting an address
/// is the step that decides who a request is from, and that decision belongs to the host
/// (§1.1). A malformed address has no local part, so it is returned whole rather than
/// being turned into something that looks valid.
inline QString participantLocalPart(const QString &address)
{
    const qsizetype at = address.indexOf(QLatin1Char('@'));
    return at > 0 ? address.left(at) : address;
}

} // namespace Wave