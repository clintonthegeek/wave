// SPDX-License-Identifier: GPL-3.0-or-later
//
// waveserver — stage 2's host.
//
// T-201: the users, sessions and the registry, plus a command line so the thing can be
// **poked before it listens**, and `listen` is the process that does. The socket
// itself has lived in `SocketServer` since T-202; this file is the command line
// that starts it, which the stage-2 gate needs in order to be two real clients.

#include "wave/EventStore.h"
#include "wave/Schema.h"
#include "wave/LocalTransport.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/LocalStore.h"
#include "wave/server/ConversationRegistry.h"
#include "wave/server/SocketServer.h"
#include "wave/server/ProviderServiceServer.h"
#include "wave/server/ProviderReplicaSync.h"
#include "wave/server/UserStore.h"
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/collabtext/DurableIdentityAllocator.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QFile>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>

#include <cstdio>
#include <limits>
#include <memory>

namespace
{

/// The same two identities as the client, and the same reason: a dev server pointed at a
/// released installation's data directory would write a `user_version` the released build
/// has never heard of into the user's real credential file.
///
/// The name is `waveserver-dev` rather than `wave-dev`, because the two programs write
/// **different** files into their tree and there is no reason for them to share one.
QString componentName()
{
#ifdef WAVE_DEV_BUILD
    return QStringLiteral("waveserver-dev");
#else
    return QStringLiteral("waveserver");
#endif
}

QString dataDirectory()
{
    QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (qEnvironmentVariableIsSet("WAVE_SERVER_DATA")) {
        path = QString::fromLocal8Bit(qgetenv("WAVE_SERVER_DATA"));
    }
    QDir().mkpath(path);
    return path;
}

Wave::CollabTextAdapter::WriterIdentityFactory writerIdentityFactory(Wave::LocalStore &state)
{
    return [&state](const Wave::ConversationId &conversation,
                    const Wave::BlockId &block,
                    std::uint64_t epoch) -> CollabText::Crdt::SharedIdentityAllocator {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        auto identityResult = state.documentProducerIdentity(stream);
        const auto *identity = std::get_if<Wave::DocumentProducerIdentity>(&identityResult);
        if (!identity)
            return {};
        const QByteArray actorId = identity->actorId;
        const auto nextCounter = identity->nextCounter;
        auto reserve = [&state, stream](std::uint64_t count)
            -> Wave::CollabTextAdapter::DurableReserveResult {
            auto result = state.reserveDocumentProducer(stream, count);
            if (const auto *range = std::get_if<Wave::ProducerReservation>(&result))
                return Wave::CollabTextAdapter::DurableCounterRange{range->actorId,
                                                                    range->firstCounter,
                                                                    range->count};
            return Wave::CollabTextAdapter::DurableAllocatorFailure{
                std::get<Wave::Failed>(result).reason};
        };
        auto observe = [&state, stream, actorId](std::uint64_t counter) -> std::optional<QString> {
            if (const auto failure = state.observeDocumentProducerCounter(stream, actorId, counter))
                return failure->reason;
            return std::nullopt;
        };
        QString error;
        return Wave::CollabTextAdapter::DurableIdentityAllocator::create(
            actorId, nextCounter, std::move(reserve), std::move(observe), error);
    };
}

void usage(QTextStream &out)
{
    out << "waveserver — the stage 2 host (T-201)\n\n"
        << "  <no arguments>   open the stores and print the registry\n"
        << "  create-user <address> <display name>  (password from WAVE_ADMIN_PASSWORD)\n"
        << "  whoami <address> print the user row\n"
        << "  login <address>              (password from WAVE_PASSWORD)\n"
        << "  revoke <address>            revoke every session for a user\n"
        << "  listen [port]            plaintext loopback development listener\n"
        << "  serve [port]             TLS listener; configure WAVE_CLIENT_TLS_CERT/KEY\n\n"
        << "  version                  print build identity and schema readers\n\n"
        << "Data directory: $WAVE_SERVER_DATA, else the standard app data location.\n"
        << "Provider domain: $WAVE_HOST, else waves.local.\n"
        << "Provider federation: set WAVE_XMPP_PASSWORD and WAVE_PROVIDER_ENDPOINT.\n"
        << "  Provider HTTPS also requires WAVE_PROVIDER_TLS_CERT, WAVE_PROVIDER_TLS_KEY, and\n"
        << "  WAVE_PROVIDER_CLIENT_CA; optional WAVE_PROVIDER_SERVICE_PORT sets the advertised port.\n"
        << "  WAVE_TRUSTED_PROVIDERS is a comma-separated allowlist; default deny.\n"
        << "The canonical log is wave.db in that directory. Credentials are server.db, beside it.\n";
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(componentName());
    QCoreApplication::setOrganizationDomain(QByteArrayLiteral("wave.local"));

    QTextStream out(stdout);
    const QStringList arguments = QCoreApplication::arguments();

    if (arguments.contains(QStringLiteral("--help")) || arguments.contains(QStringLiteral("-h"))) {
        usage(out);
        return 0;
    }

    const QString verb = arguments.size() > 1 ? arguments.at(1) : QString();
    if (verb == QStringLiteral("version") || verb == QStringLiteral("--version")) {
        if (arguments.size() != 2) {
            usage(out);
            return 3;
        }
        QJsonObject schemas;
        schemas.insert(QStringLiteral("wave.db"), Wave::Schema::kWaveDbVersion);
        schemas.insert(QStringLiteral("server.db"), Wave::Server::UserStore::kServerDbVersion);
        schemas.insert(QStringLiteral("document-producers/local.db"), Wave::Schema::kLocalDbVersion);
        QJsonObject identity;
        identity.insert(QStringLiteral("application"), QStringLiteral("wave-server"));
        identity.insert(QStringLiteral("version"), QStringLiteral(WAVE_PROJECT_VERSION));
        identity.insert(QStringLiteral("build_id"), QStringLiteral(WAVE_BUILD_ID));
        identity.insert(QStringLiteral("source_commit"), QStringLiteral(WAVE_SOURCE_COMMIT));
        identity.insert(QStringLiteral("dirty"), WAVE_BUILD_DIRTY != 0);
        identity.insert(QStringLiteral("schemas"), schemas);
        out << QString::fromUtf8(QJsonDocument(identity).toJson(QJsonDocument::Compact)) << Qt::endl;
        return 0;
    }

    const QString path = dataDirectory();

    // The canonical log, opened with the same `EventStore` the client replays. The server
    // owns it from here: this is the process whose writes are canonical, and the client's
    // copy becomes a cache.
    Wave::EventStore store(QDir(path).filePath(QStringLiteral("wave.db")));
    store.setDocumentFactory([](const Wave::ConversationId &conversation) {
        return std::make_unique<Wave::CollabTextAdapter::CollabTextDocument>(conversation, 1);
    });
    const QString producerDirectory = QDir(path).filePath(QStringLiteral("document-producers"));
    QDir().mkpath(producerDirectory);
    Wave::LocalStore producerState(producerDirectory);
    if (const auto failure = producerState.open()) {
        out << "cannot open host document producer state: " << failure->reason << "\n";
        return 1;
    }
    const auto hostWriterIdentity = writerIdentityFactory(producerState);
    const Wave::CollabTextAdapter::LocalHistoryLoad loadHostHistory = [&producerState](
        const Wave::ConversationId &conversation, const Wave::BlockId &block, std::uint64_t epoch,
        QByteArray &snapshot, QString &error) {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        auto result = producerState.documentLocalHistory(stream);
        if (const auto *failure = std::get_if<Wave::Failed>(&result)) {
            error = failure->reason;
            return false;
        }
        snapshot = std::get<QByteArray>(result);
        return true;
    };
    const Wave::CollabTextAdapter::LocalHistorySave saveHostHistory = [&producerState](
        const Wave::ConversationId &conversation, const Wave::BlockId &block, std::uint64_t epoch,
        const QByteArray &snapshot, QString &error) {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        if (const auto failure = producerState.saveDocumentLocalHistory(stream, snapshot)) {
            error = failure->reason;
            return false;
        }
        return true;
    };
    store.setHostDocumentFactory([hostWriterIdentity, loadHostHistory, saveHostHistory](const Wave::ConversationId &conversation) {
        return std::make_unique<Wave::CollabTextAdapter::CollabTextDocument>(
            conversation, 1, hostWriterIdentity, loadHostHistory, saveHostHistory);
    });
    if (const auto failure = store.open()) {
        out << "cannot open the log: " << failure->reason << "\n";
        return 1;
    }

    // Users and sessions, in their own file. See `UserStore`'s header for why this is not
    // the same database and emphatically not `LocalStore`.
    Wave::Server::UserStore users(path);
    if (const auto failure = users.open()) {
        out << "cannot open server.db: " << failure->reason << "\n";
        return 2;
    }

    if (verb == QStringLiteral("create-user")) {
        if (arguments.size() != 4) {
            usage(out);
            return 3;
        }
        const QString password = qEnvironmentVariable("WAVE_ADMIN_PASSWORD");
        if (password.isEmpty()) {
            out << "no: set WAVE_ADMIN_PASSWORD (passwords are not accepted in arguments)\n";
            return 3;
        }
        const Wave::Actor address{arguments.at(2)};
        const auto outcome = users.createUser(address, arguments.at(3), password);
        if (!outcome.has_value()) {
            out << "no: " << users.lastError() << "\n";
            return 4;
        }
        if (*outcome == Wave::Server::UserCreation::AlreadyExists) {
            out << address.address << " already exists; not changed\n";
            return 0;
        }
        out << "created " << address.address << "\n";
        return 0;
    }

    if (verb == QStringLiteral("whoami")) {
        if (arguments.size() != 3) {
            usage(out);
            return 3;
        }
        const auto found = users.user(Wave::Actor{arguments.at(2)});
        if (!found.has_value()) {
            out << "no such user\n";
            return 5;
        }
        out << found->address.address << "  \"" << found->displayName << "\"  created "
            << found->createdAt << (found->disabled ? "  [disabled]" : "") << "\n";
        return 0;
    }

    if (verb == QStringLiteral("login")) {
        if (arguments.size() != 3) {
            usage(out);
            return 3;
        }
        const QString password = qEnvironmentVariable("WAVE_PASSWORD");
        if (password.isEmpty()) {
            out << "no: set WAVE_PASSWORD (passwords are not accepted in arguments)\n";
            return 3;
        }
        const auto session = users.login(Wave::Actor{arguments.at(2)}, password,
                                         std::chrono::hours(24));
        if (!session.has_value()) {
            // Deliberately uninformative, and the same reason §7.3's refusals carry no
            // detail: whether the account exists is not this program's to disclose.
            out << "refused\n";
            return 6;
        }
        out << "token (shown once): " << session->token.toHex() << "\nexpires: "
            << session->expiresAt << "\n";
        return 0;
    }

    if (verb == QStringLiteral("revoke")) {
        if (arguments.size() != 3) {
            usage(out);
            return 3;
        }
        out << "revoked " << users.revokeAllFor(Wave::Actor{arguments.at(2)}) << " session(s)\n";
        return 0;
    }

    if (verb == QStringLiteral("listen") || verb == QStringLiteral("serve")) {
        const bool secure = verb == QStringLiteral("serve");
        quint16 requested = secure ? static_cast<quint16>(8443) : 0;
        const QString configuredPort = secure ? qEnvironmentVariable("WAVE_CLIENT_PORT") : QString();
        if (!configuredPort.isEmpty() && arguments.size() == 2) {
            bool ok = false;
            const uint parsed = configuredPort.toUInt(&ok);
            if (!ok || parsed > std::numeric_limits<quint16>::max()) {
                out << "cannot serve: WAVE_CLIENT_PORT must be between 0 and 65535\n";
                return 7;
            }
            requested = static_cast<quint16>(parsed);
        } else if (arguments.size() == 3) {
            bool ok = false;
            requested = arguments.at(2).toUShort(&ok);
            if (!ok) {
                usage(out);
                return 3;
            }
        } else if (arguments.size() != 2) {
            usage(out);
            return 3;
        }

        // The host's writer. Its actor is overwritten per authenticated submit; the provider
        // identity is separate from the actor session, and the log stays this process's store.
        Wave::AttachmentBlobStore attachments(QDir(path).filePath(QStringLiteral("attachments")));
        if (const auto failure = attachments.open()) {
            out << "cannot open attachment store: " << failure->reason << "\n";
            return 1;
        }
        const auto referencedAttachments = store.referencedAttachmentDigests();
        if (!referencedAttachments) {
            out << "cannot verify attachment references before orphan collection\n";
            return 1;
        }
        QString collectionError;
        if (!attachments.collectOrphans(*referencedAttachments,
                                        QDateTime::currentMSecsSinceEpoch(),
                                        &collectionError)) {
            out << "cannot collect attachment orphans: " << collectionError << "\n";
            return 1;
        }
        Wave::LocalTransport transport(store);
        transport.setAttachmentBlobStore(&attachments);
        const QString homeDomain = qEnvironmentVariable("WAVE_HOST", QStringLiteral("waves.local"));
        Wave::Server::SocketServer sockets(store, users, transport, homeDomain);
        sockets.setAttachmentBlobStore(&attachments);
        std::unique_ptr<Wave::Server::ProviderXmppControl> providerXmpp;
        std::unique_ptr<Wave::Server::ProviderServiceServer> providerService;
        std::unique_ptr<Wave::Server::ProviderReplicaSync> replicaSync;
        const QString xmppPassword = qEnvironmentVariable("WAVE_XMPP_PASSWORD");
        if (!xmppPassword.isEmpty()) {
            const QString endpointText = qEnvironmentVariable("WAVE_PROVIDER_ENDPOINT");
            if (endpointText.isEmpty()) {
                out << "cannot listen: WAVE_PROVIDER_ENDPOINT is required when WAVE_XMPP_PASSWORD is set\n";
                return 7;
            }
            quint16 xmppPort = 0;
            if (qEnvironmentVariableIsSet("WAVE_XMPP_SERVER_PORT")) {
                bool ok = false;
                const uint parsed = qEnvironmentVariable("WAVE_XMPP_SERVER_PORT").toUInt(&ok);
                if (!ok || parsed == 0 || parsed > std::numeric_limits<quint16>::max()) {
                    out << "cannot listen: WAVE_XMPP_SERVER_PORT must be between 1 and 65535\n";
                    return 7;
                }
                xmppPort = static_cast<quint16>(parsed);
            }
            QUrl endpoint(endpointText);
            if (qEnvironmentVariableIsSet("WAVE_PROVIDER_SERVICE_PORT")) {
                bool endpointPortOk = false;
                const uint endpointPort = qEnvironmentVariable("WAVE_PROVIDER_SERVICE_PORT").toUInt(&endpointPortOk);
                if (!endpointPortOk || endpointPort == 0
                    || endpointPort > std::numeric_limits<quint16>::max()) {
                    out << "cannot listen: WAVE_PROVIDER_SERVICE_PORT must be between 1 and 65535\n";
                    return 7;
                }
                endpoint.setPort(static_cast<int>(endpointPort));
            }
            providerXmpp = std::make_unique<Wave::Server::ProviderXmppControl>(
                Wave::Host{homeDomain}, endpoint, xmppPassword,
                qEnvironmentVariable("WAVE_XMPP_SERVER_HOST"), xmppPort);
            if (const auto error = providerXmpp->configurationError()) {
                out << "cannot listen: XMPP provider configuration: " << *error << "\n";
                return 7;
            }
            const QString trusted = qEnvironmentVariable("WAVE_TRUSTED_PROVIDERS");
            for (const QString &domain : trusted.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                if (!providerXmpp->trustProvider(domain.trimmed())) {
                    out << "cannot listen: invalid trusted provider domain\n";
                    return 7;
                }
            }
            const QString certPath = qEnvironmentVariable("WAVE_PROVIDER_TLS_CERT");
            const QString keyPath = qEnvironmentVariable("WAVE_PROVIDER_TLS_KEY");
            const QString caPath = qEnvironmentVariable("WAVE_PROVIDER_CLIENT_CA");
            const QUrl endpointWithConfiguredPort(endpoint);
            if (certPath.isEmpty() || keyPath.isEmpty() || caPath.isEmpty()) {
                out << "cannot listen: WAVE_PROVIDER_TLS_CERT, WAVE_PROVIDER_TLS_KEY, and WAVE_PROVIDER_CLIENT_CA are required for provider service\n";
                return 7;
            }
            QFile keyFile(keyPath);
            if (!keyFile.open(QIODevice::ReadOnly)) {
                out << "cannot listen: cannot read provider TLS private key\n";
                return 7;
            }
            const QByteArray privateKeyBytes = keyFile.readAll();
            QSslKey serviceKey;
            for (const QSsl::KeyAlgorithm algorithm : {QSsl::Rsa, QSsl::Ec, QSsl::Dsa}) {
                serviceKey = QSslKey(privateKeyBytes, algorithm, QSsl::Pem, QSsl::PrivateKey);
                if (!serviceKey.isNull())
                    break;
            }
            const auto serviceCertificates = QSslCertificate::fromPath(certPath);
            const auto clientAuthorities = QSslCertificate::fromPath(caPath);
            if (serviceCertificates.size() != 1 || serviceKey.isNull() || clientAuthorities.isEmpty()) {
                out << "cannot listen: provider TLS certificate, key, or client CA is invalid\n";
                return 7;
            }
            bool servicePortOk = true;
            const uint configuredServicePort = qEnvironmentVariableIsSet("WAVE_PROVIDER_SERVICE_PORT")
                ? qEnvironmentVariable("WAVE_PROVIDER_SERVICE_PORT").toUInt(&servicePortOk)
                : static_cast<uint>(endpointWithConfiguredPort.port(443));
            if (!servicePortOk || configuredServicePort == 0
                || configuredServicePort > std::numeric_limits<quint16>::max()) {
                out << "cannot listen: provider service port must be between 1 and 65535\n";
                return 7;
            }
            providerService = std::make_unique<Wave::Server::ProviderServiceServer>(
                store, transport, Wave::Host{homeDomain}, providerXmpp->trustPolicy(), endpoint.path());
            providerService->setAttachmentBlobStore(&attachments);
            if (const auto failure = providerService->listen(
                    static_cast<quint16>(configuredServicePort), serviceCertificates.first(),
                    serviceKey, clientAuthorities)) {
                out << "cannot listen: provider service: " << failure->reason << "\n";
                return 7;
            }
            sockets.setProviderXmppControl(providerXmpp.get());
            replicaSync = std::make_unique<Wave::Server::ProviderReplicaSync>(
                Wave::Host{homeDomain}, store, *providerXmpp,
                serviceCertificates.first(), serviceKey, clientAuthorities);
            replicaSync->setAttachmentBlobStore(&attachments);
            sockets.setProviderReplicaSync(replicaSync.get());
            providerXmpp->start();
            replicaSync->start();
        }
        quint16 bound = 0;
        std::optional<Wave::Failed> listenFailure;
        if (secure) {
            const QString certPath = qEnvironmentVariable("WAVE_CLIENT_TLS_CERT");
            const QString keyPath = qEnvironmentVariable("WAVE_CLIENT_TLS_KEY");
            const QString bindText = qEnvironmentVariable("WAVE_CLIENT_BIND_ADDRESS", QStringLiteral("127.0.0.1"));
            QHostAddress bindAddress;
            QFile keyFile(keyPath);
            if (certPath.isEmpty() || keyPath.isEmpty()) {
                out << "cannot serve: WAVE_CLIENT_TLS_CERT and WAVE_CLIENT_TLS_KEY are required\n";
                return 7;
            }
            if (!bindAddress.setAddress(bindText)) {
                out << "cannot serve: WAVE_CLIENT_BIND_ADDRESS must be an IP address\n";
                return 7;
            }
            if (!QSslSocket::supportsSsl()) {
                out << "cannot serve: TLS is unavailable in this Qt build\n";
                return 7;
            }
            if (!keyFile.open(QIODevice::ReadOnly)) {
                out << "cannot serve: cannot read WAVE_CLIENT_TLS_KEY\n";
                return 7;
            }
            QSslKey privateKey;
            const QByteArray keyBytes = keyFile.readAll();
            for (const QSsl::KeyAlgorithm algorithm : {QSsl::Rsa, QSsl::Ec, QSsl::Dsa}) {
                privateKey = QSslKey(keyBytes, algorithm, QSsl::Pem, QSsl::PrivateKey);
                if (!privateKey.isNull()) break;
            }
            const auto certificates = QSslCertificate::fromPath(certPath);
            if (certificates.isEmpty() || privateKey.isNull()) {
                out << "cannot serve: WAVE_CLIENT_TLS_CERT or WAVE_CLIENT_TLS_KEY is invalid\n";
                return 7;
            }
            listenFailure = sockets.listenSecure(bindAddress, requested, certificates, privateKey, &bound);
        } else {
            listenFailure = sockets.listen(requested, &bound);
        }
        if (listenFailure) {
            out << "cannot " << (secure ? "serve: " : "listen: ") << listenFailure->reason << "\n";
            return 7;
        }
        // One line, flushed, before the loop: a driver reads the port and then leaves this
        // process running. Anything after it would be a conversation with nobody listening.
        out << "listening " << bound << "\n";
        out.flush();
        return QCoreApplication::exec();
    }

    if (!verb.isEmpty() && verb != QStringLiteral("status")) {
        usage(out);
        return 3;
    }

    // The default: what does this server hold?
    const Wave::Server::ConversationRegistry registry(store);
    const auto hosted = registry.all();
    out << "waveserver — log open, socket not listening (see `listen`)\n"
        << "data:     " << path << "\n"
        << "log:      " << store.path() << "\n"
        << "users:    " << users.path() << "\n"
        << "conversations held: " << hosted.size() << "\n";
    for (const Wave::Server::HostedConversation &conversation : hosted)
        out << "  " << conversation.id.value << "  committed seq " << conversation.committed.value
            << "\n";
    if (hosted.isEmpty())
        out << "  (none yet — a conversation appears here only once wave.db has a "
               "conversation.create in it)\n";
    return 0;
}
