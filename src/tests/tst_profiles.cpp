// SPDX-License-Identifier: GPL-3.0-or-later
#include "../app/ProfileCatalog.h"
#include "wave/LocalStore.h"

#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

using namespace Wave::App;

class ProfileCatalogTest final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void metadataRoundTripsWithoutSecrets()
    {
        QTemporaryDir dir;
        QVERIFY2(dir.isValid(), "temporary profile directory must be available");
        const QString settingsPath = dir.filePath(QStringLiteral("profiles.ini"));
        const QString password = QStringLiteral("never-persist-this-secret-7821");
        ProfileCatalog catalog(settingsPath);
        ConnectionProfile profile{ProfileCatalog::newProfileId(), QStringLiteral("Work"),
                                  QStringLiteral("alice@example.test"),
                                  QStringLiteral("ws://wave.example.test"),
                                  QStringLiteral("example.test"), false};
        QVERIFY2(!catalog.save(profile), "complete server profile metadata should save");
        QVERIFY2(!catalog.select(profile.id), "saved profile should be selectable");

        ProfileCatalog reloaded(settingsPath);
        const auto found = reloaded.profile(profile.id);
        QVERIFY2(found.has_value(), "profile should survive catalog reload");
        QCOMPARE(found->actorAddress, profile.actorAddress);
        QCOMPARE(found->endpoint, profile.endpoint);
        QCOMPARE(reloaded.lastProfileId(), profile.id);

        QFile settings(settingsPath);
        QVERIFY2(settings.open(QIODevice::ReadOnly), "profile settings should be readable for the secret check");
        QVERIFY2(!settings.readAll().contains(password.toUtf8()), "password must never appear in profile settings");
    }

    void profileDataDirectoriesAreIsolated()
    {
        const QString first = ProfileCatalog::newProfileId();
        const QString second = ProfileCatalog::newProfileId();
        const auto firstPath = ProfileCatalog::dataDirectory(QStringLiteral("/data/wave"), first);
        const auto secondPath = ProfileCatalog::dataDirectory(QStringLiteral("/data/wave"), second);
        QVERIFY2(firstPath && secondPath, "generated profile ids should map to data directories");
        QVERIFY2(*firstPath != *secondPath, "different profiles must have separate cache roots");
        QVERIFY2(!ProfileCatalog::dataDirectory(QStringLiteral("/data/wave"), QStringLiteral("../legacy")),
                 "untrusted profile ids must not escape the profile root");
    }

    void profilesOwnDistinctDocumentProducerIdentities()
    {
        QTemporaryDir root;
        QVERIFY2(root.isValid(), "temporary profile root must be available");
        const auto firstPath = ProfileCatalog::dataDirectory(root.path(), ProfileCatalog::newProfileId());
        const auto secondPath = ProfileCatalog::dataDirectory(root.path(), ProfileCatalog::newProfileId());
        QVERIFY2(firstPath && secondPath, "generated profiles must have data roots");
        QDir().mkpath(*firstPath);
        QDir().mkpath(*secondPath);
        Wave::LocalStore first(*firstPath);
        Wave::LocalStore second(*secondPath);
        QVERIFY2(!first.open(), "first profile local store must open");
        QVERIFY2(!second.open(), "second profile local store must open");
        const Wave::DocumentStream stream{
            Wave::ConversationId{QStringLiteral("0123456789abcdef0123456789abcdef@example.test")},
            Wave::BlockId{QStringLiteral("abcdef0123456789abcdef0123456789")},
            Wave::DocumentPrimitive::Text, 1};
        const auto firstIdentity = first.documentProducerIdentity(stream);
        const auto secondIdentity = second.documentProducerIdentity(stream);
        const auto *firstProducer = std::get_if<Wave::DocumentProducerIdentity>(&firstIdentity);
        const auto *secondProducer = std::get_if<Wave::DocumentProducerIdentity>(&secondIdentity);
        QVERIFY2(firstProducer && secondProducer, "both profile stores must allocate producer identities");
        QVERIFY2(firstProducer->actorId != secondProducer->actorId,
                 "different profiles must not share producer identity authority");
    }
};

QTEST_GUILESS_MAIN(ProfileCatalogTest)
#include "tst_profiles.moc"
