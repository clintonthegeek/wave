// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConnectionProfile.h"

#include <QSettings>

#include <optional>

namespace Wave::App
{

/// Persists profile labels and routing/account metadata only. The settings
/// format has no password or bearer-token field by design.
class ProfileCatalog final
{
public:
    explicit ProfileCatalog(QString settingsFile);

    QList<ConnectionProfile> profiles();
    std::optional<ConnectionProfile> profile(const QString &id);
    QString lastProfileId();
    std::optional<QString> save(const ConnectionProfile &profile);
    std::optional<QString> remove(const QString &id);
    std::optional<QString> select(const QString &id);

    static QString newProfileId();
    static std::optional<QString> dataDirectory(const QString &applicationDataRoot,
                                                const QString &profileId);

private:
    void reload();

    QSettings m_settings;
};

} // namespace Wave::App
