// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderServiceServer.h"

#include "wave/Canonical.h"
#include "wave/Types.h"
#include "wave/wire/Frames.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>
#include <QScopeGuard>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <algorithm>

namespace Wave::Server {
namespace {
class TlsTcpServer final : public QTcpServer {
public:
  using QTcpServer::QTcpServer;

protected:
  void incomingConnection(qintptr descriptor) override {
    auto *socket = new QSslSocket(this);
    if (!socket->setSocketDescriptor(descriptor)) {
      socket->deleteLater();
      return;
    }
    addPendingConnection(socket);
  }
};

constexpr qsizetype kHeaderLimit = 16 * 1024;
constexpr qsizetype kBodyLimit = 16 * 1024 * 1024;
constexpr qsizetype kAttachmentLimit = AttachmentReference::MaximumBytes;
constexpr int kHistoryPageLimit = 8;

QByteArray httpResponse(int status, const QByteArray &body) {
  const QByteArray reason = status == 200   ? "OK"
                            : status == 400 ? "Bad Request"
                            : status == 403 ? "Forbidden"
                            : status == 404 ? "Not Found"
                            : status == 413 ? "Payload Too Large"
                            : status == 426 ? "Upgrade Required"
                            : status == 503 ? "Service Unavailable"
                                            : "Method Not Allowed";
  return "HTTP/1.1 " + QByteArray::number(status) + " " + reason +
         "\r\nContent-Type: application/json\r\nContent-Length: " +
         QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" +
         body;
}

QByteArray encodedFrame(const Wire::Frame &frame) {
  const auto bytes = Wire::encode(frame);
  return bytes ? *bytes : QByteArray{};
}

bool onlyKeys(const QJsonObject &object, std::initializer_list<QString> keys) {
  if (object.size() != static_cast<qsizetype>(keys.size()))
    return false;
  for (const QString &key : keys) {
    if (!object.contains(key))
      return false;
  }
  return true;
}

std::optional<Actor> parseBareActor(const QString &address) {
  const qsizetype at = address.indexOf(QLatin1Char('@'));
  if (at <= 0 || at != address.lastIndexOf(QLatin1Char('@')) ||
      address.contains(QLatin1Char('/')) ||
      address.contains(
          QRegularExpression(QStringLiteral("[\\s\\x00-\\x1f\\x7f]"))))
    return std::nullopt;
  const QString localpart = address.left(at);
  if (localpart.contains(QRegularExpression(QStringLiteral("[&'/:<>\"@]"))))
    return std::nullopt;
  const auto domain = canonicalProviderDomain(address.mid(at + 1));
  if (!domain || *domain != address.mid(at + 1))
    return std::nullopt;
  return Actor{address};
}

std::optional<QByteArray> base64Frame(const QJsonValue &value) {
  if (!value.isString())
    return std::nullopt;
  const QByteArray encoded = value.toString().toLatin1();
  const QByteArray decoded =
      QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
  if (decoded.isEmpty() || decoded.toBase64() != encoded)
    return std::nullopt;
  return decoded;
}
} // namespace

ProviderServiceServer::ProviderServiceServer(EventStore &store,
                                             LocalTransport &transport,
                                             Host home,
                                             ProviderTrustPolicy &trust,
                                             QString basePath, QObject *parent)
    : QObject(parent), m_store(store), m_transport(transport),
      m_home(std::move(home)), m_trust(trust), m_basePath(std::move(basePath)) {
  if (const auto canonical = canonicalProviderDomain(m_home.domain))
    m_home.domain = *canonical;
  if (m_basePath == QStringLiteral("/"))
    m_basePath.clear();
  while (m_basePath.endsWith(QLatin1Char('/')))
    m_basePath.chop(1);
}

std::optional<Failed>
ProviderServiceServer::listen(quint16 port, const QSslCertificate &certificate,
                              const QSslKey &privateKey,
                              const QList<QSslCertificate> &clientAuthorities,
                              quint16 *boundPort, const QHostAddress &address) {
  if (!canonicalProviderDomain(m_home.domain) || certificate.isNull() ||
      privateKey.isNull() || clientAuthorities.isEmpty())
    return Failed{QStringLiteral("provider service TLS identity is incomplete"),
                  false};
  if (m_server != nullptr)
    return Failed{QStringLiteral("provider service is already listening"),
                  false};

  m_server = new TlsTcpServer(this);
  if (!m_server->listen(address, port)) {
    const QString error = m_server->errorString();
    m_server->deleteLater();
    m_server = nullptr;
    return Failed{
        QStringLiteral("cannot listen for provider service: %1").arg(error),
        true};
  }
  m_port = m_server->serverPort();
  m_certificate = certificate;
  m_privateKey = privateKey;
  m_clientAuthorities = clientAuthorities;
  connect(m_server, &QTcpServer::newConnection, this,
          &ProviderServiceServer::onNewConnection);
  if (boundPort != nullptr)
    *boundPort = m_port;
  return std::nullopt;
}

void ProviderServiceServer::stopListening() {
  if (m_server == nullptr)
    return;
  m_server->close();
  m_server->deleteLater();
  m_server = nullptr;
  m_port = 0;
}

void ProviderServiceServer::onNewConnection() {
  while (m_server != nullptr && m_server->hasPendingConnections()) {
    auto *socket =
        qobject_cast<QSslSocket *>(m_server->nextPendingConnection());
    if (socket == nullptr)
      continue;
    QSslConfiguration config = QSslConfiguration::defaultConfiguration();
    config.setLocalCertificate(m_certificate);
    config.setPrivateKey(m_privateKey);
    config.setCaCertificates(m_clientAuthorities);
    config.setPeerVerifyMode(QSslSocket::VerifyPeer);
    socket->setSslConfiguration(config);
    m_input.insert(socket, {});
    connect(socket, &QSslSocket::encrypted, this,
            &ProviderServiceServer::onEncrypted);
    connect(socket, &QSslSocket::readyRead, this,
            &ProviderServiceServer::onReadyRead);
    connect(socket, &QSslSocket::disconnected, this,
            &ProviderServiceServer::onDisconnected);
    connect(socket, &QSslSocket::sslErrors, socket,
            [socket](const QList<QSslError> &) { socket->abort(); });
    socket->startServerEncryption();
  }
}

void ProviderServiceServer::onEncrypted() {
  auto *socket = qobject_cast<QSslSocket *>(sender());
  if (socket == nullptr || !peerDomain(socket))
    if (socket != nullptr)
      socket->abort();
}

std::optional<QString>
ProviderServiceServer::peerDomain(const QSslSocket *socket) const {
  if (socket == nullptr || socket->peerCertificate().isNull())
    return std::nullopt;
  const auto names = socket->peerCertificate().subjectAlternativeNames();
  QString match;
  for (const QString &name : names.values(QSsl::DnsEntry)) {
    const auto canonical = canonicalProviderDomain(name);
    if (!canonical || *canonical != name || (!match.isEmpty() && match != name))
      return std::nullopt;
    match = name;
  }
  if (match.isEmpty() || !m_trust.trusts(match))
    return std::nullopt;
  return match;
}

void ProviderServiceServer::onReadyRead() {
  auto *socket = qobject_cast<QSslSocket *>(sender());
  if (socket == nullptr || socket->state() == QAbstractSocket::UnconnectedState)
    return;
  QByteArray &buffer = m_input[socket];
  buffer += socket->readAll();
  const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
  if (headerEnd < 0) {
    if (buffer.size() > kHeaderLimit)
      respond(socket, 413, "{}");
    return;
  }
  if (headerEnd > kHeaderLimit) {
    respond(socket, 413, "{}");
    return;
  }
  const QByteArray header = buffer.left(headerEnd);
  const QList<QByteArray> lines = header.split('\n');
  if (lines.isEmpty()) {
    respond(socket, 400, "{}");
    return;
  }
  qint64 contentLength = -1;
  bool bad = false;
  bool hasContentLength = false;
  bool hasContentType = false;
  bool hasHost = false;
  bool hasWaveProtocol = false;
  bool duplicateWaveProtocol = false;
  QByteArray waveProtocol;
  QByteArray requestContentType;
  for (qsizetype i = 1; i < lines.size(); ++i) {
    const QByteArray line = lines.at(i).trimmed();
    const qsizetype colon = line.indexOf(':');
    if (colon <= 0) {
      bad = true;
      break;
    }
    const QByteArray key = line.left(colon).trimmed().toLower();
    const QByteArray value = line.mid(colon + 1).trimmed();
    if (key == "content-length") {
      bool ok = false;
      contentLength = value.toLongLong(&ok);
      if (!ok || contentLength < 0 || hasContentLength) {
        bad = true;
        break;
      }
      hasContentLength = true;
    } else if (key == "content-type") {
      requestContentType = value.toLower();
      if ((requestContentType != "application/json"
           && requestContentType != "application/octet-stream") || hasContentType) {
        bad = true;
        break;
      }
      hasContentType = true;
    } else if (key == "host") {
      if (value.isEmpty() || hasHost) {
        bad = true;
        break;
      }
      hasHost = true;
    } else if (key == "x-wave-protocol") {
      if (hasWaveProtocol) {
        duplicateWaveProtocol = true;
        continue;
      }
      hasWaveProtocol = true;
      waveProtocol = value;
    } else if (key == "transfer-encoding" || key == "content-encoding") {
      bad = true;
      break;
    }
  }
  if (bad || contentLength < 0 || !hasContentLength || !hasContentType ||
      !hasHost) {
    respond(socket, 400, "{}");
    return;
  }
  if (duplicateWaveProtocol || !hasWaveProtocol
      || waveProtocol != QByteArrayLiteral("3")) {
    respond(socket, 426, QByteArrayLiteral("{\"error\":\"unsupported protocol\"}"));
    return;
  }
  const qint64 bodyLimit = requestContentType == "application/octet-stream"
      ? kAttachmentLimit : kBodyLimit;
  if (contentLength > bodyLimit) {
    respond(socket, 413, "{}");
    return;
  }
  const qsizetype bodyStart = headerEnd + 4;
  if (buffer.size() < bodyStart + contentLength)
    return;
  if (buffer.size() != bodyStart + contentLength) {
    respond(socket, 400, "{}");
    return;
  }
  const QByteArray first = lines.first().trimmed();
  if (!first.startsWith("POST ") || !first.endsWith(" HTTP/1.1")) {
    respond(socket, 405, "{}");
    return;
  }
  process(socket, buffer.mid(bodyStart, contentLength), requestContentType);
}

void ProviderServiceServer::process(QSslSocket *socket,
                                    const QByteArray &body,
                                    const QByteArray &contentType) {
  const auto domain = peerDomain(socket);
  if (!domain) {
    respond(socket, 403, "{}");
    return;
  }
  const QByteArray first =
      m_input.value(socket).left(m_input.value(socket).indexOf('\n')).trimmed();
  const QUrl requestUrl = QUrl::fromEncoded(first.split(' ').value(1));
  const QByteArray path = requestUrl.path().toUtf8();
  const QUrlQuery query(requestUrl);

  if (path == (m_basePath + "/v1/attachments/stage").toUtf8()
      && contentType == "application/octet-stream") {
    const auto items = query.queryItems(QUrl::FullyDecoded);
    QSet<QString> keys;
    QHash<QString, QString> values;
    for (const auto &[key, value] : items) {
      if (keys.contains(key)) {
        respond(socket, 400, "{}");
        return;
      }
      keys.insert(key);
      values.insert(key, value);
    }
    const QSet<QString> expected{QStringLiteral("conversation"), QStringLiteral("digest"),
        QStringLiteral("media_type"), QStringLiteral("size"), QStringLiteral("name")};
    bool sizeOk = false;
    const qint64 size = values.value(QStringLiteral("size")).toLongLong(&sizeOk);
    const auto reference = sizeOk && keys == expected
        ? AttachmentReference::create(values.value(QStringLiteral("digest")),
                                      values.value(QStringLiteral("media_type")), size,
                                      values.value(QStringLiteral("name")))
        : std::nullopt;
    const ConversationId conversation{values.value(QStringLiteral("conversation"))};
    if (m_attachments == nullptr || !reference
        || !conversation.value.endsWith(QStringLiteral("@") + m_home.domain)
        || !m_store.providerMayWrite(conversation, Host{*domain})) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    if (body.size() != reference->size() || m_attachments->stage(*reference, body)) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    respond(socket, 200, QByteArrayLiteral("{\"staged\":true}"));
    return;
  }

  if (path == (m_basePath + "/v1/attachments/read").toUtf8()
      && contentType == "application/json" && body == QByteArrayLiteral("{}")) {
    const auto items = query.queryItems(QUrl::FullyDecoded);
    QSet<QString> keys;
    QHash<QString, QString> values;
    for (const auto &[key, value] : items) {
      if (keys.contains(key)) {
        respond(socket, 400, "{}");
        return;
      }
      keys.insert(key);
      values.insert(key, value);
    }
    const QSet<QString> expected{QStringLiteral("conversation"), QStringLiteral("digest")};
    const ConversationId conversation{values.value(QStringLiteral("conversation"))};
    const QString digest = values.value(QStringLiteral("digest"));
    if (m_attachments == nullptr || keys != expected
        || !conversation.value.endsWith(QStringLiteral("@") + m_home.domain)
        || !m_store.providerMayRead(conversation, Host{*domain})) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    const auto reference = m_store.conversationAttachmentReference(conversation, digest);
    QString error;
    const auto bytes = reference ? m_attachments->read(*reference, &error) : std::nullopt;
    if (!reference || !bytes) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    respondBytes(socket, 200, *bytes, *reference);
    return;
  }

  QJsonParseError parseError{};
  const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    respond(socket, 400, "{}");
    return;
  }
  const QJsonObject object = document.object();
  if (path == (m_basePath + "/v1/membership")) {
    if (!onlyKeys(object, {})) {
      respond(socket, 400, "{}");
      return;
    }
    const auto conversations = m_store.conversationsForProvider(Host{*domain});
    if (!conversations) {
      respond(socket, 503, "{}");
      return;
    }
    respond(socket, 200, encodedFrame(Wire::Membership{*conversations}));
    return;
  }
  if (path == (m_basePath + "/v1/history")) {
    if (!onlyKeys(object, {QStringLiteral("frame")})) {
      respond(socket, 400, "{}");
      return;
    }
    const auto bytes = base64Frame(object.value(QStringLiteral("frame")));
    const auto decoded = bytes ? Wire::decode(*bytes) : std::nullopt;
    const auto *request =
        decoded ? std::get_if<Wire::Request>(&*decoded) : nullptr;
    if (request == nullptr || request->history.verify != true ||
        request->afterSeq.value < 0) {
      respond(socket, 400, "{}");
      return;
    }
    const ConversationId &conversation = request->conversation;
    if (!conversation.value.endsWith(QStringLiteral("@") + m_home.domain) ||
        !m_store.providerMayRead(conversation, Host{*domain})) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    if (m_store.historyBreakpoint(conversation)) {
      respond(socket, 503, "{}");
      return;
    }
    const auto served = m_store.historyHashAt(conversation, request->afterSeq);
    const auto expected = request->history.expected;
    if (!served) {
      respond(socket, 503, "{}");
      return;
    }
    if (*served != expected) {
      respond(socket, 200,
              encodedFrame(Wire::HistoryMismatchFrame{
                  conversation, request->afterSeq, expected, *served}));
      return;
    }
    const QList<Event> events = m_store.eventsAfterPage(
        conversation, request->afterSeq, kHistoryPageLimit);
    const Seq toSeq = events.isEmpty() ? request->afterSeq : events.last().seq;
    const auto hash = m_store.historyHashAt(conversation, toSeq);
    if (!hash || events.size() > kHistoryPageLimit) {
      respond(socket, 503, "{}");
      return;
    }
    respond(socket, 200,
            encodedFrame(Wire::Events{conversation,
                                      events.isEmpty() ? Seq{toSeq.value}
                                                       : events.first().seq,
                                      toSeq, *hash, events}));
    return;
  }
  if (path == (m_basePath + "/v1/batches")) {
    if (!onlyKeys(object, {QStringLiteral("actor"), QStringLiteral("frame")}) ||
        !object.value(QStringLiteral("actor")).isString()) {
      respond(socket, 400, "{}");
      return;
    }
    const auto actor =
        parseBareActor(object.value(QStringLiteral("actor")).toString());
    const auto bytes = base64Frame(object.value(QStringLiteral("frame")));
    const auto decoded = bytes ? Wire::decode(*bytes) : std::nullopt;
    const auto *submit =
        decoded ? std::get_if<Wire::Submit>(&*decoded) : nullptr;
    if (!actor || actor->address.section(QLatin1Char('@'), 1) != *domain ||
        submit == nullptr) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    if (!submit->conversation.value.endsWith(QStringLiteral("@") +
                                             m_home.domain)) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    if (!m_store.actorMayRead(submit->conversation, *actor)) {
      const CreateConversation *create = submit->operations.isEmpty()
          ? nullptr : std::get_if<CreateConversation>(&submit->operations.first());
      if (create == nullptr || !create->anchor
          || !m_store.actorMayRead(create->anchor->conversation, *actor)) {
        respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
        return;
      }
      if (create->conversation != submit->conversation
          || create->host.domain != m_home.domain
          || create->anchor->conversation.hostSuffix() != m_home.domain) {
        respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
        return;
      }
      const auto exists = m_store.conversationExists(submit->conversation);
      if (!exists || *exists
          || !std::all_of(submit->operations.cbegin() + 1,
                          submit->operations.cend(), [](const Operation &operation) {
                return std::holds_alternative<AddParticipant>(operation);
              })) {
        respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
        return;
      }
    }
    if (Canonical::batchContentHash(submit->conversation, submit->operations) !=
        submit->contentHash) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    for (const Operation &operation : submit->operations) {
      if (const auto *add = std::get_if<AddParticipant>(&operation)) {
        const QString target =
            add->participant.address.section(QLatin1Char('@'), 1);
        if (target != m_home.domain && !m_trust.trusts(target)) {
          respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
          return;
        }
      }
    }
    const Actor previous = m_transport.actor();
    m_transport.setActor(*actor);
    const auto restoreActor =
        qScopeGuard([this, previous] { m_transport.setActor(previous); });
    std::optional<QList<OperationOutcome>> outcomes;
    const auto connection = QObject::connect(
        &m_transport, &WaveTransport::batchResolved, this,
        [&](const ConversationId &conversation, const QString &batchId,
            const QList<OperationOutcome> &result) {
          if (conversation == submit->conversation &&
              batchId == submit->batchId)
            outcomes = result;
        },
        Qt::DirectConnection);
    OperationBatch batch{submit->conversation, submit->batchId,
                         submit->operations};
    m_transport.submit(batch);
    QObject::disconnect(connection);
    if (!outcomes) {
      respond(socket, 503, "{}");
      return;
    }
    const auto record = m_store.batchRecord(submit->batchId, *actor);
    if (!record) {
      respond(socket, 503, "{}");
      return;
    }
    const bool refused =
        std::all_of(outcomes->cbegin(), outcomes->cend(),
                    [](const OperationOutcome &outcome) {
                      return std::holds_alternative<Refusal>(outcome);
                    });
    if (refused) {
      respond(socket, 200, encodedFrame(Wire::RefusalFrame{}));
      return;
    }
    QJsonObject answer;
    answer.insert(
        QStringLiteral("resolved"),
        QString::fromLatin1(
            encodedFrame(Wire::Resolved{submit->conversation, submit->batchId,
                                        record->outcomes})
                .toBase64()));
    if (record->committed()) {
      const QList<Event> batchEvents = m_store.eventsBetween(
          submit->conversation, record->firstSeq, record->lastSeq);
      const auto hash =
          m_store.historyHashAt(submit->conversation, record->lastSeq);
      if (!hash || batchEvents.size() !=
                       record->lastSeq.value - record->firstSeq.value + 1) {
        respond(socket, 503, "{}");
        return;
      }
      const Wire::Events frame{submit->conversation, record->firstSeq,
                               record->lastSeq, *hash, batchEvents};
      answer.insert(QStringLiteral("events"),
                    QString::fromLatin1(encodedFrame(frame).toBase64()));
    }
    respond(socket, 200, QJsonDocument(answer).toJson(QJsonDocument::Compact));
    return;
  }
  respond(socket, 404, "{}");
}

void ProviderServiceServer::respond(QSslSocket *socket, int status,
                                    QByteArray body) {
  if (socket == nullptr || socket->state() == QAbstractSocket::UnconnectedState)
    return;
  if (body.size() > kBodyLimit) {
    status = 503;
    body = "{}";
  }
  socket->write(httpResponse(status, body));
  socket->disconnectFromHost();
}

void ProviderServiceServer::respondBytes(QSslSocket *socket, int status,
                                         QByteArray body,
                                         const AttachmentReference &reference) {
  if (socket == nullptr || socket->state() == QAbstractSocket::UnconnectedState)
    return;
  if (body.size() > kAttachmentLimit) {
    respond(socket, 503, "{}");
    return;
  }
  QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " OK\r\n"
      "Content-Type: application/octet-stream\r\nContent-Length: "
      + QByteArray::number(body.size()) + "\r\nConnection: close\r\n"
      "X-Wave-Digest: " + reference.digest().toLatin1() + "\r\n"
      "X-Wave-Media-Type: " + reference.mediaType().toLatin1() + "\r\n"
      "X-Wave-Size: " + QByteArray::number(reference.size()) + "\r\n"
      "X-Wave-Name: " + reference.name().toUtf8().toBase64() + "\r\n\r\n";
  response += body;
  socket->write(response);
  socket->disconnectFromHost();
}

void ProviderServiceServer::onDisconnected() {
  auto *socket = qobject_cast<QSslSocket *>(sender());
  m_input.remove(socket);
  if (socket != nullptr)
    socket->deleteLater();
}

} // namespace Wave::Server
