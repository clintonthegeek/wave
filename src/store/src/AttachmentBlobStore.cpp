// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/AttachmentBlobStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace Wave
{

AttachmentBlobStore::AttachmentBlobStore(QString rootPath)
    : m_rootPath(std::move(rootPath)),
      m_stagingPath(QDir(m_rootPath).filePath(QStringLiteral("staging"))),
      m_blobPath(QDir(m_rootPath).filePath(QStringLiteral("sha256")))
{
}

std::optional<Failed> AttachmentBlobStore::open()
{
    if (m_rootPath.isEmpty()
        || !QDir().mkpath(m_stagingPath)
        || !QDir().mkpath(m_blobPath))
        return Failed{QStringLiteral("cannot create attachment store directories"), false};
    return std::nullopt;
}

QString AttachmentBlobStore::digestHex(const QString &digest) const
{
    if (!digest.startsWith(QStringLiteral("sha256:")))
        return {};
    const QString hex = digest.mid(7);
    if (hex.size() != 64)
        return {};
    for (const QChar c : hex) {
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9'))
              || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))))
            return {};
    }
    return hex;
}

QString AttachmentBlobStore::stagedPath(const QString &digest) const
{
    const QString hex = digestHex(digest);
    return hex.isEmpty() ? QString() : QDir(m_stagingPath).filePath(hex);
}

QString AttachmentBlobStore::blobPath(const QString &digest) const
{
    const QString hex = digestHex(digest);
    return hex.isEmpty() ? QString() : QDir(m_blobPath).filePath(hex);
}

std::optional<Failed> AttachmentBlobStore::stage(
    const AttachmentReference &reference, const QByteArray &bytes)
{
    if (bytes.size() != reference.size()
        || AttachmentReference::fromBytes(reference.mediaType(), reference.name(), bytes)
            != std::optional<AttachmentReference>(reference))
        return Failed{QStringLiteral("attachment bytes do not match their reference"), false};
    const QString path = stagedPath(reference.digest());
    if (path.isEmpty())
        return Failed{QStringLiteral("invalid attachment digest"), false};
    if (QFileInfo::exists(blobPath(reference.digest())))
        return verify(blobPath(reference.digest()), reference, nullptr)
            ? std::nullopt
            : std::optional<Failed>(Failed{QStringLiteral("stored attachment failed integrity check"), false});

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return Failed{QStringLiteral("cannot open staged attachment file"), true};
    if (file.write(bytes) != bytes.size() || !file.commit())
        return Failed{QStringLiteral("cannot commit staged attachment bytes"), true};
    return std::nullopt;
}

bool AttachmentBlobStore::verify(const QString &path,
                                 const AttachmentReference &reference,
                                 QString *error) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("attachment bytes are unavailable");
        return false;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError || bytes.size() != reference.size()) {
        if (error)
            *error = QStringLiteral("attachment size verification failed");
        return false;
    }
    const QString actual = QStringLiteral("sha256:")
        + QString::fromLatin1(QCryptographicHash::hash(
                                  bytes, QCryptographicHash::Sha256).toHex());
    if (actual != reference.digest()) {
        if (error)
            *error = QStringLiteral("attachment digest verification failed");
        return false;
    }
    return true;
}

std::optional<Failed> AttachmentBlobStore::promote(
    const AttachmentReference &reference)
{
    const QString destination = blobPath(reference.digest());
    const QString source = stagedPath(reference.digest());
    if (destination.isEmpty() || source.isEmpty())
        return Failed{QStringLiteral("invalid attachment digest"), false};
    if (QFileInfo::exists(destination)) {
        if (!verify(destination, reference, nullptr))
            return Failed{QStringLiteral("stored attachment failed integrity check"), false};
        QFile::remove(source);
        return std::nullopt;
    }
    if (!verify(source, reference, nullptr))
        return Failed{QStringLiteral("attachment was not staged or failed verification"), false};
    if (!QFile::rename(source, destination))
        return Failed{QStringLiteral("cannot promote staged attachment"), true};
    if (!verify(destination, reference, nullptr))
        return Failed{QStringLiteral("promoted attachment failed integrity check"), false};
    return std::nullopt;
}

std::optional<QByteArray> AttachmentBlobStore::read(
    const AttachmentReference &reference, QString *error) const
{
    const QString path = blobPath(reference.digest());
    if (path.isEmpty() || !verify(path, reference, error))
        return std::nullopt;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("attachment bytes are unavailable");
        return std::nullopt;
    }
    return file.readAll();
}

std::optional<qsizetype> AttachmentBlobStore::collectOrphans(
    const QSet<QString> &referencedDigests, qint64 nowMs, QString *error)
{
    qsizetype removed = 0;
    const auto oldEnough = [nowMs](const QFileInfo &info) {
        return nowMs - info.lastModified().toMSecsSinceEpoch() >= OrphanGraceMs;
    };
    for (const QFileInfo &info : QDir(m_stagingPath).entryInfoList(
             QDir::Files | QDir::NoDotAndDotDot)) {
        if (!oldEnough(info))
            continue;
        if (!QFile::remove(info.absoluteFilePath())) {
            if (error)
                *error = QStringLiteral("cannot collect orphan staged attachment");
            return std::nullopt;
        }
        ++removed;
    }
    for (const QFileInfo &info : QDir(m_blobPath).entryInfoList(
             QDir::Files | QDir::NoDotAndDotDot)) {
        const QString digest = QStringLiteral("sha256:") + info.fileName();
        if (referencedDigests.contains(digest) || !oldEnough(info))
            continue;
        if (!QFile::remove(info.absoluteFilePath())) {
            if (error)
                *error = QStringLiteral("cannot collect orphan attachment blob");
            return std::nullopt;
        }
        ++removed;
    }
    return removed;
}

} // namespace Wave
