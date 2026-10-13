// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderXmpp.h"
#include "wave/EventStore.h"
#include "wave/LocalTransport.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"

#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QRegularExpression>
#include <QProcess>
#include <QScopeGuard>
#include <QSslCertificate>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QXmppClient.h>
#include <QXmppConfiguration.h>
#include <QXmppLogger.h>
#include <QXmppMessage.h>
#include <QXmppPasswordChecker.h>
#include <QXmppServer.h>
#include <QtTest>

#include <memory>
#include <optional>

using namespace Wave;

namespace
{
class LocalPasswordChecker final : public QXmppPasswordChecker
{
public:
    explicit LocalPasswordChecker(QString domain)
        : m_domain(std::move(domain))
    {
    }

protected:
    QXmppPasswordReply::Error getPassword(const QXmppPasswordRequest &request,
                                           QString &password) override
    {
        if (request.domain() != m_domain
            || (request.username() != QStringLiteral("wave-provider")
                && request.username() != QStringLiteral("bob")))
            return QXmppPasswordReply::AuthorizationError;
        password = QStringLiteral("test-only-provider-password");
        return QXmppPasswordReply::NoError;
    }

private:
    QString m_domain;
};

bool makeIdentity(const QString &directory, const QString &domain, QString *certificatePath,
                 QString *keyPath, QString *diagnostic)
{
    *certificatePath = directory + QLatin1Char('/') + domain + QStringLiteral(".crt");
    *keyPath = directory + QLatin1Char('/') + domain + QStringLiteral(".key");
    QProcess openssl;
    openssl.start(QStringLiteral("openssl"),
                  {QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"),
                   QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
                   QStringLiteral("-keyout"), *keyPath, QStringLiteral("-out"), *certificatePath,
                   QStringLiteral("-days"), QStringLiteral("1"), QStringLiteral("-subj"),
                   QStringLiteral("/CN=") + domain, QStringLiteral("-addext"),
                   QStringLiteral("subjectAltName=DNS:") + domain});
    if (!openssl.waitForStarted(5000) || !openssl.waitForFinished(15000)
        || openssl.exitStatus() != QProcess::NormalExit || openssl.exitCode() != 0) {
        *diagnostic = QString::fromUtf8(openssl.readAllStandardError());
        return false;
    }
    return true;
}

quint16 listenerPort(const QXmppServer &server, int index)
{
    const auto listeners = server.findChildren<QTcpServer *>();
    return index < listeners.size() ? listeners.at(index)->serverPort() : 0;
}

class ProviderS2SProxy final : public QTcpServer
{
public:
    bool listenForProviders(quint16 alphaPort, quint16 betaPort)
    {
        m_ports.insert(QStringLiteral("alpha.localhost"), alphaPort);
        m_ports.insert(QStringLiteral("beta.localhost"), betaPort);
        return listen(QHostAddress::LocalHostIPv6, 5269);
    }

    QStringList routes() const { return m_routes; }
    QStringList activity() const { return m_activity; }

protected:
    void incomingConnection(qintptr descriptor) override
    {
        auto *client = new QTcpSocket(this);
        if (!client->setSocketDescriptor(descriptor)) {
            client->deleteLater();
            return;
        }
        auto relay = std::make_shared<Relay>();
        relay->client = client;
        m_relays.insert(client, relay);
        connect(client, &QTcpSocket::readyRead, this, [this, client] { forwardClientData(client); });
        connect(client, &QTcpSocket::disconnected, this, [this, client] {
            const auto relay = m_relays.take(client);
            m_activity.append(QStringLiteral("client disconnected"));
            if (relay && relay->server)
                relay->server->abort();
            client->deleteLater();
        });
    }

private:
    struct Relay
    {
        QTcpSocket *client = nullptr;
        QTcpSocket *server = nullptr;
        QByteArray opening;
        bool connected = false;
    };

    void forwardClientData(QTcpSocket *client)
    {
        const auto relay = m_relays.value(client);
        if (!relay)
            return;
        const QByteArray bytes = client->readAll();
        m_activity.append(QStringLiteral("client->proxy bytes=%1").arg(bytes.size()));
        if (relay->connected) {
            relay->server->write(bytes);
            return;
        }
        relay->opening += bytes;
        static const QRegularExpression toDomain(QStringLiteral("\\bto=['\"]([^'\"]+)['\"]"));
        const auto match = toDomain.match(QString::fromLatin1(relay->opening));
        if (!match.hasMatch()) {
            if (relay->opening.size() > 8192)
                client->abort();
            return;
        }
        const QString domain = match.captured(1);
        const quint16 port = m_ports.value(domain, 0);
        if (port == 0) {
            client->abort();
            return;
        }
        m_routes.append(QStringLiteral("to=%1 backend=%2").arg(domain).arg(port));
        m_activity.append(QStringLiteral("connecting backend for %1:%2").arg(domain).arg(port));
        auto *server = new QTcpSocket(this);
        relay->server = server;
        connect(server, &QTcpSocket::connected, this, [this, relay, domain, port] {
            relay->connected = true;
            m_activity.append(QStringLiteral("backend connected for %1:%2").arg(domain).arg(port));
            relay->server->write(relay->opening);
            relay->opening.clear();
        });
        connect(server, &QTcpSocket::readyRead, this, [this, relay] {
            const QByteArray response = relay->server->readAll();
            m_activity.append(QStringLiteral("backend->client bytes=%1").arg(response.size()));
            relay->client->write(response);
        });
        connect(server, &QTcpSocket::errorOccurred, this, [this, server, domain](QAbstractSocket::SocketError) {
            m_activity.append(QStringLiteral("backend error for %1: %2").arg(domain, server->errorString()));
        });
        connect(server, &QTcpSocket::disconnected, relay->client,
                &QTcpSocket::disconnectFromHost);
        server->connectToHost(QHostAddress::LocalHost, port);
    }

    QHash<QString, quint16> m_ports;
    QHash<QTcpSocket *, std::shared_ptr<Relay>> m_relays;
    QStringList m_routes;
    QStringList m_activity;
};
}

class TestProviderFederation final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void independentProvidersDiscoverExchangePresenceAndDeliverInvitation();
};

void TestProviderFederation::independentProvidersDiscoverExchangePresenceAndDeliverInvitation()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "could not create the independent-provider test directory");
    QString alphaCertificate;
    QString alphaKey;
    QString betaCertificate;
    QString betaKey;
    QString diagnostic;
    QVERIFY2(makeIdentity(directory.path(), QStringLiteral("alpha.localhost"), &alphaCertificate,
                          &alphaKey, &diagnostic),
             qPrintable(QStringLiteral("could not create alpha's XMPP certificate: ") + diagnostic));
    QVERIFY2(makeIdentity(directory.path(), QStringLiteral("beta.localhost"), &betaCertificate,
                          &betaKey, &diagnostic),
             qPrintable(QStringLiteral("could not create beta's XMPP certificate: ") + diagnostic));

    const auto alphaAuthorities = QSslCertificate::fromPath(alphaCertificate);
    const auto betaAuthorities = QSslCertificate::fromPath(betaCertificate);
    QVERIFY2(alphaAuthorities.size() == 1 && betaAuthorities.size() == 1,
             "could not load both provider certificates for authenticated client connections");

    LocalPasswordChecker alphaPassword(QStringLiteral("alpha.localhost"));
    LocalPasswordChecker betaPassword(QStringLiteral("beta.localhost"));
    QXmppServer alphaServer;
    QXmppServer betaServer;
    alphaServer.setDomain(QStringLiteral("alpha.localhost"));
    alphaServer.setLocalCertificate(alphaCertificate);
    alphaServer.setPrivateKey(alphaKey);
    alphaServer.setPasswordChecker(&alphaPassword);
    betaServer.setDomain(QStringLiteral("beta.localhost"));
    betaServer.setLocalCertificate(betaCertificate);
    betaServer.setPrivateKey(betaKey);
    betaServer.setPasswordChecker(&betaPassword);
    QVERIFY2(alphaServer.listenForClients(QHostAddress::LocalHost, 0),
             "alpha could not open its XMPP client listener");
    QVERIFY2(alphaServer.listenForServers(QHostAddress::LocalHost, 0),
             "alpha could not open its XMPP S2S listener");
    QVERIFY2(betaServer.listenForClients(QHostAddress::LocalHost, 0),
             "beta could not open its XMPP client listener");
    QVERIFY2(betaServer.listenForServers(QHostAddress::LocalHost, 0),
             "beta could not open its XMPP S2S listener");
    const quint16 alphaClientPort = listenerPort(alphaServer, 0);
    const quint16 alphaServerPort = listenerPort(alphaServer, 1);
    const quint16 betaClientPort = listenerPort(betaServer, 0);
    const quint16 betaServerPort = listenerPort(betaServer, 1);
    QVERIFY2(alphaClientPort && alphaServerPort && betaClientPort && betaServerPort,
             "one of the independent provider listeners reported port zero");

    ProviderS2SProxy proxy;
    QVERIFY2(proxy.listenForProviders(alphaServerPort, betaServerPort),
             qPrintable(QStringLiteral("the local S2S proxy could not bind ::1:5269: ")
                        + proxy.errorString()));
    QXmppClient bob;
    Server::ProviderXmppControl alphaProvider(
        Host{QStringLiteral("alpha.localhost")},
        QUrl(QStringLiteral("https://api.alpha.localhost/wave")),
        QStringLiteral("test-only-provider-password"), QStringLiteral("127.0.0.1"),
        alphaClientPort, alphaAuthorities);
    Server::ProviderXmppControl betaProvider(
        Host{QStringLiteral("beta.localhost")},
        QUrl(QStringLiteral("https://api.beta.localhost/wave")),
        QStringLiteral("test-only-provider-password"), QStringLiteral("127.0.0.1"),
        betaClientPort, betaAuthorities);
    QStringList xmppLog;
    const auto cleanup = qScopeGuard([&] {
        bob.disconnectFromServer();
        alphaProvider.stop();
        betaProvider.stop();
        proxy.close();
        alphaServer.close();
        betaServer.close();
        QCoreApplication::processEvents();
    });

    QXmppLogger *logger = QXmppLogger::getLogger();
    const auto oldLoggingType = logger->loggingType();
    const auto oldMessageTypes = logger->messageTypes();
    const auto restoreLogger = qScopeGuard([logger, oldLoggingType, oldMessageTypes] {
        logger->setLoggingType(oldLoggingType);
        logger->setMessageTypes(oldMessageTypes);
    });
    logger->setLoggingType(QXmppLogger::SignalLogging);
    logger->setMessageTypes(QXmppLogger::AnyMessage);
    for (QXmppServer *server : {&alphaServer, &betaServer}) {
        connect(server, &QXmppLoggable::logMessage, server,
                [&xmppLog](QXmppLogger::MessageType, const QString &message) {
                    xmppLog.append(message);
                });
    }
    QVERIFY2(!alphaProvider.configurationError() && !betaProvider.configurationError(),
             "one of the independently configured providers rejected its identity");
    QString alphaError;
    QString betaError;
    connect(&alphaProvider, &Server::ProviderXmppControl::connectionError, &alphaProvider,
            [&alphaError](const QString &message) { alphaError = message; });
    connect(&betaProvider, &Server::ProviderXmppControl::connectionError, &betaProvider,
            [&betaError](const QString &message) { betaError = message; });
    alphaProvider.start();
    betaProvider.start();
    QTRY_VERIFY_WITH_TIMEOUT(alphaProvider.isConnected() && betaProvider.isConnected(), 10000);
    QVERIFY2(alphaProvider.isConnected() && betaProvider.isConnected(),
             qPrintable(alphaError + QLatin1Char('\n') + betaError));

    QVERIFY2(!alphaProvider.announceAvailability(QStringLiteral("beta.localhost"), true),
             "alpha announced presence before explicitly trusting beta");
    QVERIFY2(alphaProvider.trustProvider(QStringLiteral("beta.localhost"))
                 && betaProvider.trustProvider(QStringLiteral("alpha.localhost")),
             "the providers could not establish explicit mutual trust for the test");
    std::optional<Server::ProviderService> discovered;
    QString discoveryError;
    alphaProvider.discoverProvider(QStringLiteral("beta.localhost"),
        [&discovered, &discoveryError](std::optional<Server::ProviderService> service,
                                      QString error) {
            discovered = std::move(service);
            discoveryError = std::move(error);
        });
    QElapsedTimer discoveryTimer;
    discoveryTimer.start();
    while (!discovered && discoveryError.isEmpty() && discoveryTimer.elapsed() < 30000)
        QTest::qWait(10);
    if (!discovered) {
        qInfo().noquote() << "S2S proxy routes:" << proxy.routes().join(QLatin1Char('\n'));
        qInfo().noquote() << "S2S proxy activity:" << proxy.activity().join(QLatin1Char('\n'));
        qInfo().noquote() << "QXmpp log:" << xmppLog.join(QLatin1Char('\n'));
    }
    QVERIFY2(discovered.has_value(),
             qPrintable(discoveryError + QLatin1Char('\n')
                        + proxy.activity().join(QLatin1Char('\n')) + QLatin1Char('\n')
                        + proxy.routes().join(QLatin1Char('\n'))));
    QCOMPARE(discovered->home.domain, QStringLiteral("beta.localhost"));
    QCOMPARE(discovered->account, QStringLiteral("wave-provider@beta.localhost"));
    QCOMPARE(discovered->endpoint, QUrl(QStringLiteral("https://api.beta.localhost/wave")));

    bool presenceObserved = false;
    connect(&betaProvider, &Server::ProviderXmppControl::peerAvailabilityChanged,
            &betaProvider, [&presenceObserved](const QString &bare, bool available) {
                if (bare == QStringLiteral("wave-provider@alpha.localhost") && available)
                    presenceObserved = true;
            });
    QVERIFY2(alphaProvider.announceAvailability(QStringLiteral("beta.localhost"), true),
             "the trusted alpha provider refused to announce advisory presence");
    QTRY_VERIFY_WITH_TIMEOUT(presenceObserved, 10000);
    QVERIFY2(presenceObserved, "beta did not receive alpha's advisory presence over S2S");

    QXmppConfiguration bobConfiguration;
    bobConfiguration.setJid(QStringLiteral("bob@beta.localhost"));
    bobConfiguration.setPassword(QStringLiteral("test-only-provider-password"));
    bobConfiguration.setHost(QStringLiteral("127.0.0.1"));
    bobConfiguration.setPort(betaClientPort);
    bobConfiguration.setCaCertificates(betaAuthorities);
    bobConfiguration.setStreamSecurityMode(QXmppConfiguration::TLSRequired);
    bobConfiguration.setIgnoreSslErrors(false);
    bobConfiguration.setDisabledSaslMechanisms({});
    bob.connectToServer(bobConfiguration);
    QTRY_VERIFY_WITH_TIMEOUT(bob.isConnected(), 10000);
    QVERIFY2(bob.isConnected(), "beta's recipient account did not authenticate");

    std::optional<QXmppMessage> received;
    connect(&bob, &QXmppClient::messageReceived, &bob,
            [&received](const QXmppMessage &message) { received = message; });
    bool sendAccepted = false;
    QString sendError;
    connect(&alphaProvider, &Server::ProviderXmppControl::invitationNoticeResult,
            &alphaProvider, [&sendAccepted, &sendError](const QString &, bool accepted,
                                                        const QString &error) {
                sendAccepted = accepted;
                sendError = error;
            });
    const Server::ProviderInvitationNotice invitation{
        ConversationId{QString(32, QLatin1Char('1')) + QStringLiteral("@alpha.localhost")},
        Host{QStringLiteral("alpha.localhost")}, Actor{QStringLiteral("alice@alpha.localhost")},
        Actor{QStringLiteral("bob@beta.localhost")}};
    QVERIFY2(alphaProvider.sendCommittedInvitation(invitation),
             "alpha refused the committed cross-provider invitation notice");
    QElapsedTimer sendTimer;
    sendTimer.start();
    while (!sendAccepted && sendError.isEmpty() && sendTimer.elapsed() < 10000)
        QTest::qWait(10);
    QVERIFY2(sendAccepted,
             qPrintable(sendError + QLatin1Char('\n') + xmppLog.join(QLatin1Char('\n'))));
    QTRY_VERIFY_WITH_TIMEOUT(received.has_value(), 10000);
    QVERIFY2(received.has_value(),
             qPrintable(QStringLiteral("the targeted recipient received no invitation: ")
                        + xmppLog.join(QLatin1Char('\n'))));
    const auto parsedInvitation = Server::ProviderXmppControl::parseInvitationMessage(
        *received, Actor{QStringLiteral("bob@beta.localhost")}, betaProvider.trustPolicy());
    QVERIFY2(parsedInvitation.has_value(),
             "beta rejected alpha's minimal trusted invitation notice");
    QCOMPARE(parsedInvitation->conversation, invitation.conversation);
    QVERIFY2(received->body().isEmpty(), "the federated invitation disclosed a message body");

    std::optional<Server::ProviderInvalidationNotice> receivedInvalidation;
    connect(&betaProvider, &Server::ProviderXmppControl::invalidationNoticeReceived,
            &betaProvider, [&receivedInvalidation](const QString &conversation, qint64 seq) {
                receivedInvalidation = Server::ProviderInvalidationNotice{
                    ConversationId{conversation}, Seq{seq}};
            });
    bool invalidationAccepted = false;
    QString invalidationError;
    connect(&alphaProvider, &Server::ProviderXmppControl::invalidationNoticeResult,
            &alphaProvider, [&invalidationAccepted, &invalidationError](const QString &,
                                                                        bool accepted,
                                                                        const QString &error) {
                invalidationAccepted = accepted;
                invalidationError = error;
            });
    EventStore store(directory.filePath(QStringLiteral("alpha-wave.db")));
    const auto storeFailure = store.open();
    QVERIFY2(!storeFailure.has_value(), "alpha's canonical test store could not open");
    LocalTransport transport(store);
    const Actor owner{QStringLiteral("alice@alpha.localhost")};
    transport.setActor(owner);
    OperationBatch opening = OperationBatch::create(
        invitation.conversation,
        {Operation{CreateConversation{invitation.conversation,
                                      Host{QStringLiteral("alpha.localhost")},
                                      QStringLiteral("Federated"), std::nullopt}},
         Operation{AddParticipant{Actor{QStringLiteral("bob@beta.localhost")},
                                  Role::Participant}}});
    QList<OperationOutcome> openingOutcomes;
    connect(&transport, &WaveTransport::batchResolved, &transport,
            [&openingOutcomes](const ConversationId &, const QString &,
                               const QList<OperationOutcome> &outcomes) {
                openingOutcomes = outcomes;
            });
    transport.submit(opening);
    QVERIFY2(openingOutcomes.size() == 2
                 && std::holds_alternative<Applied>(openingOutcomes.last()),
             "alpha could not commit the conversation and beta membership for invalidation");

    Server::UserStore users(directory.path());
    const auto usersFailure = users.open();
    QVERIFY2(!usersFailure.has_value(),
             qPrintable(usersFailure ? usersFailure->reason
                                     : QStringLiteral("alpha's socket user store could not open")));
    Server::SocketServer waveServer(store, users, transport,
                                    QStringLiteral("alpha.localhost"));
    waveServer.setProviderXmppControl(&alphaProvider);

    const Server::ProviderInvalidationNotice invalidation{invitation.conversation, Seq{3}};
    // SocketServer clears the shared transport actor until a peer authenticates;
    // this integration test invokes its writer directly, so restore the owner.
    transport.setActor(owner);
    transport.submit(OperationBatch::create(
        invitation.conversation,
        {Operation{RenameConversation{QStringLiteral("Committed update")}}}));
    QVERIFY2(openingOutcomes.size() == 1
                 && std::holds_alternative<Applied>(openingOutcomes.first()),
             "alpha's rename did not commit before publishing the invalidation hint");
    QElapsedTimer invalidationTimer;
    invalidationTimer.start();
    while (!invalidationAccepted && invalidationError.isEmpty()
           && invalidationTimer.elapsed() < 10000)
        QTest::qWait(10);
    QVERIFY2(invalidationAccepted,
             qPrintable(invalidationError + QLatin1Char('\n')
                        + xmppLog.join(QLatin1Char('\n'))));
    QTRY_VERIFY_WITH_TIMEOUT(receivedInvalidation.has_value(), 10000);
    QVERIFY2(receivedInvalidation.has_value(),
             "beta did not receive the live invalidation over the authenticated S2S link");
    QCOMPARE(receivedInvalidation->conversation, invalidation.conversation);
    QCOMPARE(receivedInvalidation->seq, invalidation.seq);
}

QTEST_GUILESS_MAIN(TestProviderFederation)
#include "tst_provider_federation.moc"
