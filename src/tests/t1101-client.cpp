// SPDX-License-Identifier: GPL-3.0-or-later
// Separate-process client used by scripts/t1101-smoke.py to exercise real WSS auth,
// conversation writes, history delivery and server restart without driving a widget.

#include "wave/ConversationWriter.h"
#include "wave/Operation.h"
#include "wave/WaveTransport.h"
#include "wave/wire/WebSocketTransport.h"

#include <QCoreApplication>
#include <QFile>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <optional>

namespace
{
constexpr auto kBody = "secure service persistence proof";

int fail(const QString &message)
{
    QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return 2;
}

std::optional<Wave::ConversationId> parseConversation(const QString &value)
{
    const Wave::ConversationId conversation{value};
    if (conversation.value.isEmpty())
        return std::nullopt;
    return conversation;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = QCoreApplication::arguments();
    QTextStream out(stdout);

    if (args.size() < 2 || (args.at(1) != QStringLiteral("create")
                            && args.at(1) != QStringLiteral("verify"))) {
        QTextStream(stderr) << "usage: t1101-client create <wss-url> <actor> <host> <invitee> <ca.pem>\n"
                               "   or: t1101-client verify <wss-url> <actor> <conversation-id> <frontier> <ca.pem>\n";
        return 64;
    }
    const bool create = args.at(1) == QStringLiteral("create");
    if (args.size() != 7)
        return fail(QStringLiteral("incorrect argument count"));

    const QString urlText = args.at(2);
    const Wave::Actor actor{args.at(3)};
    const QString password = qEnvironmentVariable("WAVE_PASSWORD");
    if (password.isEmpty())
        return fail(QStringLiteral("WAVE_PASSWORD is required"));

    const QString caPath = args.last();
    const auto authorities = QSslCertificate::fromPath(caPath);
    if (authorities.isEmpty())
        return fail(QStringLiteral("test CA file is missing or invalid"));
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    QList<QSslCertificate> roots = tls.caCertificates();
    roots.append(authorities);
    tls.setCaCertificates(roots);
    QSslConfiguration::setDefaultConfiguration(tls);

    const QUrl url(urlText);
    if (url.scheme() != QStringLiteral("wss") || url.host().isEmpty())
        return fail(QStringLiteral("the process client requires a wss:// URL"));

    Wave::Wire::WebSocketTransport transport(url);
    transport.setCredentials(actor, password);
    Wave::ConversationWriter writer(&transport);
    writer.setActor(actor);

    int result = 1;
    bool started = false;
    int operation = 0;
    std::optional<Wave::ConversationId> conversation;
    std::optional<Wave::Host> home;
    std::optional<Wave::Actor> invitee;
    bool receivedExpectedBody = false;
    qint64 observedFrontier = 0;
    qint64 expectedFrontier = 0;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &app, [&] {
        if (result != 0) {
            QTextStream(stderr) << "FAIL: timed out waiting for verified WSS operation\n";
            app.exit(3);
        }
    });
    timeout.start(20'000);

    if (create) {
        home.emplace(args.at(4));
        invitee.emplace(args.at(5));
        QObject::connect(&writer, &Wave::ConversationWriter::submissionFailed, &app,
                         [&](const Wave::ConversationId &, const QString &reason) {
            if (result != 0) {
                QTextStream(stderr) << "FAIL: service refused or failed a write: " << reason << Qt::endl;
                app.exit(4);
            }
        });
        QObject::connect(&writer, &Wave::ConversationWriter::submitted, &app,
                         [&](const Wave::ConversationId &submitted) {
            if (!conversation || submitted != *conversation)
                return;
            if (operation == 0) {
                operation = 1;
                if (!writer.addParticipant(*conversation, *invitee, Wave::Role::Participant)) {
                    QTextStream(stderr) << "FAIL: could not add the second disposable account\n";
                    app.exit(4);
                }
            } else if (operation == 1) {
                operation = 2;
                if (!writer.appendToRoot(*conversation, QString::fromLatin1(kBody))) {
                    QTextStream(stderr) << "FAIL: could not append persistence proof body\n";
                    app.exit(4);
                }
            } else {
                result = 0;
                out << "created " << conversation->value << " frontier 3" << Qt::endl;
                app.quit();
            }
        });
        QObject::connect(&transport, &Wave::WaveTransport::connectionStateChanged, &app,
                         [&](Wave::ConnectionState state) {
            if (state == Wave::ConnectionState::Online && !started) {
                started = true;
                conversation = writer.createConversation(*home, QStringLiteral("T-1101 WSS restart proof"));
                if (!conversation) {
                    QTextStream(stderr) << "FAIL: could not create the persistence proof conversation\n";
                    app.exit(4);
                }
            }
        });
    } else {
        bool frontierOk = false;
        expectedFrontier = args.at(5).toLongLong(&frontierOk);
        conversation = parseConversation(args.at(4));
        if (!conversation || !frontierOk || expectedFrontier == 0)
            return fail(QStringLiteral("invalid conversation id or frontier"));
        QObject::connect(&transport, &Wave::WaveTransport::operationsDelivered, &app,
                         [&](const Wave::ConversationId &delivered, Wave::Seq, Wave::Seq toSeq,
                             const QList<Wave::Event> &events, const Wave::HistoryHash &) {
            if (delivered != *conversation)
                return;
            if (toSeq.value > observedFrontier)
                observedFrontier = toSeq.value;
            for (const Wave::Event &event : events) {
                if (const auto *insert = std::get_if<Wave::InsertBlock>(&event.operation))
                    receivedExpectedBody |= insert->body == QString::fromLatin1(kBody);
            }
            if (observedFrontier >= expectedFrontier && receivedExpectedBody) {
                result = 0;
                out << "verified " << conversation->value << " frontier " << observedFrontier
                    << " actor " << actor.address << Qt::endl;
                app.quit();
            }
        });
        QObject::connect(&transport, &Wave::WaveTransport::connectionStateChanged, &app,
                         [&](Wave::ConnectionState state) {
            if (state == Wave::ConnectionState::Online && !started) {
                started = true;
                transport.subscribe(*conversation);
            }
        });
    }

    QObject::connect(&transport, &Wave::WaveTransport::connectionProblem, &app,
                     [&](Wave::ConnectionProblem problem) {
        if (result != 0) {
            QTextStream(stderr) << "FAIL: secure client connection problem "
                                << static_cast<int>(problem) << Qt::endl;
            app.exit(5);
        }
    });
    transport.connectToHost();
    const int eventLoopResult = app.exec();
    transport.disconnectFromHost();
    if (eventLoopResult != 0)
        return eventLoopResult;
    return result;
}
