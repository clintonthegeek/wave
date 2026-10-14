// SPDX-License-Identifier: GPL-3.0-or-later
#include "ProfileCatalog.h"

#include <QDir>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace Wave::App
{
namespace
{
bool validId(const QString &id)
{
    const QUuid uuid(id);
    return !uuid.isNull() && uuid.toString(QUuid::WithoutBraces) == id;
}

void writeProfiles(QSettings &settings, const QList<ConnectionProfile> &profiles)
{
    settings.remove(QStringLiteral("profiles"));
    settings.beginWriteArray(QStringLiteral("profiles"), profiles.size());
    for (qsizetype index = 0; index < profiles.size(); ++index) {
        const ConnectionProfile &profile = profiles.at(index);
        settings.setArrayIndex(static_cast<int>(index));
        settings.setValue(QStringLiteral("id"), profile.id);
        settings.setValue(QStringLiteral("name"), profile.name);
        settings.setValue(QStringLiteral("actor"), profile.actorAddress);
        settings.setValue(QStringLiteral("endpoint"), profile.endpoint);
        settings.setValue(QStringLiteral("conversationHost"), profile.conversationHost);
        settings.setValue(QStringLiteral("local"), profile.local);
    }
    settings.endArray();
}
}

ProfileCatalog::ProfileCatalog(QString settingsFile)
    : m_settings(std::move(settingsFile), QSettings::IniFormat)
{
}

QList<ConnectionProfile> ProfileCatalog::profiles()
{
    reload();
    QList<ConnectionProfile> result;
    const int count = m_settings.beginReadArray(QStringLiteral("profiles"));
    result.reserve(count);
    for (int index = 0; index < count; ++index) {
        m_settings.setArrayIndex(index);
        ConnectionProfile profile;
        profile.id = m_settings.value(QStringLiteral("id")).toString();
        profile.name = m_settings.value(QStringLiteral("name")).toString();
        profile.actorAddress = m_settings.value(QStringLiteral("actor")).toString();
        profile.endpoint = m_settings.value(QStringLiteral("endpoint")).toString();
        profile.conversationHost = m_settings.value(QStringLiteral("conversationHost")).toString();
        profile.local = m_settings.value(QStringLiteral("local"), true).toBool();
        if (validId(profile.id) && !profile.name.trimmed().isEmpty()
            && !profile.actorAddress.trimmed().isEmpty())
            result.append(std::move(profile));
    }
    m_settings.endArray();
    return result;
}

std::optional<ConnectionProfile> ProfileCatalog::profile(const QString &id)
{
    const auto all = profiles();
    const auto found = std::find_if(all.cbegin(), all.cend(), [&id](const ConnectionProfile &item) {
        return item.id == id;
    });
    return found == all.cend() ? std::nullopt : std::optional<ConnectionProfile>(*found);
}

QString ProfileCatalog::lastProfileId()
{
    reload();
    const QString id = m_settings.value(QStringLiteral("lastProfile")).toString();
    return profile(id).has_value() ? id : QString();
}

std::optional<QString> ProfileCatalog::save(const ConnectionProfile &profile)
{
    if (!validId(profile.id) || profile.name.trimmed().isEmpty()
        || profile.actorAddress.trimmed().isEmpty())
        return QStringLiteral("profile metadata is incomplete");
    if (!profile.local && (profile.endpoint.trimmed().isEmpty()
                           || profile.conversationHost.trimmed().isEmpty()))
        return QStringLiteral("server profile metadata is incomplete");

    QList<ConnectionProfile> all = profiles();
    const auto existing = std::find_if(all.begin(), all.end(), [&profile](const ConnectionProfile &item) {
        return item.id == profile.id;
    });
    if (existing == all.end())
        all.append(profile);
    else
        *existing = profile;
    writeProfiles(m_settings, all);
    m_settings.sync();
    if (m_settings.status() != QSettings::NoError)
        return QStringLiteral("profile settings could not be saved");
    return std::nullopt;
}

std::optional<QString> ProfileCatalog::remove(const QString &id)
{
    QList<ConnectionProfile> all = profiles();
    const qsizetype priorSize = all.size();
    all.erase(std::remove_if(all.begin(), all.end(), [&id](const ConnectionProfile &item) {
        return item.id == id;
    }), all.end());
    if (all.size() == priorSize)
        return QStringLiteral("profile does not exist");
    writeProfiles(m_settings, all);
    if (m_settings.value(QStringLiteral("lastProfile")).toString() == id)
        m_settings.remove(QStringLiteral("lastProfile"));
    m_settings.sync();
    if (m_settings.status() != QSettings::NoError)
        return QStringLiteral("profile settings could not be updated");
    return std::nullopt;
}

std::optional<QString> ProfileCatalog::select(const QString &id)
{
    if (!profile(id))
        return QStringLiteral("profile does not exist");
    m_settings.setValue(QStringLiteral("lastProfile"), id);
    m_settings.sync();
    if (m_settings.status() != QSettings::NoError)
        return QStringLiteral("selected profile could not be saved");
    return std::nullopt;
}

QString ProfileCatalog::newProfileId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

std::optional<QString> ProfileCatalog::dataDirectory(const QString &applicationDataRoot,
                                                     const QString &profileId)
{
    if (!validId(profileId))
        return std::nullopt;
    return QDir(applicationDataRoot).filePath(QStringLiteral("profiles/%1").arg(profileId));
}

void ProfileCatalog::reload()
{
    m_settings.sync();
}

} // namespace Wave::App
