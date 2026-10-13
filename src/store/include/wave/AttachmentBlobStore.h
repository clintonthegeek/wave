// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"
#include "wave/Refusal.h"

#include <QSet>
#include <QString>

#include <optional>

namespace Wave
{

/// Filesystem storage for immutable attachment bytes. It knows no actor or
/// conversation; callers authorize every transfer and decide which accepted
/// events reference a digest before collection.
class AttachmentBlobStore
{
public:
    static constexpr qint64 OrphanGraceMs = 24LL * 60 * 60 * 1000;

    explicit AttachmentBlobStore(QString rootPath);

    std::optional<Failed> open();
    std::optional<Failed> stage(const AttachmentReference &reference,
                                const QByteArray &bytes);
    /// Makes a staged upload durable at its content-addressed path before the
    /// caller commits the referencing event. An unreferenced result is an orphan.
    std::optional<Failed> promote(const AttachmentReference &reference);
    std::optional<QByteArray> read(const AttachmentReference &reference,
                                   QString *error = nullptr) const;
    std::optional<qsizetype> collectOrphans(const QSet<QString> &referencedDigests,
                                            qint64 nowMs,
                                            QString *error = nullptr);

private:
    QString digestHex(const QString &digest) const;
    QString stagedPath(const QString &digest) const;
    QString blobPath(const QString &digest) const;
    bool verify(const QString &path, const AttachmentReference &reference,
                QString *error) const;

    QString m_rootPath;
    QString m_stagingPath;
    QString m_blobPath;
};

} // namespace Wave
