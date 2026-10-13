// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QXmppPasswordChecker.h>
#include <QXmppServer.h>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QRegularExpression>
#include <QHash>
#include <memory>
// Local-only S2S relay adapted from the independent-provider acceptance fixture.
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
            if (relay && relay->server)
                relay->server->abort();
            if (relay && relay->server)
                relay->server->deleteLater();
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
        if (relay->connected) {
            relay->server->write(bytes);
            return;
        }
        relay->opening += bytes;
        if (relay->server)
            return;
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
        auto *server = new QTcpSocket(this);
        relay->server = server;
        connect(server, &QTcpSocket::connected, this, [relay] {
            relay->connected = true;
            relay->server->write(relay->opening);
            relay->opening.clear();
        });
        connect(server, &QTcpSocket::readyRead, this, [relay] {
            const QByteArray response = relay->server->readAll();
            relay->client->write(response);
        });
        connect(server, &QTcpSocket::errorOccurred, client, [client](QAbstractSocket::SocketError) {
            client->abort();
        });
        connect(server, &QTcpSocket::disconnected, relay->client,
                &QTcpSocket::disconnectFromHost);
        server->connectToHost(QHostAddress::LocalHost, port);
    }

    QHash<QString, quint16> m_ports;
    QHash<QTcpSocket *, std::shared_ptr<Relay>> m_relays;
};
}

