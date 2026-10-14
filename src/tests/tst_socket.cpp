// SPDX-License-Identifier: GPL-3.0-or-later
//
// T-202 part 2 — the socket, both ends, over a real localhost connection.
//
// This is the test that decides whether T-003's interface is right, because a second
// implementation is the only way to find out. Every assertion goes through `WaveTransport`'s
// signals; none of them reaches into the server or the codec to check that a frame arrived,
// because "the frame got there" is not the claim — "the seam's caller learned what it needed,
// through the seam, and could not learn anything else" is.
//
// **Connected with lambdas, not `QSignalSpy`.** None of these payload types is registered as a
// metatype, and there is no `Q_DECLARE_METATYPE` anywhere in the codebase — so a `QSignalSpy`
// would store nothing for `batchResolved` or `operationsDelivered` and every assertion below it
// would be about an empty list. Lambdas capture the real types. (The corollary, for later: those
// signals cannot cross a thread boundary until the types are registered. T-204's transport will
// need that, and adding the registrations is where it belongs.)

#include "wave/Canonical.h"
#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#include "wave/wire/WebSocketTransport.h"

#include <QAbstractSocket>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QProcess>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QTemporaryDir>
#include <QtTest>
#include <QWebSocket>
#include <QUuid>

using namespace Wave;

/// `QVERIFY2`'s reason is evaluated **even when the assertion passes** — it is a function
/// argument, not a lazily-printed message. So `qPrintable(failure->reason)` inside a
/// `QVERIFY2(!failure.has_value(), …)` dereferences an empty optional and aborts on the *passing*
/// path, which is the opposite of what the assertion looks like it does. This returns something
/// safe either way.
template <typename T>
static QString reasonOf(const std::optional<T> &failure)
{
    return failure.has_value() ? failure->reason : QStringLiteral("opened cleanly");
}

class TestSocket : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();

    void aClientThatLogsInComesOnline();
    void aConnectedClientReconnectsAfterTheHostRestarts();
    void protocolNegotiationSelectsV3AndRejectsV2OnlyOffers();
    void aWrongPasswordIsRefusedWithNothingToGoOn();
    void anUnreachableEndpointReportsAGenericProblem();
    void plaintextRemoteEndpointIsRefusedBeforeConnecting();
    void secureListenerRefusesMissingCertificateAndKey();
    void aFrameBeforeALoginIsRefused();
    void aSubscriptionToSomethingThisServerDoesNotHoldIsRefused();
    void aServerRefusesConversationsOwnedByAnotherProvider();
    void aRemoteInvitationRequiresCurrentProviderTrust();
    void twoClientsShareOneConversation();
    void aSubscribeDeliversWhatAlreadyHappened();
    void anOfflineSubmitIsAnsweredRatherThanDropped();
    void aQuotedHistoryHashThatDisagreesGetsAMismatch();
    void aSessionTokenReconnectsWithoutAPassword();
    void theLogIsTheCanonicalLogAndTheWireAgreesWithIt();
    void twoClientsEditingOneBlockProduceOneWinnerAndOneLoser();
    void twoClientsEditingDifferentBlocksBothSucceed();
    void aRevisionArrivesToTheClientThatLostTheEdit();
    void aNonMemberReceivesNothingForAConversationTheServerHolds();
    void aNonMemberRequestIsRefusedBeforeAnyHistory();
    void aReaderMayReadAndARemovedMemberMayNot();
    void aClientIsToldWhichConversationsItIsIn();
    void aSubscribeThatQuotesTheWrongHashIsNotBackfilled();
    void aDraftReachesAnotherReaderAndLeavesTheLogAlone();
    void aDepartingEditorWithdrawsThePreview();
    void aDraftFromSomeoneWhoMayNotReadIsRefused();
    void privateMembershipStaysScopedAcrossReconnectAndParentHistory();
    void authenticatedSearchReturnsOnlyReadableConversationContent();
    void trustedWssClientLogsInToTheSecureListener();

private:
    /// Spins the event loop until `predicate` holds or the deadline passes.
    ///
    /// **Waiting on the condition, never sleeping for a span.** `qWait(200)` for a localhost
    /// round trip is a bet about the machine, and a socket test makes that bet in the least
    /// controlled environment in the project. A test that fails only when the box is busy is a
    /// test that gets skipped rather than fixed.
    bool waitFor(std::function<bool()> predicate, int timeoutMs = 5000);

    /// Returns a writer bound to `m_transport` and `actor`.
    ///
    /// Held by pointer because `ConversationWriter` is a `QObject` and not copyable, and
    /// returning one by value does not compile — which is the type telling the truth about
    /// itself.
    ConversationWriter *writerFor(const Actor &actor);
    Wire::WebSocketTransport *loggedIn(const Actor &actor, const QString &password);

    /// The revision `block` is at in a list of events, read the way a client reads it: from
    /// its own view. `NoRevision` when the block is not in the list, which makes the caller's
    /// next assertion fail with a revision rather than with a silent zero.
    static Revision currentRevisionOf(const QList<Event> &events, const BlockId &block)
    {
        for (const Event &event : events) {
            if (event.type() != OperationType::ReplaceBody)
                continue;
            const ReplaceBody &edit = std::get<ReplaceBody>(event.operation);
            if (edit.block == block)
                return hostRevisionOf(edit.block, events);
        }
        return hostRevisionOf(block, events);
    }

    /// The revision a projection ends at for `block` given these events: `FirstRevision` plus
    /// one for each body replacement in the list.
    static Revision hostRevisionOf(const BlockId &block, const QList<Event> &events)
    {
        int replacements = 0;
        for (const Event &event : events) {
            if (event.type() == OperationType::ReplaceBody
                && std::get<ReplaceBody>(event.operation).block == block)
                ++replacements;
        }
        return Revision{replacements + 1};
    }

    QTemporaryDir m_dir;
    EventStore *m_store = nullptr;
    LocalStore *m_local = nullptr;
    LocalTransport *m_transport = nullptr;
    Server::UserStore *m_users = nullptr;
    Server::SocketServer *m_server = nullptr;
    Server::ProviderXmppControl *m_providerXmpp = nullptr;
    QList<Wire::WebSocketTransport *> m_transports;
    quint16 m_port = 0;
};

void TestSocket::initTestCase()
{
    QVERIFY(m_dir.isValid());
    m_store = new EventStore(m_dir.filePath(QStringLiteral("wave.db")));
    const auto storeFailure = m_store->open();
    QVERIFY2(!storeFailure.has_value(), qPrintable(reasonOf(storeFailure)));

    m_local = new LocalStore(m_dir.path());
    QVERIFY(!m_local->open().has_value());

    m_transport = new LocalTransport(*m_store);
    m_users = new Server::UserStore(m_dir.path());
    const auto usersFailure = m_users->open();
    QVERIFY2(!usersFailure.has_value(), qPrintable(reasonOf(usersFailure)));

    QVERIFY(m_users->createUser(Actor{QStringLiteral("clinton@waves.local")},
                                QStringLiteral("Clinton"), QStringLiteral("clinton-password"))
                .has_value());
    QVERIFY(m_users->createUser(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("Sam"),
                                QStringLiteral("sam-password"))
                .has_value());

    m_server = new Server::SocketServer(*m_store, *m_users, *m_transport);
    m_providerXmpp = new Server::ProviderXmppControl(
        Host{QStringLiteral("waves.local")}, QUrl(QStringLiteral("https://provider.example/wave")),
        QStringLiteral("test-only-secret"));
    m_server->setProviderXmppControl(m_providerXmpp);
    quint16 port = 0;
    const auto listenFailure = m_server->listen(0, &port);
    QVERIFY2(!listenFailure.has_value(), qPrintable(reasonOf(listenFailure)));
    m_port = port;
    QVERIFY2(m_port != 0, "the server was asked for an ephemeral port and reported port 0");
}

void TestSocket::cleanupTestCase()
{
    for (Wire::WebSocketTransport *transport : m_transports)
        delete transport;
    delete m_server;
    delete m_providerXmpp;
    delete m_users;
    delete m_transport;
    delete m_local;
    delete m_store;
}

bool TestSocket::waitFor(std::function<bool()> predicate, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}

ConversationWriter *TestSocket::writerFor(const Actor &actor)
{
    m_transport->setActor(actor);
    auto *writer = new ConversationWriter(m_transport);
    writer->setActor(actor);
    return writer;
}

Wire::WebSocketTransport *TestSocket::loggedIn(const Actor &actor, const QString &password)
{
    auto *transport = new Wire::WebSocketTransport(
        QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)), this);
    transport->setCredentials(actor, password);
    m_transports.append(transport);
    transport->connectToHost();
    return transport;
}

void TestSocket::aClientThatLogsInComesOnline()
{
    Wire::WebSocketTransport *transport =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));

    QVERIFY2(waitFor([&] { return transport->connectionState() == ConnectionState::Online; }),
             "a client with correct credentials never reached Online");
    QVERIFY(!transport->isOffline());
    QVERIFY2(transport->negotiatedProtocolVersion().has_value(),
             "the current client must send an explicit protocol offer");
    QCOMPARE(*transport->negotiatedProtocolVersion(), 3);
    QVERIFY2(!transport->token().isEmpty(),
             "the client is Online holding no token, so every reconnect would have to send the "
             "password again");
    // `isOffline` must agree with `connectionState`; here they do, by construction, and the
    // assertion is that nothing else can be introduced that makes them disagree.
    QCOMPARE(transport->isOffline(), transport->connectionState() != ConnectionState::Online);
}

void TestSocket::aConnectedClientReconnectsAfterTheHostRestarts()
{
    const Actor actor{QStringLiteral("sam@waves.local")};
    Wire::WebSocketTransport *reconnecting = loggedIn(actor, QStringLiteral("sam-password"));
    QVERIFY2(waitFor([&] { return reconnecting->connectionState() == ConnectionState::Online; }),
             "the reconnect test client did not establish its initial session");
    QVERIFY2(!reconnecting->token().isEmpty(), "the host did not issue a session token");
    reconnecting->setCredentials(actor, QString());

    // Other test transports are intentionally stopped so only this client
    // participates in the host restart below.
    for (Wire::WebSocketTransport *transport : m_transports) {
        if (transport != reconnecting)
            transport->disconnectFromHost();
    }
    QVERIFY2(waitFor([&] {
                 return std::all_of(m_transports.cbegin(), m_transports.cend(),
                                    [reconnecting](const auto *transport) {
                                        return transport == reconnecting || transport->isOffline();
                                    });
             }),
             "older socket fixtures did not stop before replacing their host");

    delete m_server;
    m_server = nullptr;
    QVERIFY2(waitFor([&] { return reconnecting->isOffline(); }),
             "destroying the host did not interrupt the established session");

    auto *replacement = new Server::SocketServer(*m_store, *m_users, *m_transport);
    replacement->setProviderXmppControl(m_providerXmpp);
    quint16 replacementPort = 0;
    const auto failure = replacement->listen(m_port, &replacementPort);
    if (failure) {
        delete replacement;
        QFAIL(qPrintable(QStringLiteral("the replacement host could not bind the original port: %1")
                             .arg(failure->reason)));
    }
    m_server = replacement;
    QCOMPARE(replacementPort, m_port);

    QVERIFY2(waitFor([&] { return reconnecting->connectionState() == ConnectionState::Online; }, 6000),
             "the transport did not reconnect with its retained session token after the host returned");
    QVERIFY2(!reconnecting->token().isEmpty(),
             "the automatically restored session did not retain a usable token");
}

void TestSocket::protocolNegotiationSelectsV3AndRejectsV2OnlyOffers()
{
    const Wire::Hello::Offer compatible{true, {3},
                                        {QStringLiteral("wdlt1"), QStringLiteral("wpos2")}};
    QWebSocket socket;
    QList<Wire::Frame> frames;
    connect(&socket, &QWebSocket::textMessageReceived, this,
            [&frames](const QString &message) {
                const auto frame = Wire::decode(message.toUtf8());
                if (frame.has_value())
                    frames.append(*frame);
            });
    socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return socket.state() == QAbstractSocket::ConnectedState; }),
             "the protocol negotiation socket never connected");

    const Wire::Hello hello{Actor{QStringLiteral("clinton@waves.local")},
                            QStringLiteral("clinton-password"), compatible};
    const auto helloBytes = Wire::encode(Wire::Frame{hello});
    QVERIFY2(helloBytes.has_value(), "a valid protocol offer did not encode");
    socket.sendTextMessage(QString::fromUtf8(*helloBytes));
    QVERIFY2(waitFor([&] {
                 return std::any_of(frames.cbegin(), frames.cend(), [](const Wire::Frame &frame) {
                     return std::holds_alternative<Wire::Welcome>(frame);
                 });
             }),
             "the server did not authenticate and negotiate the common protocol");
    const auto welcomeIt = std::find_if(frames.cbegin(), frames.cend(), [](const Wire::Frame &frame) {
        return std::holds_alternative<Wire::Welcome>(frame);
    });
    const auto &welcome = std::get<Wire::Welcome>(*welcomeIt);
    QVERIFY2(welcome.protocolVersion.has_value(),
             "an offered handshake must report its selected protocol version");
    QCOMPARE(*welcome.protocolVersion, 3);
    QCOMPARE(welcome.documentAdapter, std::optional<QString>(QStringLiteral("wdlt1")));
    const QByteArray token = welcome.token;
    socket.close();
    QVERIFY2(waitFor([&] { return socket.state() == QAbstractSocket::UnconnectedState; }),
             "the negotiated session socket did not close");

    QWebSocket retrySocket;
    QList<Wire::Frame> retryFrames;
    connect(&retrySocket, &QWebSocket::textMessageReceived, this,
            [&retryFrames](const QString &message) {
                const auto frame = Wire::decode(message.toUtf8());
                if (frame.has_value())
                    retryFrames.append(*frame);
            });
    retrySocket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return retrySocket.state() == QAbstractSocket::ConnectedState; }),
             "the incompatible-offer socket never connected");
    const Wire::Hello unsupported{Actor{QStringLiteral("clinton@waves.local")},
                                  QStringLiteral("clinton-password"),
                                  Wire::Hello::Offer{true, {2},
                                                     {QStringLiteral("wdlt1"), QStringLiteral("wpos2")}}};
    const auto unsupportedBytes = Wire::encode(Wire::Frame{unsupported});
    QVERIFY2(unsupportedBytes.has_value(), "a well-formed v2-only offer did not encode");
    retrySocket.sendTextMessage(QString::fromUtf8(*unsupportedBytes));
    QVERIFY2(waitFor([&] {
                 return std::any_of(retryFrames.cbegin(), retryFrames.cend(), [](const Wire::Frame &frame) {
                     return std::holds_alternative<Wire::UnsupportedVersionFrame>(frame);
                 });
             }),
             "the server accepted a version-2-only offer");
    const auto unsupportedIt = std::find_if(retryFrames.cbegin(), retryFrames.cend(),
                                            [](const Wire::Frame &frame) {
        return std::holds_alternative<Wire::UnsupportedVersionFrame>(frame);
    });
    QCOMPARE(std::get<Wire::UnsupportedVersionFrame>(*unsupportedIt).supportedProtocols,
             QList<int>({3}));
    QVERIFY2(std::none_of(retryFrames.cbegin(), retryFrames.cend(), [](const Wire::Frame &frame) {
                 return std::holds_alternative<Wire::Membership>(frame);
             }),
             "an incompatible handshake disclosed account membership");
    QVERIFY2(std::none_of(retryFrames.cbegin(), retryFrames.cend(), [](const Wire::Frame &frame) {
                 return std::holds_alternative<Wire::Events>(frame);
             }),
             "an incompatible handshake disclosed conversation content");

    retrySocket.close();
    QVERIFY2(waitFor([&] { return retrySocket.state() == QAbstractSocket::UnconnectedState; }),
             "the rejected capability socket did not close");

    QWebSocket authSocket;
    QList<Wire::Frame> authFrames;
    connect(&authSocket, &QWebSocket::textMessageReceived, this,
            [&authFrames](const QString &message) {
                const auto frame = Wire::decode(message.toUtf8());
                if (frame.has_value())
                    authFrames.append(*frame);
            });
    authSocket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return authSocket.state() == QAbstractSocket::ConnectedState; }),
             "the reconnect socket never connected");
    const Wire::Auth auth{token, compatible};
    const auto authBytes = Wire::encode(Wire::Frame{auth});
    QVERIFY2(authBytes.has_value(), "the reconnect protocol offer did not encode");
    authSocket.sendTextMessage(QString::fromUtf8(*authBytes));
    QVERIFY2(waitFor([&] {
                 return std::any_of(authFrames.cbegin(), authFrames.cend(), [](const Wire::Frame &frame) {
                     return std::holds_alternative<Wire::Welcome>(frame);
                 });
             }),
             "token reauthentication did not negotiate the repeated offer");
    const auto authWelcome = std::find_if(authFrames.cbegin(), authFrames.cend(),
                                          [](const Wire::Frame &frame) {
        return std::holds_alternative<Wire::Welcome>(frame);
    });
    QVERIFY2(std::get<Wire::Welcome>(*authWelcome).protocolVersion.has_value(),
             "reconnected offered session must report the selected protocol");
    QCOMPARE(*std::get<Wire::Welcome>(*authWelcome).protocolVersion, 3);
    QCOMPARE(std::get<Wire::Welcome>(*authWelcome).documentAdapter,
             std::optional<QString>(QStringLiteral("wdlt1")));
    authSocket.close();
}

void TestSocket::aWrongPasswordIsRefusedWithNothingToGoOn()
{
    auto *transport = new Wire::WebSocketTransport(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)), this);
    m_transports.append(transport);
    bool refusalReported = false;
    connect(transport, &WaveTransport::connectionProblem, this, [&](ConnectionProblem problem) {
        refusalReported = problem == ConnectionProblem::AuthenticationRejected;
    });
    transport->setCredentials(Actor{QStringLiteral("clinton@waves.local")},
                              QStringLiteral("not-the-password"));
    transport->connectToHost();
    QVERIFY2(waitFor([&] { return refusalReported; }),
             "the generic authentication refusal did not reach the transport seam");
    QVERIFY2(transport->isOffline(), "a refused login must not leave the client online");
    QVERIFY(transport->token().isEmpty());
}

void TestSocket::anUnreachableEndpointReportsAGenericProblem()
{
    auto *transport = new Wire::WebSocketTransport(QUrl(QStringLiteral("ws://127.0.0.1:1")), this);
    m_transports.append(transport);
    bool unavailable = false;
    connect(transport, &WaveTransport::connectionProblem, this, [&](ConnectionProblem problem) {
        unavailable = problem == ConnectionProblem::EndpointUnavailable;
    });
    transport->connectToHost();
    QVERIFY2(waitFor([&] { return unavailable; }),
             "a refused TCP connection must report a generic, user-safe endpoint problem");
    transport->disconnectFromHost(); // Stop its expected reconnect loop from affecting later cases.
}

void TestSocket::plaintextRemoteEndpointIsRefusedBeforeConnecting()
{
    Wire::WebSocketTransport transport(QUrl(QStringLiteral("ws://example.org:8080")));
    bool refused = false;
    QObject::connect(&transport, &WaveTransport::connectionProblem, &transport,
                     [&refused](ConnectionProblem problem) {
        refused = problem == ConnectionProblem::UnsupportedEndpoint;
    });
    transport.connectToHost();
    QVERIFY2(refused, "a non-loopback plaintext endpoint must be refused without network I/O");
    QCOMPARE(transport.connectionState(), ConnectionState::Offline);
}

void TestSocket::secureListenerRefusesMissingCertificateAndKey()
{
    quint16 bound = 0;
    const auto failure = m_server->listenSecure(QHostAddress::LocalHost, 0, {}, {}, &bound);
    QVERIFY2(failure.has_value(), "secure service startup must fail closed without TLS identity");
    QCOMPARE(failure->reason, QStringLiteral("TLS certificate and private key are required"));
    QCOMPARE(bound, quint16(0));
}

void TestSocket::trustedWssClientLogsInToTheSecureListener()
{
    const QString certPath = m_dir.filePath(QStringLiteral("wss-cert.pem"));
    const QString keyPath = m_dir.filePath(QStringLiteral("wss-key.pem"));
    QProcess openssl;
    openssl.start(QStringLiteral("openssl"),
                  {QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"),
                   QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
                   QStringLiteral("-keyout"), keyPath, QStringLiteral("-out"), certPath,
                   QStringLiteral("-days"), QStringLiteral("1"), QStringLiteral("-subj"),
                   QStringLiteral("/CN=localhost"), QStringLiteral("-addext"),
                   QStringLiteral("subjectAltName=DNS:localhost,IP:127.0.0.1")});
    QVERIFY2(openssl.waitForStarted(5000), "could not start openssl for a WSS test certificate");
    QVERIFY2(openssl.waitForFinished(15000), "openssl did not finish the WSS test certificate");
    QVERIFY2(openssl.exitStatus() == QProcess::NormalExit && openssl.exitCode() == 0,
             qPrintable(QString::fromUtf8(openssl.readAllStandardError())));

    const auto certs = QSslCertificate::fromPath(certPath);
    QVERIFY2(certs.size() == 1, "openssl must produce one leaf certificate for the test host");
    QFile keyFile(keyPath);
    QVERIFY2(keyFile.open(QIODevice::ReadOnly), "test private key must be readable");
    QSslKey key(keyFile.readAll(), QSsl::Rsa, QSsl::Pem, QSsl::PrivateKey);
    QVERIFY2(!key.isNull(), "openssl test key must parse as RSA PEM");

    const QSslConfiguration previous = QSslConfiguration::defaultConfiguration();
    QSslConfiguration trusted = previous;
    trusted.setCaCertificates(certs);
    quint16 securePort = 0;
    const auto failure = m_server->listenSecure(QHostAddress::LocalHost, 0, certs, key,
                                                 &securePort);
    QVERIFY2(!failure.has_value(), qPrintable(reasonOf(failure)));
    QVERIFY2(securePort != 0, "secure listener must report its ephemeral port");

    QSslConfiguration untrusted = previous;
    untrusted.setCaCertificates({});
    QSslConfiguration::setDefaultConfiguration(untrusted);
    auto *badClient = new Wire::WebSocketTransport(
        QUrl(QStringLiteral("wss://127.0.0.1:%1").arg(securePort)));
    m_transports.append(badClient);
    bool certificateRejected = false;
    QObject::connect(badClient, &WaveTransport::connectionProblem, badClient,
                     [&certificateRejected](ConnectionProblem problem) {
        certificateRejected = problem == ConnectionProblem::EndpointUnavailable;
    });
    badClient->connectToHost();
    QVERIFY2(waitFor([&certificateRejected] { return certificateRejected; }, 10000),
             "a certificate signed by an untrusted authority must not be accepted");

    QSslConfiguration::setDefaultConfiguration(trusted);
    auto *client = new Wire::WebSocketTransport(
        QUrl(QStringLiteral("wss://127.0.0.1:%1").arg(securePort)));
    client->setCredentials(Actor{QStringLiteral("clinton@waves.local")},
                           QStringLiteral("clinton-password"));
    m_transports.append(client);
    client->connectToHost();
    QVERIFY2(waitFor([client] { return client->connectionState() == ConnectionState::Online; },
                     10000), "client must verify the trusted host certificate and log in over WSS");
    client->disconnectFromHost();
    QSslConfiguration::setDefaultConfiguration(previous);
}

void TestSocket::aFrameBeforeALoginIsRefused()
{
    // A raw socket, so the client transport's own frame ordering cannot be what is under test.
    QWebSocket socket;
    socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return socket.state() == QAbstractSocket::ConnectedState; }),
             "the raw socket never connected");

    const ConversationId absent{QStringLiteral("%1@waves.local")
                                    .arg(QStringLiteral("a").rightJustified(32, QLatin1Char('0')))};
    socket.sendTextMessage(
        QString::fromUtf8(*Wire::encode(Wire::Subscribe{absent})));

    QVERIFY2(waitFor([&] { return socket.state() == QAbstractSocket::UnconnectedState; }),
             "a subscription from an unauthenticated peer was not answered with a refusal, so the "
             "server is reading frames before the envelope");
    QCOMPARE(socket.state(), QAbstractSocket::UnconnectedState);
}

void TestSocket::aSubscriptionToSomethingThisServerDoesNotHoldIsRefused()
{
    Wire::WebSocketTransport *transport =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY(waitFor([&] { return !transport->isOffline(); }));

    int refusals = 0;
    // The connection dies with `guard`. Connected to `this`, this lambda
    // outlives the function and the next refusal increments whatever now
    // occupies `refusals` on the stack.
    QObject guard;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&refusals](const QString &) { ++refusals; });

    const ConversationId absent{QStringLiteral("%1@waves.local")
                                    .arg(QStringLiteral("a").rightJustified(32, QLatin1Char('0')))};
    transport->subscribe(absent);

    // The refusal reaches the *peer* as a refusal and the client drops to Offline; that is how
    // §7.3's constant refusal is observable from this side. The detail appears only in the
    // server's own signal.
    QVERIFY2(waitFor([&] { return refusals >= 1; }),
             "subscribing to a conversation this server does not hold produced no refusal on the "
             "server, so the answer was silence");

    // Membership is a different test. This one is only "the id names nothing", and the
    // refusal it sees is the same frame a non-member gets for a conversation that exists.
    const auto wave = writerFor(Actor{QStringLiteral("clinton@waves.local")})
                          ->createConversation(Host{QStringLiteral("waves.local")},
                                               QStringLiteral("Not joined"));
    QVERIFY(wave.has_value());
}

void TestSocket::aServerRefusesConversationsOwnedByAnotherProvider()
{
    auto *client = loggedIn(Actor{QStringLiteral("clinton@waves.local")},
                            QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return !client->isOffline(); }),
             "the local actor did not authenticate before the authority check");

    const ConversationId foreign{QStringLiteral("%1@other.example")
                                     .arg(QStringLiteral("b").repeated(32))};
    int refusals = 0;
    QObject guard;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&refusals](const QString &) { ++refusals; });

    const Operation create = CreateConversation{foreign, Host{QStringLiteral("other.example")},
                                                  QStringLiteral("Must not exist"), std::nullopt};
    const QList<Operation> operations{create};
    const QString batchId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    client->submit(OperationBatch{foreign, batchId, operations});
    QVERIFY2(waitFor([&] { return refusals == 1; }),
             "a different provider accepted a create for a foreign home");
    QCOMPARE(m_store->conversationExists(foreign), std::optional<bool>{false});

    auto *reader = loggedIn(Actor{QStringLiteral("clinton@waves.local")},
                            QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return !reader->isOffline(); }),
             "the second local session did not authenticate before the history check");
    reader->requestOperations(foreign, NoSeq);
    QVERIFY2(waitFor([&] { return refusals == 2; }),
             "a different provider answered a history request for a foreign home");

    const auto local = writerFor(Actor{QStringLiteral("clinton@waves.local")})
                           ->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Local home"));
    QVERIFY2(local.has_value(), "could not seed a local conversation for the store-domain check");
    Server::SocketServer mismatched(*m_store, *m_users, *m_transport,
                                    QStringLiteral("other.example"));
    quint16 unusedPort = 0;
    const auto failure = mismatched.listen(0, &unusedPort);
    QVERIFY2(failure.has_value(),
             "a provider started with a store containing another provider's conversations");
}

void TestSocket::aRemoteInvitationRequiresCurrentProviderTrust()
{
    const Actor owner{QStringLiteral("clinton@waves.local")};
    const auto conversation = writerFor(owner)->createConversation(
        Host{QStringLiteral("waves.local")}, QStringLiteral("Provider trust gate"));
    QVERIFY2(conversation.has_value(), "cannot create the local conversation for the trust gate");

    int refusals = 0;
    QStringList refusalDetails;
    QObject guard;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&refusals, &refusalDetails](const QString &detail) {
                ++refusals;
                refusalDetails.append(detail);
            });

    auto *untrustedClient = loggedIn(owner, QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return !untrustedClient->isOffline(); }),
             "the owner did not authenticate before the untrusted add");
    const Actor bob{QStringLiteral("bob@beta.example")};
    untrustedClient->submit(OperationBatch{
        *conversation,
        QUuid::createUuid().toString(QUuid::WithoutBraces),
        {Operation{AddParticipant{bob, Role::Participant}}}});
    QVERIFY2(waitFor([&] { return refusals == 1; }),
             "an AddParticipant for an untrusted provider was not refused");
    QVERIFY2(!m_store->actorMayRead(*conversation, bob),
             "the refused remote invitation entered canonical membership");

    QVERIFY2(m_providerXmpp->trustProvider(QStringLiteral("beta.example")),
             "the explicit provider trust could not be recorded");
    QVERIFY2(m_providerXmpp->trustsProvider(QStringLiteral("beta.example")),
             "the explicit provider trust was not retained before the socket submission");
    auto *trustedClient = loggedIn(owner, QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return !trustedClient->isOffline(); }),
             "the owner did not reconnect before the trusted add");
    QList<OperationOutcome> applied;
    connect(m_transport, &WaveTransport::batchResolved, &guard,
            [&applied](const ConversationId &, const QString &,
                       const QList<OperationOutcome> &outcomes) { applied = outcomes; });
    trustedClient->submit(OperationBatch{
        *conversation,
        QUuid::createUuid().toString(QUuid::WithoutBraces),
        {Operation{AddParticipant{bob, Role::Participant}}}});
    QVERIFY2(waitFor([&] { return !applied.isEmpty() || refusals > 1; }),
             "the trusted provider invitation produced neither a resolution nor a refusal");
    QVERIFY2(!applied.isEmpty(),
             qPrintable(QStringLiteral("the trusted invitation was refused: %1")
                            .arg(refusalDetails.join(QStringLiteral("; ")))));
    QVERIFY2(std::holds_alternative<Applied>(applied.first()),
             "the explicitly trusted provider was not admitted by the home");
    QVERIFY2(m_store->actorMayRead(*conversation, bob),
             "a committed trusted invitation did not update canonical membership");

    QVERIFY2(m_providerXmpp->revokeProvider(QStringLiteral("beta.example")),
             "the provider trust entry could not be revoked");
    const Actor dave{QStringLiteral("dave@beta.example")};
    const auto otherConversation = writerFor(owner)->createConversation(
        Host{QStringLiteral("waves.local")}, QStringLiteral("Revoked provider gate"));
    QVERIFY(otherConversation.has_value());
    auto *afterRevoke = loggedIn(owner, QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return !afterRevoke->isOffline(); }),
             "the owner did not reconnect before the post-revocation add");
    afterRevoke->submit(OperationBatch{
        *otherConversation,
        QUuid::createUuid().toString(QUuid::WithoutBraces),
        {Operation{AddParticipant{dave, Role::Participant}}}});
    QVERIFY2(waitFor([&] { return refusals == 2; }),
             "a revoked provider remained eligible for a new invitation");
    QVERIFY2(!m_store->actorMayRead(*otherConversation, dave),
             "a post-revocation invitation entered canonical membership");
}

void TestSocket::twoClientsShareOneConversation()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Shared"));
    QVERIFY2(wave.has_value(), "cannot create a conversation, so nothing below is a real test");
    // Sam reads because he was added, not because the socket serves every authenticated
    // peer. Without this, T-206's check refuses the subscribe and the rest of the test
    // is measuring that refusal.
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")}, Role::Participant));

    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !clinton->isOffline() && !sam->isOffline(); }));

    QList<QList<Event>> samSaw;
    QList<Seq> samToSeq;
    connect(sam, &WaveTransport::operationsDelivered, this,
            [&samSaw, &samToSeq](const ConversationId &, Seq, Seq to, const QList<Event> &events,
                                 const HistoryHash &) {
                samSaw.append(events);
                samToSeq.append(to);
            });

    sam->subscribe(*wave);
    QVERIFY2(waitFor([&] { return !samSaw.isEmpty(); }),
             "the second client never received the conversation's existing events");
    const int before = samSaw.size();

    writer->appendToRoot(*wave, QStringLiteral("Written over the socket."));

    QVERIFY2(waitFor([&] { return samSaw.size() > before; }),
             "the second client never saw an append the first made, which is the entire claim of "
             "stage 2");

    // The event sam received is a real event: its id matches its own canonical bytes, and it is
    // the one the writer actually committed rather than something the server invented.
    const Event received = samSaw.last().first();
    QCOMPARE(Canonical::eventId(received), received.id);
    QVERIFY2(std::get<InsertBlock>(received.operation).body == QStringLiteral("Written over the socket."),
             "the delivered event does not carry the body the writer sent, so the socket is "
             "delivering something other than what was committed");
}

void TestSocket::aSubscribeDeliversWhatAlreadyHappened()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Backfill"));
    QVERIFY(wave.has_value());
    writer->appendToRoot(*wave, QStringLiteral("Written before anybody subscribed."));

    Wire::WebSocketTransport *transport =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY(waitFor([&] { return !transport->isOffline(); }));

    QList<Event> received;
    connect(transport, &WaveTransport::operationsDelivered, this,
            [&received](const ConversationId &, Seq, Seq, const QList<Event> &events,
                        const HistoryHash &) { received = events; });

    transport->subscribe(*wave);
    QVERIFY2(waitFor([&] { return !received.isEmpty(); }),
             "a subscriber received nothing for a conversation with history in it, so a client "
             "that subscribes and waits would show an empty wave until somebody else spoke");
    QCOMPARE(received.size(), 2);
}

void TestSocket::anOfflineSubmitIsAnsweredRatherThanDropped()
{
    Wire::WebSocketTransport *transport =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY(waitFor([&] { return !transport->isOffline(); }));

    QList<QList<OperationOutcome>> answers;
    connect(transport, &WaveTransport::batchResolved, this,
            [&answers](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
                answers.append(outcomes);
            });

    // Disconnected mid-life: `Offline` with a session that has gone.
    transport->disconnectFromHost();
    QVERIFY(waitFor([&] { return transport->isOffline(); }));

    InsertBlock insert;
    insert.block = BlockId{QStringLiteral("f").rightJustified(32, QLatin1Char('0'))};
    insert.parentThread = ThreadId{QStringLiteral("root")};
    insert.body = QStringLiteral("Typed into the void.");
    transport->submit(OperationBatch::create(
        ConversationId{QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("b").rightJustified(32, QLatin1Char('0')))},
        {Operation{insert}}));

    QVERIFY2(!answers.isEmpty(),
             "a batch submitted while offline produced no outcome at all, so the caller's "
             "optimistic block would sit on screen forever — §7.1 forbids this by name");
    QCOMPARE(answers.first().size(), 1);
    const auto *failed = std::get_if<Failed>(&answers.first().first());
    QVERIFY2(failed != nullptr,
             "an offline batch was answered with something other than Failed, so a client that "
             "treats a refusal as 'you may not' and a rejection as 'you were wrong' would be told "
             "the wrong thing");
    // `Failed`, not `Refused`: the batch was well-formed and may well be committed later, so the
    // client should keep the provisional application and retry (§7.3).
    QVERIFY(failed->retryMeaningful);
    QCOMPARE(transport->pendingSubmissions(), 0);
}

void TestSocket::aQuotedHistoryHashThatDisagreesGetsAMismatch()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Mismatch"));
    QVERIFY(wave.has_value());

    Wire::WebSocketTransport *transport =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return transport->connectionState() == ConnectionState::Online; }),
             "the client must finish authentication before the history-hash request is sent");

    int mismatches = 0;
    int deliveries = 0;
    connect(transport, &WaveTransport::historyMismatch, this,
            [&mismatches](const ConversationId &, Seq, const HistoryHash &, const HistoryHash &) {
                ++mismatches;
            });
    connect(transport, &WaveTransport::operationsDelivered, this,
            [&deliveries](const ConversationId &, Seq, Seq, const QList<Event> &, const HistoryHash &) {
                ++deliveries;
            });

    // A hash the client believes and the host does not. §9.1: the host answers with a mismatch
    // and delivers **nothing** — patching over a divergence is precisely what must not happen.
    transport->requestOperations(*wave, Seq{0},
                                 HistoryExpectation::verifyAgainst(HistoryHash{QByteArray(21, '\x5')}));

    QVERIFY2(waitFor([&] { return mismatches >= 1; }),
             "a wrong history hash got events instead of a mismatch, so the client and host can "
             "disagree about the past without either noticing");
    QCOMPARE(deliveries, 0);

    // And the right hash *is* accepted — which is what makes the negative above mean something.
    const auto served = m_store->historyHashAt(*wave, Seq{0});
    QVERIFY(served.has_value());
    transport->requestOperations(*wave, Seq{0}, HistoryExpectation::verifyAgainst(*served));
    QVERIFY2(waitFor([&] { return deliveries >= 1; }),
             "the host refused a history hash that is correct, so the check would pass over a "
             "permanently broken comparison");
}

void TestSocket::aSessionTokenReconnectsWithoutAPassword()
{
    Wire::WebSocketTransport *first =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !first->isOffline(); }));
    const QByteArray token = first->token();
    QVERIFY(!token.isEmpty());
    first->disconnectFromHost();
    QVERIFY(waitFor([&] { return first->isOffline(); }));

    // A fresh client with the token and **no password at all**. If the server demanded the
    // password here, the token would be pointless and a restart would re-prompt.
    auto *reconnected = new Wire::WebSocketTransport(
        QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)), this);
    m_transports.append(reconnected);
    reconnected->setCredentials(Actor{QStringLiteral("sam@waves.local")}, QString());
    reconnected->setToken(token);
    reconnected->connectToHost();

    QVERIFY2(waitFor([&] { return !reconnected->isOffline(); }),
             "a client with a valid token and no password could not get back in, so the token is "
             "not actually usable for a reconnect");

    // And a bad token does not.
    auto *bogus = new Wire::WebSocketTransport(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)),
                                               this);
    m_transports.append(bogus);
    bogus->setCredentials(Actor{QStringLiteral("sam@waves.local")}, QString());
    bogus->setToken(QByteArray(32, '\x7f'));
    bogus->connectToHost();

    // **Asserts it never goes Online, rather than waiting for it to be Offline.** The first
    // version waited for `isOffline()` — which is true at t=0, before a connection has even been
    // attempted — so it passed without the server ever seeing the bad token. An assertion that
    // is satisfied before the thing under test has happened is not an assertion.
    QVERIFY2(!waitFor([&] { return bogus->connectionState() == ConnectionState::Online; }, 1500),
             "a token nobody issued was accepted, so `auth` is not checking it");
    QVERIFY2(bogus->token().isEmpty(),
             "the refused token was kept, so every later connect replays a token the host has "
             "already rejected");
}

void TestSocket::theLogIsTheCanonicalLogAndTheWireAgreesWithIt()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Transcript"));
    QVERIFY(wave.has_value());
    writer->appendToRoot(*wave, QStringLiteral("One."));
    writer->appendToRoot(*wave, QStringLiteral("Two."));

    const QList<Event> events = m_store->eventsAfter(*wave, NoSeq);
    QCOMPARE(events.size(), 3);
    for (const Event &event : events) {
        QVERIFY2(Canonical::eventId(event) == event.id,
                 "an event in the log does not match its own canonical bytes, so the log and the "
                 "wire disagree about what was committed");
        QVERIFY2(event.seq.value > 0, "an event in the log has no sequence number");
        QVERIFY2(!event.historyHash.bytes().isEmpty(),
                 "an event in the log has no history hash, so §9.1's chain has a hole in it");
    }

    // And the server's answer for the same range is byte-identical to what is in the log —
    // delivered through the seam, so this is the claim that the wire is a *view* of the log
    // rather than a second history.
    Wire::WebSocketTransport *transport =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY(waitFor([&] { return !transport->isOffline(); }));

    QList<Event> delivered;
    connect(transport, &WaveTransport::operationsDelivered, this,
            [&delivered](const ConversationId &, Seq, Seq, const QList<Event> &events,
                         const HistoryHash &) {
                delivered = events;
            });
    transport->requestOperations(*wave, NoSeq);

    QVERIFY2(waitFor([&] { return !delivered.isEmpty(); }),
             "requesting the whole conversation delivered nothing");
    QCOMPARE(delivered.size(), events.size());
    for (int i = 0; i < events.size(); ++i) {
        const Event &overTheWire = delivered.at(i);
        const Event &inTheLog = events.at(i);
        // **Compared as canonical bytes, not with `Event::operator==`.** That operator is
        // `= default` on a struct holding a `std::variant` of operations that have no `==` of
        // their own, so it does not compile — the type is telling the truth about itself. And
        // the bytes are the better assertion anyway: if the two encodings agree then the wire is
        // a view of the log, and if they differ then something re-encoded an event in transit.
        QVERIFY2(Canonical::eventBytes(overTheWire) == Canonical::eventBytes(inTheLog),
                 qPrintable(QStringLiteral("event %1 delivered over the socket has different "
                                           "canonical bytes from the committed event")
                                .arg(inTheLog.seq.value)));
        QVERIFY2(overTheWire.id == inTheLog.id
                     && overTheWire.seq == inTheLog.seq
                     && overTheWire.historyHash.bytes() == inTheLog.historyHash.bytes(),
                 qPrintable(QStringLiteral("event %1 differs from the committed event in its id, "
                                           "sequence or history hash")
                                .arg(inTheLog.seq.value)));
    }
}

// ---------------------------------------------------------------------------
// Revisions over the socket (§4.6, T-203)
// ---------------------------------------------------------------------------

void TestSocket::twoClientsEditingOneBlockProduceOneWinnerAndOneLoser()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave =
        writer->createConversation(Host{QStringLiteral("waves.local")}, QStringLiteral("Conflict"));
    QVERIFY(wave.has_value());
    // The block id comes from `appendToRoot`, not from here. The first version invented one —
    // "000…d" — and every edit was then rejected `BlockMissing` for a block that never existed,
    // which reads exactly like "the server refuses edits" and was nothing of the kind.
    const auto created = writer->appendToRoot(*wave, QStringLiteral("Original."));
    QVERIFY2(created.has_value(), "cannot create the paragraph this test edits");
    const BlockId block = *created;

    // Sam must be a **member** before he edits, and the first version did not add him. He was
    // then refused — correctly, by `HostValidator::mayWriteBlocks` — and the test read that as
    // "the server refuses edits". The distinction matters: a refusal is §3.1 (the actor was not
    // permitted) and a rejection is a conflict about content the actor was already entitled to
    // see, and conflating them is exactly what §7.3 forbids.
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")},
                                   Role::Participant));

    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !clinton->isOffline() && !sam->isOffline(); }));

    QList<QList<OperationOutcome>> clintonSaw;
    QList<QList<OperationOutcome>> samSaw;
    connect(clinton, &WaveTransport::batchResolved, this,
            [&clintonSaw](const ConversationId &, const QString &, const QList<OperationOutcome> &o) {
                clintonSaw.append(o);
            });
    connect(sam, &WaveTransport::batchResolved, this,
            [&samSaw](const ConversationId &, const QString &, const QList<OperationOutcome> &o) {
                samSaw.append(o);
            });

    // Both read the conversation, so both hold revision 1 for the same block.
    QList<Event> clintonEvents;
    QList<Event> samEvents;
    connect(clinton, &WaveTransport::operationsDelivered, this,
            [&clintonEvents](const ConversationId &, Seq, Seq, const QList<Event> &e,
                             const HistoryHash &) { clintonEvents = e; });
    connect(sam, &WaveTransport::operationsDelivered, this,
            [&samEvents](const ConversationId &, Seq, Seq, const QList<Event> &e,
                         const HistoryHash &) { samEvents = e; });
    clinton->requestOperations(*wave, NoSeq);
    sam->requestOperations(*wave, NoSeq);
    QVERIFY(waitFor([&] { return !clintonEvents.isEmpty() && !samEvents.isEmpty(); }));

    const ReplaceBody clintonEdit{block, currentRevisionOf(clintonEvents, block),
                                  QStringLiteral("Clinton's version."), BodyFormat::textPlain()};
    const ReplaceBody samEdit{block, currentRevisionOf(samEvents, block),
                              QStringLiteral("Sam's version."), BodyFormat::textPlain()};
    QVERIFY2(clintonEdit.expectedRevision == samEdit.expectedRevision,
             "the two clients disagree about the current revision before either has submitted, so "
             "this test is not about a conflict at all");

    // Clinton first, then Sam with the revision he no longer holds.
    clinton->submit(OperationBatch::create(*wave, {Operation{clintonEdit}}));
    QVERIFY2(waitFor([&] { return !clintonSaw.isEmpty(); }), "clinton's batch was never answered");

    sam->submit(OperationBatch::create(*wave, {Operation{samEdit}}));
    QVERIFY2(waitFor([&] { return !samSaw.isEmpty(); }), "sam's batch was never answered");

    QVERIFY2(std::holds_alternative<Applied>(clintonSaw.first().first()),
             "the first edit was not applied, so there was no conflict to have");
    const auto *loser = std::get_if<Rejected>(&samSaw.first().first());
    QVERIFY2(loser != nullptr,
             "the second client editing a block the first had just edited was *told* it applied — "
             "so two clients overwrote each other and the loser was never told");
    QCOMPARE(loser->reason, Rejected::Reason::StaleRevision);

    // And the log holds exactly one of the two bodies, the winner's.
    const QList<Event> committed = m_store->eventsAfter(*wave, NoSeq);
    QString winner;
    for (const Event &event : committed) {
        if (event.type() == OperationType::ReplaceBody)
            winner = std::get<ReplaceBody>(event.operation).body;
    }
    QCOMPARE(winner, QStringLiteral("Clinton's version."));
}

void TestSocket::twoClientsEditingDifferentBlocksBothSucceed()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Parallel"));
    QVERIFY(wave.has_value());
    // Both ids from the writer, for the same reason as the test above.
    const auto first = writer->appendToRoot(*wave, QStringLiteral("one"));
    const auto second = writer->appendToRoot(*wave, QStringLiteral("two"));
    QVERIFY(first.has_value() && second.has_value());
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")},
                                   Role::Participant));
    const BlockId one = *first;
    const BlockId two = *second;

    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !clinton->isOffline() && !sam->isOffline(); }));

    QList<QList<OperationOutcome>> clintonSaw;
    QList<QList<OperationOutcome>> samSaw;
    connect(clinton, &WaveTransport::batchResolved, this,
            [&clintonSaw](const ConversationId &, const QString &, const QList<OperationOutcome> &o) {
                clintonSaw.append(o);
            });
    connect(sam, &WaveTransport::batchResolved, this,
            [&samSaw](const ConversationId &, const QString &, const QList<OperationOutcome> &o) {
                samSaw.append(o);
            });

    // Two people, two paragraphs, both at revision 1. **This must not be a conflict** — §1.1
    // makes `revision` a per-block counter "deliberately distinct from seq" precisely so that
    // simultaneous work on different paragraphs is simultaneous work and not a collision. A server
    // that serialised revisions per *conversation* would be rejecting legitimate work, and it is
    // the more tempting implementation by some distance.
    clinton->submit(OperationBatch::create(
        *wave, {Operation{ReplaceBody{one, Revision{1}, QStringLiteral("one, clinton"),
                                        BodyFormat::textPlain()}}}));
    sam->submit(OperationBatch::create(
        *wave, {Operation{ReplaceBody{two, Revision{1}, QStringLiteral("two, sam"),
                                        BodyFormat::textPlain()}}}));

    QVERIFY(waitFor([&] { return !clintonSaw.isEmpty() && !samSaw.isEmpty(); }));
    QVERIFY2(std::holds_alternative<Applied>(clintonSaw.first().first()),
             "clinton's edit to his own paragraph was rejected, so the conflict unit is not the "
             "block");
    QVERIFY2(std::holds_alternative<Applied>(samSaw.first().first()),
             "sam's edit to a different paragraph was rejected as stale, so two people cannot work "
             "at once on a conversation");
}

void TestSocket::aRevisionArrivesToTheClientThatLostTheEdit()
{
    // The mechanism T-205 will hang a conflict UI on: the loser is *told*, and the event that
    // carries the winning body is delivered to whoever subscribed. Without this the client that
    // lost would keep showing its own optimistic text until something else changed.
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Loser hears"));
    QVERIFY(wave.has_value());
    const auto created = writer->appendToRoot(*wave, QStringLiteral("Original."));
    QVERIFY(created.has_value());
    const BlockId block = *created;
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")},
                                   Role::Participant));

    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !sam->isOffline(); }));

    QList<Event> samEvents;
    QList<QList<OperationOutcome>> samSaw;
    connect(sam, &WaveTransport::operationsDelivered, this,
            [&samEvents](const ConversationId &, Seq, Seq, const QList<Event> &e,
                         const HistoryHash &) { samEvents = e; });
    connect(sam, &WaveTransport::batchResolved, this,
            [&samSaw](const ConversationId &, const QString &, const QList<OperationOutcome> &o) {
                samSaw.append(o);
            });
    sam->subscribe(*wave);
    QVERIFY(waitFor([&] { return !samEvents.isEmpty(); }));

    // Someone else writes first, through the writer, so nothing is "over the socket" but the log.
    writer->appendToRoot(*wave, QStringLiteral("Clinton edited."));
    writer->replaceBody(*wave, block, currentRevisionOf(samEvents, block),
                         QStringLiteral("Clinton edited."));

    // Sam now submits against the revision he remembers, and is refused.
    sam->submit(OperationBatch::create(
        *wave, {Operation{ReplaceBody{block, currentRevisionOf(samEvents, block),
                                    QStringLiteral("Sam's stale edit."), BodyFormat::textPlain()}}}));
    QVERIFY(waitFor([&] { return !samSaw.isEmpty(); }));
    const auto *loser = std::get_if<Rejected>(&samSaw.first().first());
    QVERIFY2(loser != nullptr,
             "a client whose revision went stale was told its edit applied, so the other person's "
             "text would be silently replaced");
    QCOMPARE(loser->reason, Rejected::Reason::StaleRevision);

    // And it has been told what the winning text is, through the subscription.
    QVERIFY2(waitFor([&] {
                 for (const Event &event : samEvents) {
                     if (event.type() == OperationType::ReplaceBody
                         && std::get<ReplaceBody>(event.operation).body
                                == QStringLiteral("Clinton edited."))
                         return true;
                 }
                 return false;
             }),
             "the client that lost the edit was never sent the edit that beat it, so it has a "
             "rejection and nothing to reload from — which is the state T-205 cannot present");
}

void TestSocket::aNonMemberReceivesNothingForAConversationTheServerHolds()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Private"));
    QVERIFY(wave.has_value());
    QVERIFY(writer->appendToRoot(*wave, QStringLiteral("a sentence sam must not receive")).has_value());
    QVERIFY2(!m_store->actorMayRead(*wave, Actor{QStringLiteral("sam@waves.local")}),
             "sam can read a conversation he was never added to, so the predicate T-206 asks is "
             "already wrong");

    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !sam->isOffline(); }));

    int refusals = 0;
    QList<Event> delivered;
    // The connection dies with `guard`. A lambda connected to `this` outlives the
    // function, and the next test's stack is where it writes.
    QObject guard;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&refusals](const QString &) { ++refusals; });
    connect(sam, &WaveTransport::operationsDelivered, &guard,
            [&delivered](const ConversationId &, Seq, Seq, const QList<Event> &events,
                         const HistoryHash &) { delivered += events; });

    sam->subscribe(*wave);

    QVERIFY2(waitFor([&] { return refusals >= 1; }),
             "subscribing to a conversation this server holds, as someone who is not in it, "
             "produced no refusal");
    QVERIFY2(delivered.isEmpty(),
             "a non-member was sent events, which is the disclosure T-206 exists to close");
    QVERIFY2(waitFor([&] { return sam->isOffline(); }),
             "the non-member's subscribe was refused on the server and the client stayed Online, "
             "so the refusal never reached the peer");
}

void TestSocket::aNonMemberRequestIsRefusedBeforeAnyHistory()
{
    // A request quotes a history hash. The mismatch answer carries the host's own hash,
    // which is how a non-member would learn the conversation exists and where its chain
    // stands. The membership check has to run first, and the answer has to be a refusal.
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Hashed"));
    QVERIFY(wave.has_value());
    QVERIFY(writer->appendToRoot(*wave, QStringLiteral("still not for sam")).has_value());
    QVERIFY2(!m_store->actorMayRead(*wave, Actor{QStringLiteral("sam@waves.local")}),
             "sam may read a conversation he was not added to; the request test cannot tell a "
             "socket leak from a predicate that already says yes");

    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !sam->isOffline(); }));

    int refusals = 0;
    int mismatches = 0;
    int deliveries = 0;
    QStringList refusalDetails;
    QStringList deliveredIds;
    QObject guard;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&refusals, &refusalDetails](const QString &detail) {
                ++refusals;
                refusalDetails.append(detail);
            });
    connect(sam, &WaveTransport::historyMismatch, &guard,
            [&mismatches](const ConversationId &, Seq, const HistoryHash &, const HistoryHash &) {
                ++mismatches;
            });
    connect(sam, &WaveTransport::operationsDelivered, &guard,
            [&deliveries, &deliveredIds](const ConversationId &id, Seq, Seq, const QList<Event> &events,
                                         const HistoryHash &) {
                ++deliveries;
                deliveredIds.append(QStringLiteral("%1 (%2 events)").arg(id.value).arg(events.size()));
            });

    sam->requestOperations(*wave, NoSeq,
                           HistoryExpectation::verifyAgainst(HistoryHash{QByteArray(21, '\x5')}));

    QVERIFY2(waitFor([&] { return refusals >= 1; }),
             "a non-member's history request produced no refusal");
    QCOMPARE(mismatches, 0);
    QVERIFY2(deliveries == 0,
             qPrintable(QStringLiteral("deliveries=%1 ids=%2 refusals=%3 details=%4")
                            .arg(deliveries)
                            .arg(deliveredIds.join(QStringLiteral("; ")),
                                 QString::number(refusals),
                                 refusalDetails.join(QStringLiteral("; ")))));
}

void TestSocket::aReaderMayReadAndARemovedMemberMayNot()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Readers"));
    QVERIFY(wave.has_value());
    QVERIFY(writer->appendToRoot(*wave, QStringLiteral("visible to a reader")).has_value());
    // §3.1: a reader may read and may not write. The write half is the validator's.
    // This is the read half, which the socket was not asking.
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")}, Role::Reader));
    QVERIFY(m_store->actorMayRead(*wave, Actor{QStringLiteral("sam@waves.local")}));

    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY(waitFor([&] { return !sam->isOffline() && !clinton->isOffline(); }));

    QList<Event> samEvents;
    QList<Event> clintonEvents;
    QObject guard;
    connect(sam, &WaveTransport::operationsDelivered, &guard,
            [&samEvents](const ConversationId &, Seq, Seq, const QList<Event> &events,
                         const HistoryHash &) { samEvents += events; });
    connect(clinton, &WaveTransport::operationsDelivered, &guard,
            [&clintonEvents](const ConversationId &, Seq, Seq, const QList<Event> &events,
                             const HistoryHash &) { clintonEvents += events; });

    sam->subscribe(*wave);
    clinton->subscribe(*wave);
    QVERIFY2(waitFor([&] {
                 const auto hasVisible = [](const QList<Event> &events) {
                     for (const Event &event : events) {
                         if (event.type() == OperationType::InsertBlock
                             && std::get<InsertBlock>(event.operation).body
                                    == QStringLiteral("visible to a reader"))
                             return true;
                     }
                     return false;
                 };
                 return hasVisible(samEvents) && hasVisible(clintonEvents);
             }),
             "a reader was not sent the conversation, so §3.1's read column is not what the "
             "socket enforces");

    QVERIFY(writer->removeParticipant(*wave, Actor{QStringLiteral("sam@waves.local")}));
    QVERIFY2(!m_store->actorMayRead(*wave, Actor{QStringLiteral("sam@waves.local")}),
             "sam can still read after he was removed");
    QVERIFY(writer->appendToRoot(*wave, QStringLiteral("after sam left")).has_value());

    // Clinton is still a member, so his delivery is the clock: once he has the new
    // sentence, the same append has had every chance to reach sam.
    QVERIFY2(waitFor([&] {
                 for (const Event &event : clintonEvents) {
                     if (event.type() == OperationType::InsertBlock
                         && std::get<InsertBlock>(event.operation).body
                                == QStringLiteral("after sam left"))
                         return true;
                 }
                 return false;
             }),
             "the member who stayed was not sent the append, so the wait cannot say whether sam "
             "was excluded");
    for (const Event &event : samEvents) {
        if (event.type() == OperationType::InsertBlock) {
            QVERIFY2(std::get<InsertBlock>(event.operation).body != QStringLiteral("after sam left"),
                     "a removed member was sent an event from after he left");
        }
    }

    int refusals = 0;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&refusals](const QString &) { ++refusals; });
    const int before = samEvents.size();
    sam->requestOperations(*wave, NoSeq);
    QVERIFY2(waitFor([&] { return refusals >= 1; }),
             "a removed member's later read produced no refusal");
    QCOMPARE(samEvents.size(), before);
}

void TestSocket::aClientIsToldWhichConversationsItIsIn()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Discoverable"));
    QVERIFY(wave.has_value());

    // Connected before `connectToHost`. The membership frame rides with the welcome,
    // and a lambda attached afterwards is listening to a session that already spoke.
    auto *sam = new Wire::WebSocketTransport(
        QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)), this);
    sam->setCredentials(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    m_transports.append(sam);

    QList<QList<ConversationId>> told;
    QObject guard;
    connect(sam, &WaveTransport::membershipAnnounced, &guard,
            [&told](const QList<ConversationId> &conversations) { told.append(conversations); });
    sam->connectToHost();

    QVERIFY2(waitFor([&] { return !told.isEmpty(); }),
             "a session was never told which conversations it is in, including the empty answer");
    QVERIFY2(!told.last().contains(*wave),
             "sam was told about a conversation he was never added to");

    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")},
                                   Role::Participant));
    QVERIFY2(waitFor([&] { return told.last().contains(*wave); }),
             "sam was added and the session he already had was not told");

    QVERIFY(writer->removeParticipant(*wave, Actor{QStringLiteral("sam@waves.local")}));
    QVERIFY2(waitFor([&] { return !told.last().contains(*wave); }),
             "sam was removed and his session was still told he may read it");
}

void TestSocket::aSubscribeThatQuotesTheWrongHashIsNotBackfilled()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                 QStringLiteral("Quoted"));
    QVERIFY(wave.has_value());
    QVERIFY(writer->appendToRoot(*wave, QStringLiteral("already there")).has_value());
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")},
                                   Role::Participant));

    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    QVERIFY(waitFor([&] { return !sam->isOffline() && !clinton->isOffline(); }));

    int mismatches = 0;
    QList<Event> samEvents;
    QList<Event> clintonEvents;
    QObject guard;
    connect(sam, &WaveTransport::historyMismatch, &guard,
            [&mismatches](const ConversationId &, Seq, const HistoryHash &, const HistoryHash &) {
                ++mismatches;
            });
    connect(sam, &WaveTransport::operationsDelivered, &guard,
            [&samEvents](const ConversationId &, Seq, Seq, const QList<Event> &events,
                         const HistoryHash &) { samEvents += events; });
    connect(clinton, &WaveTransport::operationsDelivered, &guard,
            [&clintonEvents](const ConversationId &, Seq, Seq, const QList<Event> &events,
                             const HistoryHash &) { clintonEvents += events; });

    sam->subscribe(*wave, NoSeq, HistoryExpectation::verifyAgainst(HistoryHash{QByteArray(21, '\x5')}));
    QVERIFY2(waitFor([&] { return mismatches >= 1; }),
             "a subscribe that quoted the wrong hash was not answered with a mismatch");
    QVERIFY2(samEvents.isEmpty(),
             "a subscribe that quoted the wrong hash was sent the backlog anyway");

    clinton->subscribe(*wave);
    QVERIFY(writer->appendToRoot(*wave, QStringLiteral("after the bad quote")).has_value());
    QVERIFY2(waitFor([&] {
                 for (const Event &event : clintonEvents) {
                     if (event.type() == OperationType::InsertBlock
                         && std::get<InsertBlock>(event.operation).body
                                == QStringLiteral("after the bad quote"))
                         return true;
                 }
                 return false;
             }),
             "the client that quoted a hash the host agrees with was not sent the next append, "
             "so the wait cannot say whether the forked quote stayed unsubscribed");
    QVERIFY2(samEvents.isEmpty(),
             "a subscribe the host rejected for a bad hash still received a later append");
}

void TestSocket::aDraftReachesAnotherReaderAndLeavesTheLogAlone()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Draft"));
    QVERIFY2(wave.has_value(), "cannot create a conversation, so a draft has nowhere to go");
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")}, Role::Participant));

    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !clinton->isOffline() && !sam->isOffline(); }));

    int deliveries = 0;
    int echoes = 0;
    int withdrawn = 0;
    QList<DraftPreview> seen;
    QList<Actor> authors;
    QObject guard;
    connect(sam, &WaveTransport::operationsDelivered, &guard,
            [&](const ConversationId &, Seq, Seq, const QList<Event> &, const HistoryHash &) {
                ++deliveries;
            });
    connect(sam, &WaveTransport::draftPreviewed, &guard,
            [&](const Actor &author, const DraftPreview &draft) {
                authors.append(author);
                seen.append(draft);
            });
    connect(sam, &WaveTransport::draftWithdrawn, &guard,
            [&](const Actor &, const ConversationId &, const BlockId &) { ++withdrawn; });
    connect(clinton, &WaveTransport::draftPreviewed, &guard,
            [&](const Actor &, const DraftPreview &) { ++echoes; });

    sam->subscribe(*wave);
    QVERIFY2(waitFor([&] { return deliveries >= 1; }),
             "subscribe did not deliver the conversation, so a draft has no subscriber to land on");
    const int afterBackfill = deliveries;
    const Seq seq = m_store->committedSeq(*wave);

    const BlockId block{QStringLiteral("00000000-0000-4000-8000-0000000000d1")};
    DraftPreview draft;
    draft.conversation = *wave;
    draft.block = block;
    draft.baseRevision = FirstRevision;
    draft.cursor = 1;
    draft.text = QStringLiteral("a");
    clinton->publishDraft(draft);
    draft.text = QStringLiteral("b");
    draft.cursor = 2;
    clinton->publishDraft(draft);
    draft.text = QStringLiteral("c");
    draft.cursor = 3;
    clinton->publishDraft(draft);

    QVERIFY2(waitFor([&] { return seen.size() >= 2; }, 2000),
             "the other reader did not see both the first preview and the coalesced latest");
    QCOMPARE(seen.size(), 2);
    QCOMPARE(seen.at(0).text, QStringLiteral("a"));
    QCOMPARE(seen.at(1).text, QStringLiteral("c"));
    QCOMPARE(seen.at(1).cursor, 3);
    QCOMPARE(seen.at(1).baseRevision, FirstRevision);
    QCOMPARE(authors.at(0).address, QStringLiteral("clinton@waves.local"));
    QCOMPARE(echoes, 0);
    QCOMPARE(deliveries, afterBackfill);
    QCOMPARE(m_store->committedSeq(*wave), seq);

    clinton->withdrawDraft(*wave, block);
    QVERIFY2(waitFor([&] { return withdrawn == 1; }),
             "withdrawing a preview the other reader had seen produced no withdraw");
    QCOMPARE(deliveries, afterBackfill);
    QCOMPARE(m_store->committedSeq(*wave), seq);
}

void TestSocket::aDepartingEditorWithdrawsThePreview()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Departing"));
    QVERIFY(wave.has_value());
    QVERIFY(writer->addParticipant(*wave, Actor{QStringLiteral("sam@waves.local")}, Role::Participant));

    Wire::WebSocketTransport *clinton =
        loggedIn(Actor{QStringLiteral("clinton@waves.local")}, QStringLiteral("clinton-password"));
    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !clinton->isOffline() && !sam->isOffline(); }));

    int deliveries = 0;
    int withdrawn = 0;
    int previews = 0;
    QObject guard;
    connect(sam, &WaveTransport::operationsDelivered, &guard,
            [&](const ConversationId &, Seq, Seq, const QList<Event> &, const HistoryHash &) {
                ++deliveries;
            });
    connect(sam, &WaveTransport::draftPreviewed, &guard,
            [&](const Actor &, const DraftPreview &) { ++previews; });
    connect(sam, &WaveTransport::draftWithdrawn, &guard,
            [&](const Actor &author, const ConversationId &, const BlockId &) {
                if (author.address == QStringLiteral("clinton@waves.local"))
                    ++withdrawn;
            });
    sam->subscribe(*wave);
    QVERIFY(waitFor([&] { return deliveries >= 1; }));
    const int afterBackfill = deliveries;
    const Seq seq = m_store->committedSeq(*wave);

    DraftPreview draft;
    draft.conversation = *wave;
    draft.block = BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000d2")};
    draft.baseRevision = FirstRevision;
    draft.text = QStringLiteral("still typing");
    draft.cursor = 4;
    clinton->publishDraft(draft);
    QVERIFY2(waitFor([&] { return previews == 1; }),
             "the other reader never saw the preview, so a later withdraw proves nothing");
    clinton->disconnectFromHost();
    QVERIFY2(waitFor([&] { return withdrawn == 1; }),
             "an editor who left did not take their preview with them");
    QCOMPARE(deliveries, afterBackfill);
    QCOMPARE(m_store->committedSeq(*wave), seq);
}

void TestSocket::aDraftFromSomeoneWhoMayNotReadIsRefused()
{
    ConversationWriter *writer = writerFor(Actor{QStringLiteral("clinton@waves.local")});
    const auto wave = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                QStringLiteral("Closed"));
    QVERIFY(wave.has_value());
    const Seq seq = m_store->committedSeq(*wave);

    Wire::WebSocketTransport *sam =
        loggedIn(Actor{QStringLiteral("sam@waves.local")}, QStringLiteral("sam-password"));
    QVERIFY(waitFor([&] { return !sam->isOffline(); }));

    int refusals = 0;
    QObject guard;
    connect(m_server, &Server::SocketServer::refusedFrame, &guard,
            [&](const QString &) { ++refusals; });

    DraftPreview draft;
    draft.conversation = *wave;
    draft.block = BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000d3")};
    draft.text = QStringLiteral("no");
    sam->publishDraft(draft);

    QVERIFY2(waitFor([&] { return refusals >= 1 && sam->isOffline(); }),
             "a preview from an actor who may not read was not refused");
    QCOMPARE(m_store->committedSeq(*wave), seq);
    QVERIFY(sam->token().isEmpty());
}

void TestSocket::privateMembershipStaysScopedAcrossReconnectAndParentHistory()
{
    const Actor alice{QStringLiteral("clinton@waves.local")};
    const Actor bob{QStringLiteral("sam@waves.local")};
    const Actor carol{QStringLiteral("carol@waves.local")};
    QVERIFY(m_users->createUser(carol, QStringLiteral("Carol"), QStringLiteral("carol-password"))
                .has_value());

    ConversationWriter *writer = writerFor(alice);
    const auto parent = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                   QStringLiteral("Shared parent"));
    QVERIFY2(parent.has_value(), "could not create the parent conversation");
    QVERIFY(writer->addParticipant(*parent, carol, Role::Participant));
    const auto anchorBlock = writer->appendToRoot(*parent, QStringLiteral("shared anchor"));
    QVERIFY2(anchorBlock.has_value(), "could not create the live parent anchor block");

    auto *aliceSocket = loggedIn(alice, QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return !aliceSocket->isOffline(); }, 10000),
             "Alice did not authenticate before creating the child");

    const ConversationId child{QStringLiteral("%1@waves.local")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')))};
    const CreateConversation create{child, Host{QStringLiteral("waves.local")},
                                    QStringLiteral("Private child"),
                                    ConversationAnchor{*parent, Anchor{*anchorBlock, Position::null()}}};
    QList<QList<OperationOutcome>> aliceAnswers;
    QObject guard;
    connect(aliceSocket, &WaveTransport::batchResolved, &guard,
            [&aliceAnswers](const ConversationId &, const QString &,
                            const QList<OperationOutcome> &outcomes) { aliceAnswers.append(outcomes); });
    const OperationBatch childBatch = OperationBatch::create(
        child, {Operation{create}, Operation{AddParticipant{bob, Role::Participant}}});
    aliceSocket->submit(childBatch);
    QVERIFY2(waitFor([&] { return !aliceAnswers.isEmpty(); }),
             "the host did not resolve the atomic child-create and invitation batch");
    QVERIFY2(!aliceAnswers.first().isEmpty()
                 && std::all_of(aliceAnswers.first().cbegin(), aliceAnswers.first().cend(),
                                [](const OperationOutcome &outcome) {
                                    return std::holds_alternative<Applied>(outcome);
                                }),
             "a valid anchored child and initial invite did not commit together");
    QVERIFY(m_store->actorMayRead(child, alice));
    QVERIFY(m_store->actorMayRead(child, bob));
    QVERIFY2(!m_store->actorMayRead(*parent, bob),
             "child membership incorrectly granted access to the parent log");
    QVERIFY2(!m_store->actorMayRead(child, carol),
             "parent membership incorrectly granted access to the child log");
    QVERIFY2(writer->appendToRoot(child, QStringLiteral("private child content")).has_value(),
             "could not add private content for the wire-disclosure assertion");

    // A malformed invitation is part of the same transaction: no child identity
    // or creator-only orphan may remain after any invitation fails.
    const ConversationId failedChild{QStringLiteral("%1@waves.local")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')))};
    const Actor malformed{QStringLiteral("not-an-address")};
    const CreateConversation failedCreate{
        failedChild, Host{QStringLiteral("waves.local")}, QStringLiteral("Must not exist"),
        ConversationAnchor{*parent, Anchor{*anchorBlock, Position::null()}}};
    const OperationBatch failedBatch = OperationBatch::create(
        failedChild, {Operation{failedCreate}, Operation{AddParticipant{malformed, Role::Participant}}});
    aliceAnswers.clear();
    aliceSocket->submit(failedBatch);
    QVERIFY2(waitFor([&] { return !aliceAnswers.isEmpty(); }),
             "the host did not resolve the invalid invitation batch");
    QVERIFY2(!m_store->actorMayRead(failedChild, alice)
                 && !m_store->conversations().contains(failedChild),
             "a failed invitation left a partially created child object");

    // Authenticate a raw Carol socket so the assertion inspects the actual
    // server frames, including membership and constant refusals.
    const Wire::Hello::Offer offer{true, {3},
                                   {QStringLiteral("wdlt1"), QStringLiteral("wpos2")}};
    QWebSocket carolSocket;
    QStringList receivedBytes;
    QList<Wire::Frame> receivedFrames;
    connect(&carolSocket, &QWebSocket::textMessageReceived, &guard,
            [&receivedBytes, &receivedFrames](const QString &message) {
                receivedBytes.append(message);
                const auto frame = Wire::decode(message.toUtf8());
                if (frame)
                    receivedFrames.append(*frame);
            });
    carolSocket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return carolSocket.state() == QAbstractSocket::ConnectedState; }),
             "Carol's raw WebSocket never connected");
    const Wire::Hello hello{carol, QStringLiteral("carol-password"), offer};
    const auto helloBytes = Wire::encode(Wire::Frame{hello});
    QVERIFY2(helloBytes.has_value(), "Carol's authentication frame did not encode");
    carolSocket.sendTextMessage(QString::fromUtf8(*helloBytes));
    QVERIFY2(waitFor([&] {
                 return std::any_of(receivedFrames.cbegin(), receivedFrames.cend(),
                                    [](const Wire::Frame &frame) {
                                        return std::holds_alternative<Wire::Membership>(frame);
                                    });
             }),
             "the server did not send Carol her membership frame");
    const auto membership = std::find_if(receivedFrames.cbegin(), receivedFrames.cend(),
                                         [](const Wire::Frame &frame) {
                                             return std::holds_alternative<Wire::Membership>(frame);
                                         });
    QCOMPARE(std::get<Wire::Membership>(*membership).conversations,
             QList<ConversationId>({*parent}));
    const auto welcome = std::find_if(receivedFrames.cbegin(), receivedFrames.cend(),
                                      [](const Wire::Frame &frame) {
                                          return std::holds_alternative<Wire::Welcome>(frame);
                                      });
    QVERIFY2(welcome != receivedFrames.cend(), "Carol's login did not return a session token");
    const QByteArray carolToken = std::get<Wire::Welcome>(*welcome).token;
    QVERIFY2(!carolToken.isEmpty(), "Carol's session token is empty, so reconnect cannot be tested");
    for (const QString &bytes : receivedBytes) {
        QVERIFY2(!bytes.contains(child.value),
                 "server-to-Carol wire bytes disclosed the child id before she guessed it");
        QVERIFY2(!bytes.contains(QStringLiteral("Private child")),
                 "server-to-Carol wire bytes disclosed the child's create content");
    }

    const auto sendAndExpectRefusal = [&](const Wire::Frame &frame, const QString &route) {
        const auto bytes = Wire::encode(frame);
        QVERIFY2(bytes.has_value(), qPrintable(route + QStringLiteral(" frame did not encode")));
        const auto previous = std::count_if(receivedFrames.cbegin(), receivedFrames.cend(),
                                            [](const Wire::Frame &received) {
                                                return std::holds_alternative<Wire::RefusalFrame>(received);
                                            });
        carolSocket.sendTextMessage(QString::fromUtf8(*bytes));
        QVERIFY2(waitFor([&] {
                     return std::count_if(receivedFrames.cbegin(), receivedFrames.cend(),
                                          [](const Wire::Frame &received) {
                                              return std::holds_alternative<Wire::RefusalFrame>(received);
                                          }) > previous;
                 }),
                 qPrintable(route + QStringLiteral(" did not receive a constant refusal")));
        const QString refusalBytes = receivedBytes.last();
        QCOMPARE(refusalBytes, QStringLiteral("{\"type\":\"refused\"}"));
        QVERIFY2(!refusalBytes.contains(child.value), "the refusal disclosed the guessed child id");
    };
    sendAndExpectRefusal(Wire::Request{child}, QStringLiteral("history request"));
    sendAndExpectRefusal(Wire::Subscribe{child}, QStringLiteral("subscription"));
    sendAndExpectRefusal(Wire::PublishDraft{DraftPreview{child, *anchorBlock, FirstRevision,
                                                          QStringLiteral("private draft"), 0}},
                         QStringLiteral("draft publication"));
    const OperationBatch guessedSubmit = OperationBatch::create(
        child, {Operation{RenameConversation{QStringLiteral("probe")}}});
    sendAndExpectRefusal(
        Wire::Submit{child, guessedSubmit.batchId, guessedSubmit.operations,
                     Canonical::batchContentHash(child, guessedSubmit.operations)},
        QStringLiteral("operation submission"));
    const OperationBatch duplicateCreate = OperationBatch::create(
        child, {Operation{CreateConversation{child, Host{QStringLiteral("waves.local")},
                                             QStringLiteral("probe"), std::nullopt}}});
    sendAndExpectRefusal(
        Wire::Submit{child, duplicateCreate.batchId, duplicateCreate.operations,
                     Canonical::batchContentHash(child, duplicateCreate.operations)},
        QStringLiteral("duplicate create submission"));
    carolSocket.close();
    QVERIFY2(waitFor([&] { return carolSocket.state() == QAbstractSocket::UnconnectedState; }),
             "Carol's initial socket did not close before reconnect");

    // A fresh socket authenticates with the retained session token. Membership
    // must still contain the parent only, and backfill/subscription may return
    // parent events but never the child's identifier or content.
    QWebSocket reconnectedCarol;
    QStringList reconnectBytes;
    QList<Wire::Frame> reconnectFrames;
    connect(&reconnectedCarol, &QWebSocket::textMessageReceived, &guard,
            [&reconnectBytes, &reconnectFrames](const QString &message) {
                reconnectBytes.append(message);
                const auto frame = Wire::decode(message.toUtf8());
                if (frame)
                    reconnectFrames.append(*frame);
            });
    reconnectedCarol.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return reconnectedCarol.state() == QAbstractSocket::ConnectedState; }),
             "Carol's replacement WebSocket did not connect");
    const auto authBytes = Wire::encode(Wire::Frame{Wire::Auth{carolToken, offer}});
    QVERIFY2(authBytes.has_value(), "Carol's token-auth frame did not encode");
    reconnectedCarol.sendTextMessage(QString::fromUtf8(*authBytes));
    QVERIFY2(waitFor([&] {
                 return std::any_of(reconnectFrames.cbegin(), reconnectFrames.cend(),
                                    [](const Wire::Frame &frame) {
                                        return std::holds_alternative<Wire::Membership>(frame);
                                    });
             }),
             "Carol did not receive current membership after token reconnect");
    const auto reconnectMembership = std::find_if(
        reconnectFrames.cbegin(), reconnectFrames.cend(), [](const Wire::Frame &frame) {
            return std::holds_alternative<Wire::Membership>(frame);
        });
    QCOMPARE(std::get<Wire::Membership>(*reconnectMembership).conversations,
             QList<ConversationId>({*parent}));

    const auto requestParent = [&](bool subscribe) {
        const qsizetype previous = reconnectFrames.size();
        const Wire::Frame request = subscribe
            ? Wire::Frame{Wire::Subscribe{*parent, NoSeq, HistoryExpectation{}}}
            : Wire::Frame{Wire::Request{*parent, NoSeq, HistoryExpectation{}}};
        const auto bytes = Wire::encode(request);
        QVERIFY2(bytes.has_value(), "Carol's parent history request did not encode");
        reconnectedCarol.sendTextMessage(QString::fromUtf8(*bytes));
        QVERIFY2(waitFor([&] {
                     return std::any_of(reconnectFrames.cbegin() + previous, reconnectFrames.cend(),
                                        [&parent](const Wire::Frame &frame) {
                                            const auto *events = std::get_if<Wire::Events>(&frame);
                                            return events && events->conversation == *parent;
                                        });
                 }),
                 subscribe ? "Carol's parent subscription did not backfill the shared parent"
                           : "Carol's parent history request did not return shared parent events");
    };
    requestParent(false);
    requestParent(true);

    for (const QString &bytes : reconnectBytes) {
        QVERIFY2(!bytes.contains(child.value),
                 "reconnect/backfill wire bytes disclosed the child identifier to Carol");
        QVERIFY2(!bytes.contains(QStringLiteral("Private child")),
                 "reconnect/backfill wire bytes disclosed the child's title to Carol");
        QVERIFY2(!bytes.contains(QStringLiteral("private child content")),
                 "reconnect/backfill wire bytes disclosed the child's body to Carol");
    }

    const qsizetype refusalsBeforeReconnectProbe = std::count_if(
        reconnectFrames.cbegin(), reconnectFrames.cend(), [](const Wire::Frame &frame) {
            return std::holds_alternative<Wire::RefusalFrame>(frame);
        });
    const auto guessedHistory = Wire::encode(Wire::Frame{Wire::Request{child}});
    QVERIFY2(guessedHistory.has_value(), "Carol's guessed child request did not encode");
    reconnectedCarol.sendTextMessage(QString::fromUtf8(*guessedHistory));
    QVERIFY2(waitFor([&] {
                 return std::count_if(reconnectFrames.cbegin(), reconnectFrames.cend(),
                                      [](const Wire::Frame &frame) {
                                          return std::holds_alternative<Wire::RefusalFrame>(frame);
                                      }) > refusalsBeforeReconnectProbe;
             }),
             "the reconnected parent-only session did not refuse a guessed child history request");
    QCOMPARE(reconnectBytes.last(), QStringLiteral("{\"type\":\"refused\"}"));
    reconnectedCarol.close();

    // The reverse divergence is enforced by the same host boundary: Bob is a
    // child member, but his authenticated membership and history never include
    // the parent. The child event gives Bob the anchor id; that is not a parent
    // read grant.
    QWebSocket bobSocket;
    QStringList bobBytes;
    QList<Wire::Frame> bobFrames;
    connect(&bobSocket, &QWebSocket::textMessageReceived, &guard,
            [&bobBytes, &bobFrames](const QString &message) {
                bobBytes.append(message);
                const auto frame = Wire::decode(message.toUtf8());
                if (frame)
                    bobFrames.append(*frame);
            });
    bobSocket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(m_port)));
    QVERIFY2(waitFor([&] { return bobSocket.state() == QAbstractSocket::ConnectedState; }),
             "Bob's child-only WebSocket did not connect");
    const auto bobHelloBytes = Wire::encode(Wire::Frame{Wire::Hello{bob, QStringLiteral("sam-password"), offer}});
    QVERIFY2(bobHelloBytes.has_value(), "Bob's child-only login frame did not encode");
    bobSocket.sendTextMessage(QString::fromUtf8(*bobHelloBytes));
    QVERIFY2(waitFor([&] {
                 return std::any_of(bobFrames.cbegin(), bobFrames.cend(), [](const Wire::Frame &frame) {
                     return std::holds_alternative<Wire::Membership>(frame);
                 });
             }),
             "Bob did not receive his child membership frame");
    const auto bobMembership = std::find_if(bobFrames.cbegin(), bobFrames.cend(),
                                            [](const Wire::Frame &frame) {
                                                return std::holds_alternative<Wire::Membership>(frame);
                                            });
    const QList<ConversationId> bobMembershipIds =
        std::get<Wire::Membership>(*bobMembership).conversations;
    QVERIFY2(bobMembershipIds.contains(child),
             "Bob did not receive the private child in his membership");
    QVERIFY2(!bobMembershipIds.contains(*parent),
             "Bob's child membership also disclosed the parent id");
    const auto parentProbe = Wire::encode(Wire::Frame{Wire::Request{*parent}});
    QVERIFY2(parentProbe.has_value(), "Bob's parent-history probe did not encode");
    bobSocket.sendTextMessage(QString::fromUtf8(*parentProbe));
    QVERIFY2(waitFor([&] {
                 return std::any_of(bobFrames.cbegin(), bobFrames.cend(), [](const Wire::Frame &frame) {
                     return std::holds_alternative<Wire::RefusalFrame>(frame);
                 });
             }),
             "the child-only session was not refused when it requested parent history");
    QCOMPARE(bobBytes.last(), QStringLiteral("{\"type\":\"refused\"}"));
    for (const QString &bytes : bobBytes) {
        QVERIFY2(!bytes.contains(QStringLiteral("Shared parent")),
                 "the parent-only title was disclosed to the child-only member");
        QVERIFY2(!bytes.contains(QStringLiteral("shared anchor")),
                 "the parent anchor content was disclosed to the child-only member");
    }
    bobSocket.close();
}

void TestSocket::authenticatedSearchReturnsOnlyReadableConversationContent()
{
    const Actor owner{QStringLiteral("clinton@waves.local")};
    ConversationWriter *writer = writerFor(owner);
    const auto conversation = writer->createConversation(Host{QStringLiteral("waves.local")},
                                                         QStringLiteral("Searchable title"));
    QVERIFY2(conversation.has_value(), "could not create a conversation for the search request");
    const auto block = writer->appendToRoot(*conversation, QStringLiteral("quartz lantern"));
    QVERIFY2(block.has_value(), "could not append searchable body text");

    Wire::WebSocketTransport *client = loggedIn(owner, QStringLiteral("clinton-password"));
    QVERIFY2(waitFor([&] { return client->connectionState() == ConnectionState::Online; }),
             "the authenticated search client did not establish its session");
    std::optional<SearchPage> page;
    QString error;
    client->search(SearchRequest{QStringLiteral("quartz lantern"), SearchScope::Current, 10, {}},
        [&page, &error](std::optional<SearchPage> result, QString reason) {
            page = std::move(result);
            error = std::move(reason);
        });
    QVERIFY2(waitFor([&] { return page.has_value() || !error.isEmpty(); }),
             "the search request did not receive a correlated response");
    QVERIFY2(page.has_value(), qPrintable(QStringLiteral("search failed: %1").arg(error)));
    QCOMPARE(page->results.size(), 1);
    QCOMPARE(page->results.first().conversation, *conversation);
    QCOMPARE(page->results.first().block, block);
    QCOMPARE(page->results.first().snippet, QStringLiteral("quartz lantern"));

    const Actor outsider{QStringLiteral("sam@waves.local")};
    Wire::WebSocketTransport *reader = loggedIn(outsider, QStringLiteral("sam-password"));
    QVERIFY2(waitFor([&] { return reader->connectionState() == ConnectionState::Online; }),
             "the non-member search client did not authenticate");
    std::optional<SearchPage> hiddenPage;
    QString hiddenError;
    reader->search(SearchRequest{QStringLiteral("quartz lantern"), SearchScope::Both, 10, {}},
        [&hiddenPage, &hiddenError](std::optional<SearchPage> result, QString reason) {
            hiddenPage = std::move(result);
            hiddenError = std::move(reason);
        });
    QVERIFY2(waitFor([&] { return hiddenPage.has_value() || !hiddenError.isEmpty(); }),
             "the non-member search request did not receive a response");
    QVERIFY2(hiddenPage.has_value(), qPrintable(QStringLiteral("search failed: %1").arg(hiddenError)));
    QVERIFY2(hiddenPage->results.isEmpty() && !hiddenPage->nextCursor,
             "a non-member search leaked a result or a continuation cursor");
}

QTEST_MAIN(TestSocket)
#include "tst_socket.moc"
