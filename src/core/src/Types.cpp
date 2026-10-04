// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Types.h"

namespace Wave
{

QString roleId(Role role)
{
    switch (role) {
    case Role::Owner:
        return QStringLiteral("owner");
    case Role::Participant:
        return QStringLiteral("participant");
    case Role::Reader:
        return QStringLiteral("reader");
    }
    return QStringLiteral("reader");
}

QString blockKindId(BlockAttrs::Kind kind)
{
    switch (kind) {
    case BlockAttrs::Kind::Paragraph:
        return QStringLiteral("paragraph");
    case BlockAttrs::Kind::Heading:
        return QStringLiteral("heading");
    case BlockAttrs::Kind::ListItem:
        return QStringLiteral("list_item");
    case BlockAttrs::Kind::Quote:
        return QStringLiteral("quote");
    case BlockAttrs::Kind::Code:
        return QStringLiteral("code");
    case BlockAttrs::Kind::Attachment:
        return QStringLiteral("attachment");
    }
    return QStringLiteral("paragraph");
}

namespace
{

/// §4.5.3's two initial values. The registry is a closed list here and the type
/// has no public constructor, so a third format cannot be named until the spec
/// grows one — which is the intended cost. §12 calls the registry additive, and
/// adding to it is a one-line change plus a spec amendment.
QList<BodyFormat> registeredFormats()
{
    return {BodyFormat::textPlain(), BodyFormat::waveBlocksJson()};
}

} // namespace

BodyFormat BodyFormat::textPlain()
{
    return BodyFormat(QStringLiteral("text/plain"));
}

BodyFormat BodyFormat::waveBlocksJson()
{
    return BodyFormat(QStringLiteral("application/wave-blocks+json"));
}

BodyFormat BodyFormat::fromId(const QString &id)
{
    const auto formats = registeredFormats();
    for (const auto &format : formats) {
        if (format.id() == id) {
            return format;
        }
    }
    return BodyFormat(QString());
}

bool BodyFormat::isRegisteredId(const QString &id)
{
    return fromId(id).isValid();
}

} // namespace Wave
