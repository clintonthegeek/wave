// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderXmpp.h"

#include <QDomDocument>
#include <QAnyStringView>
#include <QElapsedTimer>
#include <QProcess>
#include <QScopeGuard>
#include <QTcpServer>
#include <QSslConfiguration>
#include <QXmlStreamWriter>
#include <QtTest>

#include <QXmppClient.h>
#include <QXmppConfiguration.h>
#include <QXmppDataForm.h>
#include <QXmppDiscoveryIq.h>
#include <QXmppDiscoveryManager.h>
#include <QXmppMessage.h>
#include <QXmppLogger.h>
#include <QXmppPasswordChecker.h>
#include <QXmppServer.h>
#include <QXmppTask.h>
#include <QXmppXmlElement.h>

#include <memory>

using namespace Wave;

namespace
{
QXmppMessage roundTrip(const QXmppMessage &message)
{
    QString xml;
    QXmlStreamWriter writer(&xml);
    message.toXml(&writer);
    QDomDocument document;
    if (!document.setContent(QAnyStringView{xml},
                             QDomDocument::ParseOptions{
                                 QDomDocument::ParseOption::UseNamespaceProcessing}))
        return {};
    QXmppMessage decoded;
    decoded.parse(document.documentElement());
    return decoded;
}

class LocalPasswordChecker final : public QXmppPasswordChecker
{
public:
    explicit LocalPasswordChecker(QString domain = QStringLiteral("alpha.example"),
                                  QStringList usernames = {QStringLiteral("wave-provider"),
                                                           QStringLiteral("consumer")})
        : m_domain(std::move(domain)), m_usernames(std::move(usernames))
    {
    }

protected:
    QXmppPasswordReply::Error getPassword(const QXmppPasswordRequest &request,
                                           QString &password) override
    {
        if (request.domain() != m_domain || !m_usernames.contains(request.username()))
            return QXmppPasswordReply::AuthorizationError;
        password = QStringLiteral("test-only-xmpp-password");
        return QXmppPasswordReply::NoError;
    }

private:
    QString m_domain;
    QStringList m_usernames;
};
}

class TestProviderXmpp final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void configurationRequiresCanonicalHomeTlsEndpointAndSecret();
    void trustIsDefaultDenyAndRevocable();
    void discoveryRequiresWaveFeatureIdentityAndEndpointForm();
    void invitationRoundTripContainsOnlyNotificationFields();
    void invitationRejectsUntrustedOrMismatchedIdentity();
    void invalidationRoundTripContainsOnlyConversationAndSequence();
    void invalidationRejectsMalformedOrUntrustedNotices();
    void incomingServerAnswersTheStandardStreamOpening();
    void providerAccountAuthenticatesAndAdvertisesServiceDiscovery();
};

void TestProviderXmpp::incomingServerAnswersTheStandardStreamOpening()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "could not create temporary S2S certificate directory");
    const QString certificatePath = directory.filePath(QStringLiteral("beta.pem"));
    const QString keyPath = directory.filePath(QStringLiteral("beta-key.pem"));
    QProcess openssl;
    openssl.start(QStringLiteral("openssl"),
                  {QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"),
                   QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
                   QStringLiteral("-keyout"), keyPath, QStringLiteral("-out"), certificatePath,
                   QStringLiteral("-days"), QStringLiteral("1"), QStringLiteral("-subj"),
                   QStringLiteral("/CN=beta.localhost"), QStringLiteral("-addext"),
                   QStringLiteral("subjectAltName=DNS:beta.localhost")});
    QVERIFY2(openssl.waitForStarted(), "could not start openssl for an S2S test certificate");
    QVERIFY2(openssl.waitForFinished(15000), "openssl did not finish the S2S test certificate");
    QVERIFY2(openssl.exitStatus() == QProcess::NormalExit && openssl.exitCode() == 0,
             qPrintable(QString::fromUtf8(openssl.readAllStandardError())));

    QXmppServer server;
    server.setDomain(QStringLiteral("beta.localhost"));
    server.setLocalCertificate(certificatePath);
    server.setPrivateKey(keyPath);
    QVERIFY2(server.listenForServers(QHostAddress::LocalHost, 0),
             "the in-process provider could not open its S2S listener");
    const auto listeners = server.findChildren<QTcpServer *>();
    QCOMPARE(listeners.size(), 1);
    const quint16 port = listeners.first()->serverPort();
    QVERIFY2(port != 0, "the in-process S2S listener reported port zero");

    QTcpSocket peer;
    peer.connectToHost(QHostAddress::LocalHost, port);
    QElapsedTimer connectTimer;
    connectTimer.start();
    while (peer.state() != QAbstractSocket::ConnectedState && connectTimer.elapsed() < 5000)
        QTest::qWait(10);
    QVERIFY2(peer.state() == QAbstractSocket::ConnectedState,
             "the test peer could not connect to the S2S listener");
    QVERIFY2(peer.write(QByteArrayLiteral(
                 "<?xml version='1.0'?><stream:stream xmlns='jabber:server' "
                 "xmlns:db='jabber:server:dialback' "
                 "xmlns:stream='http://etherx.jabber.org/streams' "
                 "version='1.0' from='alpha.localhost' to='beta.localhost'>")) > 0,
             "the test peer could not send the standard S2S opening");
    QVERIFY2(peer.flush(), "the test peer could not flush the S2S opening");
    QElapsedTimer responseTimer;
    responseTimer.start();
    while (peer.bytesAvailable() == 0 && responseTimer.elapsed() < 5000)
        QTest::qWait(10);
    QVERIFY2(peer.bytesAvailable() > 0,
             "QXmpp's incoming S2S stream did not answer the opening; the accepted socket must be attached to its parser");
    const QByteArray response = peer.readAll();
    QVERIFY2(response.contains("<stream:stream") && response.contains("id=")
                 && response.contains("<stream:features"),
             qPrintable(QStringLiteral("the S2S peer returned an incomplete stream response: %1")
                            .arg(QString::fromUtf8(response))));
    QVERIFY2(response.contains("<starttls"),
             qPrintable(QStringLiteral("the S2S peer did not advertise TLS: %1")
                            .arg(QString::fromUtf8(response))));
    peer.abort();
    server.close();
}

void TestProviderXmpp::configurationRequiresCanonicalHomeTlsEndpointAndSecret()
{
    Server::ProviderXmppControl valid(Host{QStringLiteral("ALPHA.Example")},
                                       QUrl(QStringLiteral("https://service.example/wave")),
                                       QStringLiteral("secret"));
    QVERIFY2(!valid.configurationError(), "valid provider XMPP configuration was rejected");
    QCOMPARE(valid.account(), QStringLiteral("wave-provider@alpha.example"));
    QVERIFY2(!valid.isConnected(), "a configured but unstarted XMPP client claims to be connected");

    Server::ProviderXmppControl invalidHome(Host{QStringLiteral("alpha_example")},
                                            QUrl(QStringLiteral("https://service.example/wave")),
                                            QStringLiteral("secret"));
    QVERIFY2(invalidHome.configurationError().has_value(),
             "an invalid provider domain was accepted as an XMPP identity");

    Server::ProviderXmppControl invalidEndpoint(Host{QStringLiteral("alpha.example")},
                                                QUrl(QStringLiteral("http://service.example/wave")),
                                                QStringLiteral("secret"));
    QVERIFY2(invalidEndpoint.configurationError().has_value(),
             "a cleartext service endpoint was accepted");

    Server::ProviderXmppControl missingSecret(Host{QStringLiteral("alpha.example")},
                                              QUrl(QStringLiteral("https://service.example/wave")),
                                              {});
    QVERIFY2(missingSecret.configurationError().has_value(),
             "an empty XMPP service credential was accepted");
}

void TestProviderXmpp::trustIsDefaultDenyAndRevocable()
{
    Server::ProviderTrustPolicy trust;
    QVERIFY2(!trust.trusts(QStringLiteral("beta.example")),
             "a new provider policy did not default to deny");
    QVERIFY2(trust.trust(QStringLiteral("BETA.Example")),
             "a valid provider trust entry could not be canonicalized");
    QVERIFY(trust.trusts(QStringLiteral("beta.example")));
    QCOMPARE(trust.trustedProviders(), QStringList{QStringLiteral("beta.example")});
    QVERIFY2(trust.revoke(QStringLiteral("beta.example")),
             "an existing provider trust entry could not be revoked");
    QVERIFY2(!trust.trusts(QStringLiteral("beta.example")),
             "revoked provider trust remained active");
    QVERIFY2(!trust.trust(QStringLiteral("127.0.0.1")),
             "an IP literal was accepted as a provider trust domain");
}

void TestProviderXmpp::discoveryRequiresWaveFeatureIdentityAndEndpointForm()
{
    const QString account = QStringLiteral("wave-provider@beta.example");
    const QUrl endpoint(QStringLiteral("https://edge.example/wave"));
    const QXmppDiscoInfo info = Server::ProviderXmppControl::serviceDiscoInfo(endpoint);
    const auto service = Server::ProviderXmppControl::parseServiceDiscoInfo(account, info);
    QVERIFY2(service.has_value(), "a complete Wave provider disco result was rejected");
    QCOMPARE(service->home.domain, QStringLiteral("beta.example"));
    QCOMPARE(service->account, account);
    QCOMPARE(service->endpoint, endpoint);

    QXmppDiscoInfo missingFeature = info;
    missingFeature.setFeatures({});
    QVERIFY2(!Server::ProviderXmppControl::parseServiceDiscoInfo(account, missingFeature),
             "discovery accepted an entity without the Wave provider feature");

    QXmppDiscoInfo wrongIdentity = info;
    wrongIdentity.setIdentities({QXmppDiscoIdentity(QStringLiteral("client"),
                                                    QStringLiteral("pc"))});
    QVERIFY2(!Server::ProviderXmppControl::parseServiceDiscoInfo(account, wrongIdentity),
             "discovery accepted the wrong service identity");

    const QXmppDiscoInfo cleartext = Server::ProviderXmppControl::serviceDiscoInfo(
        QUrl(QStringLiteral("http://edge.example/wave")));
    QVERIFY2(!Server::ProviderXmppControl::parseServiceDiscoInfo(account, cleartext),
             "discovery accepted a non-TLS provider endpoint");

}

void TestProviderXmpp::invitationRoundTripContainsOnlyNotificationFields()
{
    const Server::ProviderInvitationNotice notice{
        ConversationId{QStringLiteral("11111111111111111111111111111111@alpha.example")},
        Host{QStringLiteral("alpha.example")}, Actor{QStringLiteral("alice@alpha.example")},
        Actor{QStringLiteral("bob@beta.example")}};
    const QXmppMessage outgoing = Server::ProviderXmppControl::invitationMessage(
        notice, QStringLiteral("wave-provider@alpha.example"));
    QCOMPARE(outgoing.type(), QXmppMessage::Headline);
    QVERIFY2(outgoing.body().isEmpty(), "invitation unexpectedly carries a message body");
    QCOMPARE(outgoing.from(), QStringLiteral("wave-provider@alpha.example"));
    QCOMPARE(outgoing.to(), QStringLiteral("bob@beta.example"));

    const QXmppMessage incoming = roundTrip(outgoing);
    Server::ProviderTrustPolicy trust;
    QVERIFY(trust.trust(QStringLiteral("alpha.example")));
    const auto decoded = Server::ProviderXmppControl::parseInvitationMessage(
        incoming, Actor{QStringLiteral("bob@beta.example")}, trust);
    QVERIFY2(decoded.has_value(), "the minimal invitation element did not survive QXmpp XML round-trip");
    QCOMPARE(decoded->conversation, notice.conversation);
    QCOMPARE(decoded->home, notice.home);
    QCOMPARE(decoded->inviter, notice.inviter);
    QCOMPARE(decoded->invitee, notice.invitee);

    QString xml;
    QXmlStreamWriter writer(&xml);
    outgoing.toXml(&writer);
    QVERIFY2(xml.contains(QStringLiteral("xmlns=\"urn:wave:provider:1\"")),
             qPrintable(QStringLiteral("Wave provider namespace missing from %1").arg(xml)));
    QVERIFY2(!xml.contains(QStringLiteral("title")) && !xml.contains(QStringLiteral("event"))
                 && !xml.contains(QStringLiteral("history")) && !xml.contains(QStringLiteral("token")),
             qPrintable(QStringLiteral("invitation contains forbidden data: %1").arg(xml)));
}

void TestProviderXmpp::invitationRejectsUntrustedOrMismatchedIdentity()
{
    const Server::ProviderInvitationNotice notice{
        ConversationId{QStringLiteral("11111111111111111111111111111111@alpha.example")},
        Host{QStringLiteral("alpha.example")}, Actor{QStringLiteral("alice@alpha.example")},
        Actor{QStringLiteral("bob@beta.example")}};
    QXmppMessage message = roundTrip(Server::ProviderXmppControl::invitationMessage(
        notice, QStringLiteral("wave-provider@alpha.example")));

    Server::ProviderTrustPolicy untrusted;
    QVERIFY2(!Server::ProviderXmppControl::parseInvitationMessage(
                 message, notice.invitee, untrusted),
             "an invitation from an untrusted home was accepted");

    Server::ProviderTrustPolicy trust;
    QVERIFY(trust.trust(QStringLiteral("alpha.example")));
    QXmppMessage wrongSender = message;
    wrongSender.setFrom(QStringLiteral("wave-provider@rogue.example"));
    QVERIFY2(!Server::ProviderXmppControl::parseInvitationMessage(
                 wrongSender, notice.invitee, trust),
             "the invitation trusted a sender whose domain disagreed with home");

    QVERIFY2(!Server::ProviderXmppControl::parseInvitationMessage(
                 message, Actor{QStringLiteral("mallory@beta.example")}, trust),
             "a notification addressed to another actor was accepted");

    QXmppMessage withBody = message;
    withBody.setBody(QStringLiteral("A hidden title"));
    QVERIFY2(!Server::ProviderXmppControl::parseInvitationMessage(
                 withBody, notice.invitee, trust),
             "an invitation with extra body content was accepted");

    QXmppMessage wrongType = message;
    wrongType.setType(QXmppMessage::Chat);
    QVERIFY2(!Server::ProviderXmppControl::parseInvitationMessage(
                 wrongType, notice.invitee, trust),
             "an invitation with the wrong stanza type was accepted");

    QXmppMessage extraAttribute = message;
    auto element = extraAttribute.extensions().get<QXmpp::Xml::Element>();
    QVERIFY2(element.has_value(), "round-tripped invitation element was absent");
    element->setAttribute(QStringLiteral("title"), QStringLiteral("leak"));
    extraAttribute.extensions().clear();
    extraAttribute.extensions().add(*element);
    QVERIFY2(!Server::ProviderXmppControl::parseInvitationMessage(
                 extraAttribute, notice.invitee, trust),
             "an invitation with an extra attribute was accepted");
}

void TestProviderXmpp::invalidationRoundTripContainsOnlyConversationAndSequence()
{
    const Server::ProviderInvalidationNotice notice{
        ConversationId{QStringLiteral("11111111111111111111111111111111@alpha.example")}, Seq{6}};
    const QString sender = QStringLiteral("wave-provider@alpha.example");
    const QString recipient = QStringLiteral("wave-provider@beta.example");
    const QXmppMessage outgoing = Server::ProviderXmppControl::invalidationMessage(
        notice, sender, recipient);
    QCOMPARE(outgoing.type(), QXmppMessage::Headline);
    QCOMPARE(outgoing.from(), sender);
    QCOMPARE(outgoing.to(), recipient);
    QVERIFY2(outgoing.body().isEmpty(), "an invalidation notice included a message body");
    QCOMPARE(outgoing.extensions().size(), 1);

    const QXmppMessage incoming = roundTrip(outgoing);
    Server::ProviderTrustPolicy trust;
    QVERIFY2(trust.trust(QStringLiteral("alpha.example")),
             "the test could not trust the invalidation home");
    const auto parsed = Server::ProviderXmppControl::parseInvalidationMessage(
        incoming, recipient, trust);
    QVERIFY2(parsed.has_value(), "a well-formed trusted invalidation notice was rejected");
    QCOMPARE(parsed->conversation, notice.conversation);
    QCOMPARE(parsed->seq, Seq{6});
}

void TestProviderXmpp::invalidationRejectsMalformedOrUntrustedNotices()
{
    const Server::ProviderInvalidationNotice notice{
        ConversationId{QStringLiteral("11111111111111111111111111111111@alpha.example")}, Seq{6}};
    const QString sender = QStringLiteral("wave-provider@alpha.example");
    const QString recipient = QStringLiteral("wave-provider@beta.example");
    const QXmppMessage valid = roundTrip(Server::ProviderXmppControl::invalidationMessage(
        notice, sender, recipient));
    Server::ProviderTrustPolicy trust;
    QVERIFY2(trust.trust(QStringLiteral("alpha.example")),
             "the test could not trust the invalidation home");

    QXmppMessage wrongSender = valid;
    wrongSender.setFrom(QStringLiteral("wave-provider@rogue.example"));
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 wrongSender, recipient, trust),
             "an invalidation from a sender outside the conversation home was accepted");

    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 valid, QStringLiteral("wave-provider@rogue.example"), trust),
             "an invalidation for another provider account was accepted");

    Server::ProviderTrustPolicy untrusted;
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(valid, recipient, untrusted),
             "an invalidation from an untrusted home was accepted");

    const QXmppMessage zeroSequence = roundTrip(Server::ProviderXmppControl::invalidationMessage(
        Server::ProviderInvalidationNotice{notice.conversation, Seq{0}}, sender, recipient));
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 zeroSequence, recipient, trust),
             "sequence zero was accepted as a committed invalidation version");

    const auto withSeq = [&](const QString &seq) {
        QXmppMessage message = valid;
        auto element = message.extensions().get<QXmpp::Xml::Element>();
        if (element) {
            element->setAttribute(QStringLiteral("seq"), seq);
            message.extensions().clear();
            message.extensions().add(*element);
        }
        return roundTrip(message);
    };
    for (const QString &invalidSeq : {QStringLiteral("06"), QStringLiteral("+6"),
                                      QStringLiteral("9223372036854775808")}) {
        QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                     withSeq(invalidSeq), recipient, trust),
                 qPrintable(QStringLiteral("noncanonical or overflowing sequence was accepted: ")
                            + invalidSeq));
    }

    const QXmppMessage wrongHome = roundTrip(Server::ProviderXmppControl::invalidationMessage(
        Server::ProviderInvalidationNotice{
            ConversationId{QStringLiteral("11111111111111111111111111111111@beta.example")},
            Seq{6}},
        sender, recipient));
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 wrongHome, recipient, trust),
             "a sender invalidated a conversation outside its home domain");

    QXmppMessage withBody = valid;
    withBody.setBody(QStringLiteral("secret event data"));
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(withBody, recipient, trust),
             "an invalidation with a body was accepted");

    QXmppMessage extraAttribute = valid;
    auto element = extraAttribute.extensions().get<QXmpp::Xml::Element>();
    QVERIFY2(element.has_value(), "round-tripped invalidation element was absent");
    element->setAttribute(QStringLiteral("title"), QStringLiteral("leak"));
    extraAttribute.extensions().clear();
    extraAttribute.extensions().add(*element);
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 extraAttribute, recipient, trust),
             "an invalidation with an extra attribute was accepted");

    QXmppMessage withChild = valid;
    element = withChild.extensions().get<QXmpp::Xml::Element>();
    QVERIFY2(element.has_value(), "round-tripped invalidation element was absent for child check");
    element->addChild(QXmpp::Xml::Element(QStringLiteral("event"),
                                          QStringLiteral("urn:wave:protocol:1")));
    withChild.extensions().clear();
    withChild.extensions().add(*element);
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(withChild, recipient, trust),
             "an invalidation with child payload was accepted");

    QXmppMessage withExtension = valid;
    withExtension.extensions().add(QXmpp::Xml::Element(QStringLiteral("extra")));
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 withExtension, recipient, trust),
             "an invalidation with an additional message extension was accepted");

    QXmppMessage wrongType = valid;
    wrongType.setType(QXmppMessage::Chat);
    QVERIFY2(!Server::ProviderXmppControl::parseInvalidationMessage(
                 wrongType, recipient, trust),
             "an invalidation with the wrong stanza type was accepted");
}

void TestProviderXmpp::providerAccountAuthenticatesAndAdvertisesServiceDiscovery()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "could not create temporary XMPP TLS certificate directory");
    const QString certificatePath = directory.filePath(QStringLiteral("server.pem"));
    const QString keyPath = directory.filePath(QStringLiteral("server-key.pem"));
    QProcess openssl;
    openssl.start(QStringLiteral("openssl"),
                  {QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"),
                   QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
                   QStringLiteral("-keyout"), keyPath, QStringLiteral("-out"), certificatePath,
                   QStringLiteral("-days"), QStringLiteral("1"), QStringLiteral("-subj"),
                   QStringLiteral("/CN=alpha.example"), QStringLiteral("-addext"),
                   QStringLiteral("subjectAltName=DNS:alpha.example")});
    QVERIFY2(openssl.waitForStarted(), "could not start openssl to create the local test certificate");
    QVERIFY2(openssl.waitForFinished(15000), "openssl did not finish creating the local certificate");
    QVERIFY2(openssl.exitStatus() == QProcess::NormalExit && openssl.exitCode() == 0,
             qPrintable(QString::fromUtf8(openssl.readAllStandardError())));

    LocalPasswordChecker passwordChecker;
    QXmppServer server;
    QStringList xmppLog;
    QString providerFullJid;
    connect(&server, &QXmppServer::clientConnected, &server,
            [&providerFullJid](const QString &jid) {
                if (jid.startsWith(QStringLiteral("wave-provider@alpha.example/")))
                    providerFullJid = jid;
            });
    QXmppLogger *logger = QXmppLogger::getLogger();
    const QXmppLogger::LoggingType oldLoggingType = logger->loggingType();
    const QXmppLogger::MessageTypes oldMessageTypes = logger->messageTypes();
    const auto restoreLogger = qScopeGuard([logger, oldLoggingType, oldMessageTypes] {
        logger->setLoggingType(oldLoggingType);
        logger->setMessageTypes(oldMessageTypes);
    });
    logger->setLoggingType(QXmppLogger::SignalLogging);
    logger->setMessageTypes(QXmppLogger::AnyMessage);
    connect(&server, &QXmppLoggable::logMessage, &server,
            [&xmppLog](QXmppLogger::MessageType, const QString &message) {
                xmppLog.append(message);
            });
    server.setDomain(QStringLiteral("alpha.example"));
    server.setLocalCertificate(certificatePath);
    server.setPrivateKey(keyPath);
    server.setPasswordChecker(&passwordChecker);
    QVERIFY2(server.listenForClients(QHostAddress::LocalHost, 0),
             "the in-process XMPP server could not bind its ephemeral client port");
    const auto servers = server.findChildren<QTcpServer *>();
    QVERIFY2(!servers.isEmpty(), "QXmppServer did not expose its client listener");
    const quint16 port = servers.first()->serverPort();
    QVERIFY2(port != 0, "the in-process XMPP listener reported port 0");

    const auto certificates = QSslCertificate::fromPath(certificatePath);
    QVERIFY2(certificates.size() == 1, "could not read the generated XMPP CA certificate");
    Server::ProviderXmppControl provider(
        Host{QStringLiteral("alpha.example")}, QUrl(QStringLiteral("https://api.alpha.example/wave")),
        QStringLiteral("test-only-xmpp-password"), QStringLiteral("127.0.0.1"), port,
        certificates);
    QVERIFY2(!provider.configurationError(), "the in-process provider configuration was rejected");
    QString providerError;
    connect(&provider, &Server::ProviderXmppControl::connectionError, &provider,
            [&providerError](const QString &detail) { providerError = detail; });
    provider.start();
    QTRY_VERIFY_WITH_TIMEOUT(provider.isConnected() || !providerError.isEmpty(), 10000);
    QVERIFY2(provider.isConnected(),
             qPrintable(providerError + QLatin1Char('\n') + xmppLog.join(QLatin1Char('\n'))));
    QTRY_VERIFY_WITH_TIMEOUT(!providerFullJid.isEmpty(), 1000);

    QXmppClient consumer;
    connect(&consumer, &QXmppLoggable::logMessage, &consumer,
            [&xmppLog](QXmppLogger::MessageType, const QString &message) {
                xmppLog.append(message);
            });
    auto *discovery = consumer.findExtension<QXmppDiscoveryManager>();
    QVERIFY2(discovery != nullptr, "the consumer client did not install its discovery manager");
    QXmppConfiguration configuration;
    configuration.setJid(QStringLiteral("consumer@alpha.example"));
    configuration.setPassword(QStringLiteral("test-only-xmpp-password"));
    configuration.setHost(QStringLiteral("127.0.0.1"));
    configuration.setPort(port);
    configuration.setCaCertificates(certificates);
    configuration.setStreamSecurityMode(QXmppConfiguration::TLSRequired);
    configuration.setIgnoreSslErrors(false);
    configuration.setDisabledSaslMechanisms({});
    consumer.connectToServer(configuration);
    QTRY_VERIFY_WITH_TIMEOUT(consumer.isConnected(), 10000);

    std::optional<QXmppDiscoInfo> discoveredInfo;
    QString discoveryError;
    discovery->info(providerFullJid, {}, QXmppDiscoveryManager::CachePolicy::Strict)
        .then(&consumer, [&discoveredInfo, &discoveryError](auto result) {
            if (const auto *error = std::get_if<QXmppError>(&result)) {
                discoveryError = error->description;
                return;
            }
            discoveredInfo = std::get<QXmppDiscoInfo>(result);
        });
    QTest::qWait(5000);
    QVERIFY2(discoveredInfo.has_value(),
             qPrintable(discoveryError + QLatin1Char('\n') + xmppLog.join(QLatin1Char('\n'))));
    const auto discovered = Server::ProviderXmppControl::parseServiceDiscoInfo(
        provider.account(), *discoveredInfo);
    QVERIFY2(discovered.has_value(),
             "a second authenticated XMPP account could not discover the provider feature and endpoint");
    QCOMPARE(discovered->home.domain, QStringLiteral("alpha.example"));
    QCOMPARE(discovered->endpoint, QUrl(QStringLiteral("https://api.alpha.example/wave")));

    std::optional<QXmppMessage> receivedInvitation;
    connect(&consumer, &QXmppClient::messageReceived, &consumer,
            [&receivedInvitation](const QXmppMessage &message) {
                receivedInvitation = message;
            });
    bool invitationSendAccepted = false;
    QString invitationSendError;
    connect(&provider, &Server::ProviderXmppControl::invitationNoticeResult, &provider,
            [&invitationSendAccepted, &invitationSendError](const QString &, bool accepted,
                                                            const QString &error) {
                invitationSendAccepted = accepted;
                invitationSendError = error;
            });
    const Server::ProviderInvitationNotice notice{
        ConversationId{QStringLiteral("11111111111111111111111111111111@alpha.example")},
        Host{QStringLiteral("alpha.example")}, Actor{QStringLiteral("alice@alpha.example")},
        Actor{QStringLiteral("consumer@alpha.example")}};
    QVERIFY2(provider.sendCommittedInvitation(notice),
             "a connected provider refused a valid committed invitation notice");
    QTRY_VERIFY_WITH_TIMEOUT(invitationSendAccepted || !invitationSendError.isEmpty(), 5000);
    QVERIFY2(invitationSendAccepted, qPrintable(invitationSendError));
    QTRY_VERIFY_WITH_TIMEOUT(receivedInvitation.has_value(), 5000);
    Server::ProviderTrustPolicy invitationTrust;
    QVERIFY2(invitationTrust.trust(QStringLiteral("alpha.example")),
             "the test could not configure explicit invitation trust");
    const auto decodedInvitation = Server::ProviderXmppControl::parseInvitationMessage(
        *receivedInvitation, notice.invitee, invitationTrust);
    QVERIFY2(decodedInvitation.has_value(),
             "the authenticated XMPP recipient could not validate the delivered invitation");
    QCOMPARE(decodedInvitation->conversation, notice.conversation);

    consumer.disconnectFromServer();
    provider.stop();
}


QTEST_GUILESS_MAIN(TestProviderXmpp)
#include "tst_provider_xmpp.moc"
