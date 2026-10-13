// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Types.h"

#include <QUrl>

namespace Wave
{

std::optional<QString> canonicalProviderDomain(const QString &domain)
{
    if (domain.isEmpty() || domain.endsWith(QLatin1Char('.'))) {
        return std::nullopt;
    }
    for (const QChar character : domain) {
        if (character.isSpace() || character == QLatin1Char('@') || character == QLatin1Char('/')
            || character == QLatin1Char('\\') || character == QLatin1Char(':')
            || character == QLatin1Char('#') || character == QLatin1Char('?')
            || character == QLatin1Char('[') || character == QLatin1Char(']')) {
            return std::nullopt;
        }
    }

    const QByteArray ace = QUrl::toAce(domain);
    if (ace.isEmpty() || ace.size() > 253) {
        return std::nullopt;
    }
    const QString canonical = QString::fromLatin1(ace).toLower();
    if (canonical.endsWith(QLatin1Char('.')) || QUrl::fromAce(canonical.toLatin1()).isEmpty()
        || QUrl::toAce(QUrl::fromAce(canonical.toLatin1())).toLower() != canonical.toLatin1()) {
        return std::nullopt;
    }

    const QStringList labels = canonical.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    if (labels.size() < 2) {
        return std::nullopt;
    }
    for (const QString &label : labels) {
        if (label.isEmpty() || label.size() > 63 || label.startsWith(QLatin1Char('-'))
            || label.endsWith(QLatin1Char('-'))) {
            return std::nullopt;
        }
        for (const QChar character : label) {
            const bool lower = character >= QLatin1Char('a') && character <= QLatin1Char('z');
            const bool digit = character >= QLatin1Char('0') && character <= QLatin1Char('9');
            if (!lower && !digit && character != QLatin1Char('-')) {
                return std::nullopt;
            }
        }
    }

    // Numeric dotted quads are IP literals, not provider DNS identities.
    if (labels.size() == 4) {
        bool ipv4 = true;
        for (const QString &label : labels) {
            if (label.isEmpty() || label.size() > 3) {
                ipv4 = false;
                break;
            }
            bool ok = false;
            const int octet = label.toInt(&ok);
            if (!ok || octet > 255) {
                ipv4 = false;
                break;
            }
        }
        if (ipv4) {
            return std::nullopt;
        }
    }
    return canonical;
}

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
