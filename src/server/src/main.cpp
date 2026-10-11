// SPDX-License-Identifier: GPL-3.0-or-later
//
// waveserver — stage 2's host.
//
// T-201: the users, sessions and the registry, plus a command line so the thing can be
// **poked before it listens**, and `listen` is the process that does. The socket
// itself has lived in `SocketServer` since T-202; this file is the command line
// that starts it, which the stage-2 gate needs in order to be two real clients.

#include "wave/EventStore.h"
#include "wave/LocalTransport.h"
#include "wave/server/ConversationRegistry.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#ifdef WAVE_ENABLE_COLLABTEXT_ADAPTER
#include "wave/collabtext/CollabTextDocument.h"
#endif

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>

#include <cstdio>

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

void usage(QTextStream &out)
{
    out << "waveserver — the stage 2 host (T-201)\n\n"
        << "  <no arguments>   open the stores and print the registry\n"
        << "  create-user <address> <display name> <password>\n"
        << "  whoami <address> print the user row\n"
        << "  login <address> <password>   issue a session and print the token once\n"
        << "  revoke <address>            revoke every session for a user\n"
        << "  listen [port]            accept WebSocket clients on 127.0.0.1 (port 0 picks one)\n\n"
        << "Data directory: $WAVE_SERVER_DATA, else the standard app data location.\n"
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

    const QString path = dataDirectory();
    const QString verb = arguments.size() > 1 ? arguments.at(1) : QString();

    // The canonical log, opened with the same `EventStore` the client replays. The server
    // owns it from here: this is the process whose writes are canonical, and the client's
    // copy becomes a cache.
    Wave::EventStore store(QDir(path).filePath(QStringLiteral("wave.db")));
#ifdef WAVE_ENABLE_COLLABTEXT_ADAPTER
    store.setDocumentFactory([](const Wave::ConversationId &conversation) {
        return std::make_unique<Wave::CollabTextAdapter::CollabTextDocument>(conversation, 1);
    });
#endif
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
        if (arguments.size() != 5) {
            usage(out);
            return 3;
        }
        const Wave::Actor address{arguments.at(2)};
        const auto outcome = users.createUser(address, arguments.at(3), arguments.at(4));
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
        if (arguments.size() != 4) {
            usage(out);
            return 3;
        }
        const auto session = users.login(Wave::Actor{arguments.at(2)}, arguments.at(3),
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

    if (verb == QStringLiteral("listen")) {
        quint16 requested = 0;
        if (arguments.size() == 3) {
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

        // The host's writer. Its actor is overwritten per authenticated submit; a null actor
        // here is what `SocketServer`'s constructor sets, and it is correct for a process that
        // has no identity of its own. The log stays this process's `EventStore`.
        Wave::LocalTransport transport(store);
        Wave::Server::SocketServer sockets(store, users, transport);
        quint16 bound = 0;
        if (const auto failure = sockets.listen(requested, &bound)) {
            out << "cannot listen: " << failure->reason << "\n";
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
