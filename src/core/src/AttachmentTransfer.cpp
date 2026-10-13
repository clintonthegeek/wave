// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/AttachmentTransfer.h"

#include <QCryptographicHash>
#include <QRegularExpression>

namespace Wave
{

std::optional<AttachmentReference> AttachmentReference::create(QString digest,
                                                                QString mediaType,
                                                                qint64 size,
                                                                QString name)
{
    static const QRegularExpression digestPattern(
        QStringLiteral("^sha256:[0-9a-f]{64}$"));
    static const QRegularExpression mediaTypePattern(
        QStringLiteral("^[a-z0-9!#$&^_.+-]+/[a-z0-9!#$&^_.+-]+$"));

    if (!digestPattern.match(digest).hasMatch() || size < 0 || size > MaximumBytes)
        return std::nullopt;
    const QByteArray nameUtf8 = name.toUtf8();
    if (nameUtf8.isEmpty() || nameUtf8.size() > 255
        || QString::fromUtf8(nameUtf8) != name
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))
        return std::nullopt;
    for (const QChar character : name) {
        if (character.category() == QChar::Other_Control)
            return std::nullopt;
    }
    const QByteArray mediaUtf8 = mediaType.toUtf8();
    if (mediaUtf8.size() > 127 || QString::fromLatin1(mediaUtf8) != mediaType
        || !mediaTypePattern.match(mediaType).hasMatch())
        return std::nullopt;
    return AttachmentReference(std::move(digest), std::move(mediaType), size,
                               std::move(name));
}

std::optional<AttachmentReference> AttachmentReference::fromBytes(
    const QString &mediaType, const QString &name, const QByteArray &bytes)
{
    if (bytes.size() > MaximumBytes)
        return std::nullopt;
    const QString digest = QStringLiteral("sha256:")
        + QString::fromLatin1(QCryptographicHash::hash(
                                  bytes, QCryptographicHash::Sha256).toHex());
    return create(digest, mediaType, bytes.size(), name);
}

} // namespace Wave
