// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderXmpp.h"
#include "wave/EventStore.h"
#include "wave/EventSearchIndex.h"
#include "wave/LocalTransport.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#include "wave/server/ProviderReplicaSync.h"
#include "wave/server/ProviderServiceServer.h"
#include "wave/Canonical.h"
#include "wave/wire/WebSocketTransport.h"

#include <QElapsedTimer>
#include <QDir>
#include <QFile>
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
    QString gammaCertificate;
    QString gammaKey;
    QString diagnostic;
    QVERIFY2(makeIdentity(directory.path(), QStringLiteral("alpha.localhost"), &alphaCertificate,
                          &alphaKey, &diagnostic),
             qPrintable(QStringLiteral("could not create alpha's XMPP certificate: ") + diagnostic));
    QVERIFY2(makeIdentity(directory.path(), QStringLiteral("beta.localhost"), &betaCertificate,
                          &betaKey, &diagnostic),
             qPrintable(QStringLiteral("could not create beta's XMPP certificate: ") + diagnostic));
    QVERIFY2(makeIdentity(directory.path(), QStringLiteral("gamma.localhost"), &gammaCertificate,
                          &gammaKey, &diagnostic),
             qPrintable(QStringLiteral("could not create gamma's provider certificate: ") + diagnostic));

    const auto alphaAuthorities = QSslCertificate::fromPath(alphaCertificate);
    const auto betaAuthorities = QSslCertificate::fromPath(betaCertificate);
    const auto gammaAuthorities = QSslCertificate::fromPath(gammaCertificate);
    QVERIFY2(alphaAuthorities.size() == 1 && betaAuthorities.size() == 1
                 && gammaAuthorities.size() == 1,
             "could not load provider certificates for authenticated client connections");
    QFile betaKeyFile(betaKey);
    QVERIFY2(betaKeyFile.open(QIODevice::ReadOnly), "could not read beta's TLS private key");
    const QSslKey betaPrivateKey(betaKeyFile.readAll(), QSsl::Rsa, QSsl::Pem,
                                 QSsl::PrivateKey);
    QVERIFY2(!betaPrivateKey.isNull(), "could not parse beta's TLS private key");
    QFile alphaKeyFile(alphaKey);
    QVERIFY2(alphaKeyFile.open(QIODevice::ReadOnly), "could not read alpha's TLS private key");
    const QSslKey alphaPrivateKey(alphaKeyFile.readAll(), QSsl::Rsa, QSsl::Pem,
                                  QSsl::PrivateKey);
    QVERIFY2(!alphaPrivateKey.isNull(), "could not parse alpha's TLS private key");
    QFile gammaKeyFile(gammaKey);
    QVERIFY2(gammaKeyFile.open(QIODevice::ReadOnly), "could not read gamma's TLS private key");
    const QSslKey gammaPrivateKey(gammaKeyFile.readAll(), QSsl::Rsa, QSsl::Pem,
                                  QSsl::PrivateKey);
    QVERIFY2(!gammaPrivateKey.isNull(), "could not parse gamma's TLS private key");

    QTcpServer servicePortProbe;
    QVERIFY2(servicePortProbe.listen(QHostAddress::LocalHost, 0),
             "could not reserve a local HTTPS provider service port");
    const quint16 alphaServicePort = servicePortProbe.serverPort();
    servicePortProbe.close();
    const QUrl alphaEndpoint(QStringLiteral("https://127.0.0.1:%1/wave")
                                 .arg(alphaServicePort));

    EventStore alphaStore(directory.filePath(QStringLiteral("alpha-wave.db")));
    const auto alphaStoreFailure = alphaStore.open();
    QVERIFY2(!alphaStoreFailure.has_value(), "alpha's canonical event store could not open");
    AttachmentBlobStore alphaBlobs(directory.filePath(QStringLiteral("alpha-attachments")));
    QVERIFY2(!alphaBlobs.open(), "alpha's attachment store could not open");
    LocalTransport alphaTransport(alphaStore);
    alphaTransport.setAttachmentBlobStore(&alphaBlobs);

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
        alphaEndpoint,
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
    Server::ProviderServiceServer alphaService(
        alphaStore, alphaTransport, Host{QStringLiteral("alpha.localhost")},
        alphaProvider.trustPolicy(), QStringLiteral("/wave"));
    alphaService.setAttachmentBlobStore(&alphaBlobs);
    const auto alphaServiceFailure = alphaService.listen(
        alphaServicePort, alphaAuthorities.first(), alphaPrivateKey,
        {betaAuthorities.first(), gammaAuthorities.first()},
        nullptr, QHostAddress::LocalHost);
    QVERIFY2(!alphaServiceFailure.has_value(),
             qPrintable(alphaServiceFailure ? alphaServiceFailure->reason
                                            : QStringLiteral("alpha provider service failed to listen")));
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

    QList<Server::ProviderInvalidationNotice> receivedInvalidations;
    connect(&betaProvider, &Server::ProviderXmppControl::invalidationNoticeReceived,
            &betaProvider, [&receivedInvalidations](const QString &conversation, qint64 seq) {
                receivedInvalidations.append(Server::ProviderInvalidationNotice{
                    ConversationId{conversation}, Seq{seq}});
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
    const Actor owner{QStringLiteral("alice@alpha.localhost")};
    alphaTransport.setActor(owner);
    InsertBlock alphaBlock;
    alphaBlock.block = BlockId{QStringLiteral("00000000-4000-4000-8000-000000000001")};
    alphaBlock.parentThread = ThreadId{QStringLiteral("root")};
    alphaBlock.positionIntent = InsertIntent::end();
    alphaBlock.body = QStringLiteral("alpha original");
    InsertBlock betaBlock;
    betaBlock.block = BlockId{QStringLiteral("00000000-4000-4000-8000-000000000002")};
    betaBlock.parentThread = ThreadId{QStringLiteral("root")};
    betaBlock.positionIntent = InsertIntent::end();
    betaBlock.body = QStringLiteral("beta original");
    OperationBatch opening = OperationBatch::create(
        invitation.conversation,
        {Operation{CreateConversation{invitation.conversation,
                                      Host{QStringLiteral("alpha.localhost")},
                                      QStringLiteral("Federated"), std::nullopt}},
         Operation{AddParticipant{Actor{QStringLiteral("bob@beta.localhost")},
                                  Role::Participant}},
         Operation{alphaBlock}, Operation{betaBlock}});
    QList<OperationOutcome> openingOutcomes;
    connect(&alphaTransport, &WaveTransport::batchResolved, &alphaTransport,
            [&openingOutcomes](const ConversationId &, const QString &,
                               const QList<OperationOutcome> &outcomes) {
                openingOutcomes = outcomes;
            });
    alphaTransport.submit(opening);
    QVERIFY2(openingOutcomes.size() == 4
                 && std::holds_alternative<Applied>(openingOutcomes.last()),
             "alpha could not commit the conversation and beta membership for invalidation");

    Server::ProviderTrustPolicy gammaTrust;
    QVERIFY2(gammaTrust.trust(QStringLiteral("alpha.localhost")),
             "gamma could not trust alpha as the home whose service it is testing");
    Server::ProviderServiceClient gammaClient(
        Host{QStringLiteral("gamma.localhost")},
        Server::ProviderService{Host{QStringLiteral("alpha.localhost")},
                                QStringLiteral("wave-provider@alpha.localhost"), alphaEndpoint},
        gammaTrust, gammaAuthorities.first(), gammaPrivateKey, alphaAuthorities);
    QVERIFY2(!gammaClient.configurationError(),
             "gamma's independent provider client configuration was rejected");
    bool gammaMembershipDone = false;
    std::optional<Wire::Membership> gammaMembership;
    QString gammaMembershipError;
    gammaClient.membership([&](std::optional<Wire::Membership> membership, QString error) {
        gammaMembership = std::move(membership);
        gammaMembershipError = std::move(error);
        gammaMembershipDone = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(gammaMembershipDone, 10000);
    QVERIFY2(!gammaMembership && !gammaMembershipError.isEmpty(),
             "a third provider without home trust received membership inventory");

    Wire::Request gammaHistoryRequest;
    gammaHistoryRequest.conversation = invitation.conversation;
    gammaHistoryRequest.history = HistoryExpectation::verifyAgainst(Canonical::genesisHash());
    bool gammaHistoryDone = false;
    std::optional<Wire::Frame> gammaHistory;
    QString gammaHistoryError;
    gammaClient.history(gammaHistoryRequest,
        [&](std::optional<Wire::Frame> frame, QString error) {
            gammaHistory = std::move(frame);
            gammaHistoryError = std::move(error);
            gammaHistoryDone = true;
        });
    QTRY_VERIFY_WITH_TIMEOUT(gammaHistoryDone, 10000);
    QVERIFY2(!gammaHistory && !gammaHistoryError.isEmpty(),
             "a third provider without home trust received history");

    Wire::Submit gammaSubmit;
    gammaSubmit.conversation = invitation.conversation;
    gammaSubmit.batchId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    gammaSubmit.operations = {Operation{RenameConversation{QStringLiteral("gamma write")}}};
    gammaSubmit.contentHash = Canonical::batchContentHash(
        gammaSubmit.conversation, gammaSubmit.operations);
    bool gammaSubmitDone = false;
    std::optional<Server::ProviderBatchResult> gammaSubmitResult;
    QString gammaSubmitError;
    gammaClient.submit(Actor{QStringLiteral("attacker@gamma.localhost")}, gammaSubmit,
        [&](std::optional<Server::ProviderBatchResult> result, QString error) {
            gammaSubmitResult = std::move(result);
            gammaSubmitError = std::move(error);
            gammaSubmitDone = true;
        });
    QTRY_VERIFY_WITH_TIMEOUT(gammaSubmitDone, 10000);
    QVERIFY2(!gammaSubmitResult && !gammaSubmitError.isEmpty(),
             "a third provider without home trust reached the batch write path");
    QCOMPARE(alphaStore.committedSeq(invitation.conversation), Seq{4});

    Server::UserStore users(directory.path());
    const auto usersFailure = users.open();
    QVERIFY2(!usersFailure.has_value(),
             qPrintable(usersFailure ? usersFailure->reason
                                     : QStringLiteral("alpha's socket user store could not open")));
    Server::SocketServer waveServer(alphaStore, users, alphaTransport,
                                    QStringLiteral("alpha.localhost"));
    waveServer.setProviderXmppControl(&alphaProvider);

    {
    EventStore betaReplica(directory.filePath(QStringLiteral("beta-wave.db")));
    const auto betaReplicaFailure = betaReplica.open();
    QVERIFY2(!betaReplicaFailure.has_value(), "beta's durable replica store could not open");
    AttachmentBlobStore betaBlobs(directory.filePath(QStringLiteral("beta-attachments")));
    QVERIFY2(!betaBlobs.open(), "beta's attachment cache could not open");
    Server::ProviderReplicaSync replicaSync(
        Host{QStringLiteral("beta.localhost")}, betaReplica, betaProvider,
        betaAuthorities.first(), betaPrivateKey, alphaAuthorities, 60000);
    replicaSync.setAttachmentBlobStore(&betaBlobs);
    const QString betaUserDirectory = directory.filePath(QStringLiteral("beta-users"));
    QVERIFY2(QDir().mkpath(betaUserDirectory), "could not create beta's local user directory");
    Server::UserStore betaUsers(betaUserDirectory);
    const auto betaUsersFailure = betaUsers.open();
    QVERIFY2(!betaUsersFailure.has_value(), "beta's local user store could not open");
    const Actor bobActor{QStringLiteral("bob@beta.localhost")};
    const auto bobCreateFailure = betaUsers.createUser(bobActor, QStringLiteral("Bob"),
                                                       QStringLiteral("bob-password"));
    QVERIFY2(bobCreateFailure.has_value(), "beta could not create its local test user");
    LocalTransport betaTransport(betaReplica);
    betaTransport.setAttachmentBlobStore(&betaBlobs);
    Server::SocketServer betaWaveServer(betaReplica, betaUsers, betaTransport,
                                        QStringLiteral("beta.localhost"));
    betaWaveServer.setAttachmentBlobStore(&betaBlobs);
    betaWaveServer.setProviderReplicaSync(&replicaSync);
    quint16 betaWsPort = 0;
    const auto betaListenFailure = betaWaveServer.listen(0, &betaWsPort);
    QVERIFY2(!betaListenFailure.has_value(), "beta's consumer socket listener could not start");
    Wire::WebSocketTransport betaSocket(
        QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(betaWsPort)));
    betaSocket.setCredentials(bobActor, QStringLiteral("bob-password"));
    QList<QList<OperationOutcome>> betaOutcomes;
    QList<QList<ConversationId>> betaMemberships;
    connect(&betaSocket, &WaveTransport::batchResolved, &betaSocket,
            [&betaOutcomes](const ConversationId &, const QString &,
                            const QList<OperationOutcome> &outcomes) {
                betaOutcomes.append(outcomes);
            });
    connect(&betaSocket, &WaveTransport::membershipAnnounced, &betaSocket,
            [&betaMemberships](const QList<ConversationId> &conversations) {
                betaMemberships.append(conversations);
            });
    betaSocket.connectToHost();
    QTRY_COMPARE_WITH_TIMEOUT(betaSocket.connectionState(), ConnectionState::Online, 10000);
    replicaSync.start();
    QTRY_COMPARE_WITH_TIMEOUT(betaReplica.committedSeq(invitation.conversation).value,
                              qint64(4), 10000);
    EventSearchIndex replicaSearch(betaReplica, bobActor);
    std::optional<SearchPage> replicatedPage;
    QString replicaSearchError;
    replicaSearch.search(SearchRequest{QStringLiteral("beta original"), SearchScope::Current, 10, {}},
        [&replicatedPage, &replicaSearchError](std::optional<SearchPage> page, QString error) {
            replicatedPage = std::move(page);
            replicaSearchError = std::move(error);
        });
    QVERIFY2(replicatedPage.has_value(),
             qPrintable(QStringLiteral("replica search failed after catch-up: %1")
                            .arg(replicaSearchError)));
    QCOMPARE(replicatedPage->results.size(), 1);
    QCOMPARE(replicatedPage->results.first().conversation, invitation.conversation);
    QCOMPARE(replicatedPage->results.first().block, std::optional<BlockId>{betaBlock.block});
    QVERIFY2(replicaSync.canServeReplica(invitation.conversation),
             "beta did not mark the inventory-authorized replica as servable");
    QVERIFY2(alphaStore.actorMayRead(
                 invitation.conversation, Actor{QStringLiteral("bob@beta.localhost")}),
             "alpha's parent log did not retain beta's admitted member");
    QVERIFY2(betaReplica.actorMayRead(
                 invitation.conversation, Actor{QStringLiteral("bob@beta.localhost")}),
             "beta's initial replica did not retain its parent member projection");

    const Server::ProviderInvalidationNotice invalidation{invitation.conversation, Seq{5}};
    ReplaceBody betaEdit{betaBlock.block, Revision{1},
                         QStringLiteral("beta concurrent edit")};
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(
                                 betaMemberships.cbegin(), betaMemberships.cend(),
                                 [&invitation](const auto &conversations) {
                                     return conversations.contains(invitation.conversation);
                                 }),
                             10000);
    const auto remoteBatch = OperationBatch::create(invitation.conversation,
                                                    {Operation{betaEdit}});
    betaSocket.submit(remoteBatch);
    // The remote request is now in flight while alpha commits its independent
    // block edit; the home serializes both under one canonical event sequence.
    alphaTransport.setActor(owner);
    alphaTransport.submit(OperationBatch::create(
        invitation.conversation,
        {Operation{ReplaceBody{alphaBlock.block, Revision{1},
                               QStringLiteral("alpha concurrent edit")}}}));
    QVERIFY2(openingOutcomes.size() == 1
                 && std::holds_alternative<Applied>(openingOutcomes.first()),
             "alpha's concurrent block edit did not commit");
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(
                                 receivedInvalidations.cbegin(), receivedInvalidations.cend(),
                                 [&invalidation](const auto &notice) {
                                     return notice.seq == invalidation.seq;
                                 }),
                             10000);
    QTRY_COMPARE_WITH_TIMEOUT(betaOutcomes.size(), 1, 10000);
    const auto firstOutcomes = betaOutcomes.first();
    QVERIFY2(firstOutcomes.size() == 1
                 && std::holds_alternative<Applied>(firstOutcomes.first()),
             "the home did not accept beta's concurrently submitted block edit");
    QTRY_COMPARE_WITH_TIMEOUT(betaReplica.committedSeq(invitation.conversation).value,
                              qint64(6), 10000);

    betaSocket.submit(remoteBatch);
    QTRY_COMPARE_WITH_TIMEOUT(betaOutcomes.size(), 2, 10000);
    QCOMPARE(betaOutcomes.last().size(), firstOutcomes.size());
    QCOMPARE(std::get<Applied>(betaOutcomes.last().first()).seq,
             std::get<Applied>(firstOutcomes.first()).seq);
    QCOMPARE(alphaStore.committedSeq(invitation.conversation), Seq{6});
    const auto alphaEditEvent = alphaStore.eventAt(invitation.conversation, Seq{5});
    const auto betaEditEvent = alphaStore.eventAt(invitation.conversation, Seq{6});
    QVERIFY2(alphaEditEvent && betaEditEvent,
             "home log did not retain both independently submitted edits");
    QCOMPARE(std::get<ReplaceBody>(alphaEditEvent->operation).block, alphaBlock.block);
    QCOMPARE(std::get<ReplaceBody>(betaEditEvent->operation).block, betaBlock.block);
    QTRY_VERIFY_WITH_TIMEOUT(std::any_of(
                                 receivedInvalidations.cbegin(), receivedInvalidations.cend(),
                                 [](const auto &notice) { return notice.seq == Seq{6}; }),
                             10000);
    QElapsedTimer invalidationTimer;
    invalidationTimer.start();
    while (!invalidationAccepted && invalidationError.isEmpty()
           && invalidationTimer.elapsed() < 10000)
        QTest::qWait(10);
    QVERIFY2(invalidationAccepted,
             qPrintable(invalidationError + QLatin1Char('\n')
                        + xmppLog.join(QLatin1Char('\n'))));
    QTRY_VERIFY_WITH_TIMEOUT(!receivedInvalidations.isEmpty(), 10000);
    QVERIFY2(!receivedInvalidations.isEmpty(),
             "beta did not receive the live invalidation over the authenticated S2S link");
    QVERIFY2(std::all_of(receivedInvalidations.cbegin(), receivedInvalidations.cend(),
                         [&invalidation](const auto &notice) {
                             return notice.conversation == invalidation.conversation;
                         }),
             "beta received an invalidation for an unexpected conversation");
    QVERIFY2(std::any_of(receivedInvalidations.cbegin(), receivedInvalidations.cend(),
                         [](const auto &notice) { return notice.seq == Seq{6}; }),
             "beta did not receive the second committed invalidation after its forwarded edit");

    int duplicateNoticeCatchups = 0;
    connect(&replicaSync, &Server::ProviderReplicaSync::caughtUp, &replicaSync,
            [&duplicateNoticeCatchups, &invalidation](const ConversationId &conversation, Seq) {
                if (conversation == invalidation.conversation)
                    ++duplicateNoticeCatchups;
            });
    for (int i = 1; i <= 2; ++i) {
        QVERIFY2(alphaProvider.sendInvalidationNotice(
                     QStringLiteral("beta.localhost"),
                     Server::ProviderInvalidationNotice{invitation.conversation, Seq{4}}),
                 "alpha could not send a duplicate stale invalidation hint");
        QTRY_VERIFY_WITH_TIMEOUT(duplicateNoticeCatchups >= i, 10000);
        QCOMPARE(betaReplica.committedSeq(invitation.conversation), Seq{6});
    }

    const QByteArray federatedAttachmentBytes("federated bytes\0from beta",
        sizeof("federated bytes\0from beta") - 1);
    std::optional<AttachmentReference> federatedReference;
    QString uploadError;
    betaSocket.uploadAttachment(invitation.conversation,
        QStringLiteral("application/octet-stream"), QStringLiteral("federated.bin"),
        federatedAttachmentBytes,
        [&federatedReference, &uploadError](std::optional<AttachmentReference> reference,
                                            QString error) {
          federatedReference = std::move(reference);
          uploadError = std::move(error);
        });
    QTRY_VERIFY_WITH_TIMEOUT(federatedReference || !uploadError.isEmpty(), 10000);
    QVERIFY2(federatedReference.has_value(), qPrintable(uploadError));

    TypedNode attachmentNode;
    attachmentNode.kind = TypedNodeKind::Attachment;
    attachmentNode.attachment = *federatedReference;
    const BlockBody attachmentBody = BlockBody::fromNodes(
        BodyFormat::waveBlocksJson(), {attachmentNode});
    InsertBlock attachmentInsert;
    attachmentInsert.block = BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000b1")};
    attachmentInsert.parentThread = ThreadId{QStringLiteral("root")};
    attachmentInsert.positionIntent = InsertIntent::end();
    attachmentInsert.body = attachmentBody.canonicalBody();
    attachmentInsert.bodyFormat = BodyFormat::waveBlocksJson();
    const int outcomesBeforeAttachment = betaOutcomes.size();
    betaSocket.submit(OperationBatch::create(invitation.conversation,
        {Operation{attachmentInsert}}));
    QTRY_COMPARE_WITH_TIMEOUT(betaOutcomes.size(), outcomesBeforeAttachment + 1, 10000);
    QString attachmentOutcomeDetail;
    if (!betaOutcomes.last().isEmpty()) {
        if (const auto *rejected = std::get_if<Rejected>(&betaOutcomes.last().first()))
            attachmentOutcomeDetail = rejected->detail;
        else if (const auto *failed = std::get_if<Failed>(&betaOutcomes.last().first()))
            attachmentOutcomeDetail = failed->reason;
        else if (std::holds_alternative<Refusal>(betaOutcomes.last().first()))
            attachmentOutcomeDetail = QStringLiteral("constant refusal");
    }
    QVERIFY2(betaOutcomes.last().size() == 1
                 && std::holds_alternative<Applied>(betaOutcomes.last().first()),
             qPrintable(QStringLiteral("the home did not accept the reference after beta staged bytes over mTLS: ")
                        + attachmentOutcomeDetail));
    QTRY_COMPARE_WITH_TIMEOUT(betaReplica.committedSeq(invitation.conversation), Seq{7}, 10000);
    QVERIFY(alphaStore.conversationReferencesAttachment(invitation.conversation,
                                                         federatedReference->digest()));
    QCOMPARE(alphaBlobs.read(*federatedReference),
             std::optional<QByteArray>(federatedAttachmentBytes));

    std::optional<QByteArray> fetchedFederatedBytes;
    QString fetchError;
    betaSocket.downloadAttachment(invitation.conversation, federatedReference->digest(),
        [&fetchedFederatedBytes, &fetchError](std::optional<QByteArray> data, QString error) {
          fetchedFederatedBytes = std::move(data);
          fetchError = std::move(error);
        });
    QTRY_VERIFY_WITH_TIMEOUT(fetchedFederatedBytes || !fetchError.isEmpty(), 10000);
    QVERIFY2(fetchedFederatedBytes.has_value(), qPrintable(fetchError));
    QCOMPARE(*fetchedFederatedBytes, federatedAttachmentBytes);
    QCOMPARE(betaBlobs.read(*federatedReference),
             std::optional<QByteArray>(federatedAttachmentBytes));

    const ConversationId child{QString(32, QLatin1Char('2'))
                               + QStringLiteral("@alpha.localhost")};
    const Actor carolActor{QStringLiteral("carol@beta.localhost")};
    betaOutcomes.clear();
    betaSocket.submit(OperationBatch::create(
        child,
        {Operation{CreateConversation{
                       child, Host{QStringLiteral("alpha.localhost")},
                       QStringLiteral("Child only"),
                       ConversationAnchor{invitation.conversation,
                                         Anchor{alphaBlock.block, Position::null()}}}},
         Operation{AddParticipant{carolActor, Role::Participant}}}));
    QTRY_COMPARE_WITH_TIMEOUT(betaOutcomes.size(), 1, 10000);
    QVERIFY2(betaOutcomes.first().size() == 2
                 && std::holds_alternative<Applied>(betaOutcomes.first().first())
                 && std::holds_alternative<Applied>(betaOutcomes.first().last()),
             "alpha did not atomically accept a participant's anchored-child create forwarded from beta");
    QTRY_COMPARE_WITH_TIMEOUT(betaReplica.committedSeq(child), Seq{2}, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(replicaSync.canServeReplica(child), 10000);
    QVERIFY2(replicaSync.canServeReplica(child),
             "beta did not inventory the child through its current child-only member");
    QVERIFY2(alphaStore.actorMayRead(invitation.conversation, bobActor),
             "alpha's parent ACL lost beta's parent member while creating the child");
    QVERIFY2(betaReplica.actorMayRead(invitation.conversation, bobActor),
             "beta's parent-only member lost its parent conversation access");
    QVERIFY2(betaReplica.actorMayRead(child, bobActor),
             "the beta participant who created the child did not become its owner");
    QVERIFY2(betaReplica.actorMayRead(child, carolActor),
             "the child-only beta member did not receive the child replica");
    QVERIFY2(!betaReplica.actorMayRead(invitation.conversation, carolActor),
             "child membership leaked the parent conversation to the child-only actor");
    QVERIFY2(betaReplica.actorMayRead(invitation.conversation, owner),
             "the parent owner lost access in beta's replica");
    QVERIFY2(!betaReplica.actorMayRead(child, owner),
             "replication made a parent-only owner a child member");

    Wire::Request gammaChildRequest;
    gammaChildRequest.conversation = child;
    gammaChildRequest.history = HistoryExpectation::verifyAgainst(Canonical::genesisHash());
    bool gammaChildDone = false;
    std::optional<Wire::Frame> gammaChildHistory;
    QString gammaChildError;
    gammaClient.history(gammaChildRequest,
        [&](std::optional<Wire::Frame> frame, QString error) {
            gammaChildHistory = std::move(frame);
            gammaChildError = std::move(error);
            gammaChildDone = true;
        });
    QTRY_VERIFY_WITH_TIMEOUT(gammaChildDone, 10000);
    QVERIFY2(!gammaChildHistory && !gammaChildError.isEmpty(),
             "the third provider received the private child history");

    alphaService.stopListening();
    alphaTransport.setActor(owner);
    alphaTransport.submit(OperationBatch::create(
        invitation.conversation,
        {Operation{ReplaceBody{alphaBlock.block, Revision{2},
                               QStringLiteral("edit while beta is offline")}}}));
    QVERIFY2(openingOutcomes.size() == 1
                 && std::holds_alternative<Applied>(openingOutcomes.first()),
             "alpha could not commit while beta's provider service link was offline");
    bool outageObserved = false;
    connect(&replicaSync, &Server::ProviderReplicaSync::syncFailed, &replicaSync,
            [&outageObserved](const ConversationId &, const QString &) {
                outageObserved = true;
            });
    replicaSync.reconcileNow();
    QTRY_VERIFY_WITH_TIMEOUT(outageObserved, 10000);
    QCOMPARE(betaReplica.committedSeq(invitation.conversation), Seq{7});
    }

    const auto serviceRestartFailure = alphaService.listen(
        alphaServicePort, alphaAuthorities.first(), alphaPrivateKey, betaAuthorities,
        nullptr, QHostAddress::LocalHost);
    QVERIFY2(!serviceRestartFailure.has_value(),
             qPrintable(serviceRestartFailure ? serviceRestartFailure->reason
                                              : QStringLiteral("alpha service could not restart")));
    EventStore restartedReplica(directory.filePath(QStringLiteral("beta-wave.db")));
    const auto reopenedFailure = restartedReplica.open();
    QVERIFY2(!reopenedFailure.has_value(), "beta could not reopen its durable replica after restart");
    QCOMPARE(restartedReplica.committedSeq(invitation.conversation), Seq{7});
    betaProvider.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!betaProvider.isConnected(), 5000);
    Server::ProviderXmppControl restartedBetaProvider(
        Host{QStringLiteral("beta.localhost")},
        QUrl(QStringLiteral("https://api.beta.localhost/wave")),
        QStringLiteral("test-only-provider-password"), QStringLiteral("127.0.0.1"),
        betaClientPort, betaAuthorities);
    QVERIFY2(restartedBetaProvider.trustProvider(QStringLiteral("alpha.localhost")),
             "restarted beta provider could not restore its explicit alpha trust");
    restartedBetaProvider.start();
    QTRY_VERIFY_WITH_TIMEOUT(restartedBetaProvider.isConnected(), 10000);
    Server::ProviderReplicaSync restartedSync(
        Host{QStringLiteral("beta.localhost")}, restartedReplica, restartedBetaProvider,
        betaAuthorities.first(), betaPrivateKey, alphaAuthorities, 60000);
    Server::UserStore restartedUsers(directory.filePath(QStringLiteral("beta-users")));
    QVERIFY2(!restartedUsers.open(), "beta's user store must reopen for the consumer listener restart");
    LocalTransport restartedTransport(restartedReplica);
    Server::SocketServer restartedSocketServer(restartedReplica, restartedUsers, restartedTransport,
                                               QStringLiteral("beta.localhost"));
    const auto withoutSync = restartedSocketServer.listen(0);
    QVERIFY2(withoutSync && withoutSync->reason.contains(QStringLiteral("another provider")),
             "a non-federated endpoint must still reject a foreign conversation store");
    restartedSocketServer.setProviderReplicaSync(&restartedSync);
    quint16 restartedPort = 0;
    const auto restartListen = restartedSocketServer.listen(0, &restartedPort);
    QVERIFY2(!restartListen, "a federated consumer endpoint must reopen its persisted remote replicas");
    Wire::WebSocketTransport restartedBob(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(restartedPort)));
    restartedBob.setCredentials(Actor{QStringLiteral("bob@beta.localhost")}, QStringLiteral("bob-password"));
    bool restartedMembershipReceived = false;
    QList<ConversationId> restartedMembership;
    connect(&restartedBob, &WaveTransport::membershipAnnounced, &restartedBob,
            [&](const QList<ConversationId> &ids) {
                restartedMembership = ids;
                restartedMembershipReceived = true;
            });
    restartedBob.connectToHost();
    QTRY_VERIFY_WITH_TIMEOUT(restartedMembershipReceived, 10000);
    QVERIFY2(!restartedMembership.contains(invitation.conversation),
             "a persisted replica must not be disclosed before fresh entitlement reconciliation");
    restartedSync.reconcileNow();
    QTRY_COMPARE_WITH_TIMEOUT(restartedReplica.committedSeq(invitation.conversation),
                              Seq{8}, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(restartedMembership.contains(invitation.conversation), 10000);
    QVERIFY2(restartedMembership.contains(invitation.conversation),
             "fresh home entitlement must make the reopened replica available to Bob");
}

QTEST_GUILESS_MAIN(TestProviderFederation)
#include "tst_provider_federation.moc"
