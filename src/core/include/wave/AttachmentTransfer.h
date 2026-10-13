// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>

namespace Wave
{

/// Asynchronous transfer of immutable bytes referenced by a conversation event.
/// It carries no credentials; the authenticated session supplies actor identity.
/// Content is always authorized against the named conversation by the host.
class AttachmentTransfer
{
public:
    using UploadCallback = std::function<void(std::optional<AttachmentReference>, QString)>;
    using DownloadCallback = std::function<void(std::optional<QByteArray>, QString)>;

    virtual ~AttachmentTransfer() = default;

    /// Stages bytes for a future canonical attachment reference. This does not
    /// create an event; the ordinary operation path must commit the reference.
    virtual void uploadAttachment(const ConversationId &conversation,
                                  const QString &mediaType,
                                  const QString &name,
                                  const QByteArray &bytes,
                                  UploadCallback callback) = 0;

    /// Reads bytes only when the actor may currently read the conversation and
    /// its canonical history references this digest.
    virtual void downloadAttachment(const ConversationId &conversation,
                                    const QString &digest,
                                    DownloadCallback callback) = 0;
};

} // namespace Wave
