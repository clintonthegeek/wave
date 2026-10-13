// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderServiceClient.h"

#include "wave/Canonical.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrlQuery>
#include <QSslConfiguration>
#include <QSslSocket>
#include <algorithm>
#include <limits>
#include <memory>

namespace Wave::Server {
namespace {
constexpr qsizetype kBodyLimit = 16 * 1024 * 1024;
constexpr int kHistoryPageLimit = 8;

bool onlyKeys(const QJsonObject &object, std::initializer_list<QString> keys) {
  if (object.size() != static_cast<qsizetype>(keys.size()))
    return false;
  for (const QString &key : keys)
    if (!object.contains(key))
      return false;
  return true;
}

bool exactHomeCertificate(const QSslCertificate &certificate,
                          const QString &homeDomain) {
  if (certificate.isNull())
    return false;
  const QStringList names =
      certificate.subjectAlternativeNames().values(QSsl::DnsEntry);
  if (names.size() != 1 || names.first() != homeDomain)
    return false;
  const auto canonical = canonicalProviderDomain(names.first());
  return canonical && *canonical == homeDomain;
}

std::optional<QByteArray> base64Frame(const QJsonValue &value) {
  if (!value.isString())
    return std::nullopt;
  const QByteArray encoded = value.toString().toLatin1();
  const QByteArray bytes =
      QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
  if (bytes.isEmpty() || bytes.toBase64() != encoded)
    return std::nullopt;
  return bytes;
}

std::optional<QString> actorDomain(const Actor &actor) {
  const qsizetype at = actor.address.indexOf(QLatin1Char('@'));
  if (at <= 0 || at != actor.address.lastIndexOf(QLatin1Char('@')) ||
      actor.address.contains(QLatin1Char('/')) ||
      actor.address.contains(
          QRegularExpression(QStringLiteral("[\\s\\x00-\\x1f\\x7f]"))))
    return std::nullopt;
  const QString localpart = actor.address.left(at);
  if (localpart.contains(QRegularExpression(QStringLiteral("[&'/:<>\"@]"))))
    return std::nullopt;
  const QString domain = actor.address.mid(at + 1);
  const auto canonical = canonicalProviderDomain(domain);
  if (!canonical || *canonical != domain)
    return std::nullopt;
  return domain;
}

bool verifiesHistoryPage(const Wire::Request &request,
                         const Wire::Events &page) {
  if (page.conversation != request.conversation ||
      page.events.size() > kHistoryPageLimit)
    return false;
  if (page.events.isEmpty())
    return page.fromSeq == request.afterSeq && page.toSeq == request.afterSeq &&
           page.historyHash == request.history.expected;

  if (request.afterSeq.value == std::numeric_limits<std::int64_t>::max())
    return false;
  Seq expectedSeq{request.afterSeq.value + 1};
  HistoryHash prior = request.history.expected;
  if (page.fromSeq != expectedSeq)
    return false;
  for (const Event &event : page.events) {
    if (event.conversation != request.conversation ||
        event.seq != expectedSeq || event.prevHash != prior)
      return false;
    const HistoryHash computed =
        Canonical::chainHash(prior, Canonical::eventBytes(event));
    if (computed != event.historyHash)
      return false;
    prior = computed;
    if (expectedSeq.value == std::numeric_limits<std::int64_t>::max())
      return false;
    expectedSeq = Seq{expectedSeq.value + 1};
  }
  return page.toSeq == page.events.last().seq && page.historyHash == prior;
}

bool verifiesEventRun(const Wire::Events &page,
                      const ConversationId &conversation) {
  if (page.conversation != conversation || page.events.isEmpty() ||
      page.fromSeq != page.events.first().seq ||
      page.toSeq != page.events.last().seq)
    return false;
  Seq expected = page.fromSeq;
  HistoryHash prior = page.events.first().prevHash;
  for (const Event &event : page.events) {
    if (event.seq != expected || event.conversation != conversation ||
        event.prevHash != prior)
      return false;
    prior = Canonical::chainHash(prior, Canonical::eventBytes(event));
    if (prior != event.historyHash)
      return false;
    if (expected.value == std::numeric_limits<std::int64_t>::max())
      return false;
    expected = Seq{expected.value + 1};
  }
  return prior == page.historyHash;
}
} // namespace

ProviderServiceClient::ProviderServiceClient(
    Host localProvider, ProviderService remoteService,
    ProviderTrustPolicy &trust, QSslCertificate clientCertificate,
    QSslKey clientKey, QList<QSslCertificate> authorities, QObject *parent)
    : QObject(parent), m_localProvider(std::move(localProvider)),
      m_remoteService(std::move(remoteService)), m_trust(trust),
      m_clientCertificate(std::move(clientCertificate)),
      m_clientKey(std::move(clientKey)), m_authorities(std::move(authorities)),
      m_manager(new QNetworkAccessManager(this)) {
  const auto local = canonicalProviderDomain(m_localProvider.domain);
  const auto home = canonicalProviderDomain(m_remoteService.home.domain);
  const QUrl endpoint = m_remoteService.endpoint;
  if (!local || *local != m_localProvider.domain || !home ||
      *home != m_remoteService.home.domain) {
    m_configurationError =
        QStringLiteral("provider service client identity is not canonical");
  } else if (m_remoteService.home.domain == m_localProvider.domain ||
             !m_trust.trusts(m_remoteService.home.domain)) {
    m_configurationError =
        QStringLiteral("provider service home is not trusted");
  } else if (!endpoint.isValid() ||
             endpoint.scheme() != QStringLiteral("https") ||
             endpoint.host().isEmpty() || !endpoint.userInfo().isEmpty() ||
             !endpoint.fragment().isEmpty() || !endpoint.query().isEmpty() ||
             m_remoteService.account != QStringLiteral("wave-provider@") +
                                            m_remoteService.home.domain) {
    m_configurationError = QStringLiteral(
        "provider service endpoint must be an absolute HTTPS base URI");
  } else if (m_clientCertificate.isNull() || m_clientKey.isNull() ||
             m_authorities.isEmpty()) {
    m_configurationError = QStringLiteral(
        "provider service client TLS credentials are incomplete");
  }
}

ProviderServiceClient::~ProviderServiceClient() = default;

QUrl ProviderServiceClient::route(const QString &path) const {
  QUrl endpoint = m_remoteService.endpoint;
  QString base = endpoint.path();
  if (base.endsWith(QLatin1Char('/')))
    base.chop(1);
  const qsizetype queryAt = path.indexOf(QLatin1Char('?'));
  endpoint.setPath(base + (queryAt < 0 ? path : path.left(queryAt)));
  if (queryAt >= 0)
    endpoint.setQuery(path.mid(queryAt + 1), QUrl::TolerantMode);
  return endpoint;
}

void ProviderServiceClient::post(const QString &path, QByteArray body,
                                 BytesCallback callback) {
  if (m_configurationError) {
    callback({}, *m_configurationError);
    return;
  }
  if (body.size() > kBodyLimit) {
    callback({}, QStringLiteral(
                     "provider service request exceeds the 16 MiB limit"));
    return;
  }
  if (!m_trust.trusts(m_remoteService.home.domain)) {
    callback({},
             QStringLiteral("provider service home trust has been revoked"));
    return;
  }
  QNetworkRequest request(route(path));
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("application/json"));
  request.setRawHeader(QByteArrayLiteral("X-Wave-Protocol"), QByteArrayLiteral("3"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setTransferTimeout(15000);
  QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
  ssl.setCaCertificates(m_authorities);
  ssl.setLocalCertificate(m_clientCertificate);
  ssl.setPrivateKey(m_clientKey);
  ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
  // The discovered URL may point at a CDN or a separately hosted service.
  // The authenticated identity remains the provider domain from XMPP disco.
  request.setSslConfiguration(ssl);
  request.setPeerVerifyName(m_remoteService.home.domain);

  QNetworkReply *reply = m_manager->post(request, body);
  auto accumulated = std::make_shared<QByteArray>();
  auto tooLarge = std::make_shared<bool>(false);
  connect(reply, &QNetworkReply::readyRead, this,
          [reply, accumulated, tooLarge] {
            *accumulated += reply->readAll();
            if (accumulated->size() > kBodyLimit) {
              *tooLarge = true;
              reply->abort();
            }
          });
  connect(
      reply, &QNetworkReply::finished, this,
      [this, reply, accumulated, tooLarge,
       callback = std::move(callback)]() mutable {
        *accumulated += reply->readAll();
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString error;
        if (*tooLarge || accumulated->size() > kBodyLimit)
          error = QStringLiteral(
              "provider service response exceeds the 16 MiB limit");
        else if (reply->error() != QNetworkReply::NoError)
          error = reply->errorString();
        else if (!exactHomeCertificate(
                     reply->sslConfiguration().peerCertificate(),
                     m_remoteService.home.domain))
          error = QStringLiteral("provider service TLS certificate does not "
                                 "name the discovered home exactly");
        else if (status != 200)
          error = status == 503
                      ? QStringLiteral(
                            "provider service is temporarily unavailable")
                      : QStringLiteral("provider service returned HTTP %1")
                            .arg(status);
        callback(error.isEmpty() ? *accumulated : QByteArray{}, error);
        reply->deleteLater();
      });
}

void ProviderServiceClient::postRaw(const QString &path, QByteArray body,
                                    const QByteArray &contentType,
                                    RawCallback callback) {
  if (m_configurationError) {
    callback({}, {}, {}, *m_configurationError);
    return;
  }
  constexpr qsizetype attachmentLimit = AttachmentReference::MaximumBytes;
  const qsizetype requestLimit = contentType == "application/octet-stream"
      ? attachmentLimit : kBodyLimit;
  if (body.size() > requestLimit) {
    callback({}, {}, {}, QStringLiteral("provider service request exceeds its limit"));
    return;
  }
  if (!m_trust.trusts(m_remoteService.home.domain)) {
    callback({}, {}, {}, QStringLiteral("provider service home trust has been revoked"));
    return;
  }
  QNetworkRequest request(route(path));
  request.setHeader(QNetworkRequest::ContentTypeHeader, QString::fromLatin1(contentType));
  request.setRawHeader(QByteArrayLiteral("X-Wave-Protocol"), QByteArrayLiteral("3"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setTransferTimeout(15000);
  QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
  ssl.setCaCertificates(m_authorities);
  ssl.setLocalCertificate(m_clientCertificate);
  ssl.setPrivateKey(m_clientKey);
  ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
  request.setSslConfiguration(ssl);
  request.setPeerVerifyName(m_remoteService.home.domain);

  QNetworkReply *reply = m_manager->post(request, body);
  auto accumulated = std::make_shared<QByteArray>();
  auto tooLarge = std::make_shared<bool>(false);
  connect(reply, &QNetworkReply::readyRead, this, [reply, accumulated, tooLarge] {
    *accumulated += reply->readAll();
    if (accumulated->size() > AttachmentReference::MaximumBytes + 4096) {
      *tooLarge = true;
      reply->abort();
    }
  });
  connect(reply, &QNetworkReply::finished, this,
      [this, reply, accumulated, tooLarge, callback = std::move(callback)]() mutable {
        *accumulated += reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString error;
        if (*tooLarge || accumulated->size() > AttachmentReference::MaximumBytes + 4096)
          error = QStringLiteral("provider attachment response exceeds its limit");
        else if (reply->error() != QNetworkReply::NoError)
          error = reply->errorString();
        else if (!exactHomeCertificate(reply->sslConfiguration().peerCertificate(),
                                       m_remoteService.home.domain))
          error = QStringLiteral("provider service TLS certificate does not name the discovered home exactly");
        else if (status != 200)
          error = status == 503 ? QStringLiteral("provider service is temporarily unavailable")
                               : QStringLiteral("provider service returned HTTP %1").arg(status);
        QHash<QByteArray, QByteArray> headers;
        for (const QByteArray &name : reply->rawHeaderList())
          headers.insert(name.toLower(), reply->rawHeader(name));
        callback(error.isEmpty() ? *accumulated : QByteArray{},
                 reply->header(QNetworkRequest::ContentTypeHeader).toByteArray(),
                 headers, error);
        reply->deleteLater();
      });
}

void ProviderServiceClient::membership(Callback<Wire::Membership> callback) {
  post(QStringLiteral("/v1/membership"), QByteArrayLiteral("{}"),
       [this, callback = std::move(callback)](QByteArray bytes,
                                              QString error) mutable {
         if (!error.isEmpty()) {
           callback(std::nullopt, error);
           return;
         }
         const auto frame = Wire::decode(bytes);
         const auto *membership =
             frame ? std::get_if<Wire::Membership>(&*frame) : nullptr;
         if (membership == nullptr) {
           callback(std::nullopt, QStringLiteral("invalid membership frame"));
           return;
         }
         for (const ConversationId &id : membership->conversations) {
           if (id.hostSuffix() != m_remoteService.home.domain) {
             callback(
                 std::nullopt,
                 QStringLiteral(
                     "membership frame names a conversation outside the home"));
             return;
           }
         }
         callback(*membership, {});
       });
}

void ProviderServiceClient::history(const Wire::Request &request,
                                    Callback<Wire::Frame> callback) {
  if (!request.history.verify || !request.history.expected.isValid() ||
      request.afterSeq.value < 0 ||
      request.afterSeq.value == std::numeric_limits<std::int64_t>::max() ||
      request.conversation.hostSuffix() != m_remoteService.home.domain) {
    callback(
        std::nullopt,
        QStringLiteral("history request lacks a valid home-bound frontier"));
    return;
  }
  const auto encoded = Wire::encode(request);
  if (!encoded) {
    callback(std::nullopt,
             QStringLiteral("history request could not be encoded"));
    return;
  }
  const QByteArray body =
      QJsonDocument(QJsonObject{{QStringLiteral("frame"),
                                 QString::fromLatin1(encoded->toBase64())}})
          .toJson(QJsonDocument::Compact);
  post(QStringLiteral("/v1/history"), body,
       [request, callback = std::move(callback)](QByteArray bytes,
                                                 QString error) mutable {
         if (!error.isEmpty()) {
           callback(std::nullopt, error);
           return;
         }
         const auto frame = Wire::decode(bytes);
         if (!frame) {
           callback(std::nullopt,
                    QStringLiteral("invalid history response frame"));
           return;
         }
         if (const auto *events = std::get_if<Wire::Events>(&*frame)) {
           if (!verifiesHistoryPage(request, *events)) {
             callback(std::nullopt,
                      QStringLiteral(
                          "history page is not contiguous or hash-valid"));
             return;
           }
         } else if (const auto *mismatch =
                        std::get_if<Wire::HistoryMismatchFrame>(&*frame)) {
           if (mismatch->conversation != request.conversation ||
               mismatch->requestedAfter != request.afterSeq ||
               mismatch->expected != request.history.expected ||
               !mismatch->served.isValid()) {
             callback(std::nullopt,
                      QStringLiteral("invalid history mismatch response"));
             return;
           }
         } else if (!std::holds_alternative<Wire::RefusalFrame>(*frame)) {
           callback(std::nullopt,
                    QStringLiteral("unexpected history response type"));
           return;
         }
         callback(*frame, {});
       });
}

void ProviderServiceClient::submit(const Actor &actor,
                                   const Wire::Submit &submit,
                                   Callback<ProviderBatchResult> callback) {
  const auto domain = actorDomain(actor);
  if (!domain || *domain != m_localProvider.domain ||
      submit.conversation.hostSuffix() != m_remoteService.home.domain ||
      Canonical::batchContentHash(submit.conversation, submit.operations) !=
          submit.contentHash) {
    callback(std::nullopt,
             QStringLiteral(
                 "forwarded batch actor, home or content hash is invalid"));
    return;
  }
  const auto encoded = Wire::encode(submit);
  if (!encoded) {
    callback(std::nullopt,
             QStringLiteral("forwarded batch could not be encoded"));
    return;
  }
  const QByteArray body =
      QJsonDocument(QJsonObject{{QStringLiteral("actor"), actor.address},
                                {QStringLiteral("frame"),
                                 QString::fromLatin1(encoded->toBase64())}})
          .toJson(QJsonDocument::Compact);
  post(
      QStringLiteral("/v1/batches"), body,
      [actor, submit, callback = std::move(callback)](QByteArray bytes,
                                                      QString error) mutable {
        if (!error.isEmpty()) {
          callback(std::nullopt, error);
          return;
        }
        const auto frame = Wire::decode(bytes);
        if (frame && std::holds_alternative<Wire::RefusalFrame>(*frame)) {
          callback(ProviderBatchResult{Wire::RefusalFrame{}}, {});
          return;
        }
        QJsonParseError parseError{};
        const QJsonDocument document =
            QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError ||
            !document.isObject()) {
          callback(std::nullopt,
                   QStringLiteral("invalid forwarded batch response envelope"));
          return;
        }
        const QJsonObject object = document.object();
        const bool hasEvents = object.contains(QStringLiteral("events"));
        if (!object.contains(QStringLiteral("resolved")) ||
            (hasEvents ? !onlyKeys(object, {QStringLiteral("resolved"),
                                            QStringLiteral("events")})
                       : !onlyKeys(object, {QStringLiteral("resolved")}))) {
          callback(std::nullopt,
                   QStringLiteral("invalid forwarded batch response envelope"));
          return;
        }
        const auto resolvedBytes =
            base64Frame(object.value(QStringLiteral("resolved")));
        const auto resolvedFrame =
            resolvedBytes ? Wire::decode(*resolvedBytes) : std::nullopt;
        const auto *resolved =
            resolvedFrame ? std::get_if<Wire::Resolved>(&*resolvedFrame)
                          : nullptr;
        if (resolved == nullptr ||
            resolved->conversation != submit.conversation ||
            resolved->batchId != submit.batchId ||
            resolved->outcomes.size() != submit.operations.size()) {
          callback(std::nullopt,
                   QStringLiteral(
                       "forwarded batch receipt does not match the request"));
          return;
        }
        const bool accepted =
            !resolved->outcomes.isEmpty() &&
            std::all_of(resolved->outcomes.cbegin(), resolved->outcomes.cend(),
                        [](const OperationOutcome &outcome) {
                          return std::holds_alternative<Applied>(outcome);
                        });
        if (std::any_of(resolved->outcomes.cbegin(), resolved->outcomes.cend(),
                        [](const OperationOutcome &outcome) {
                          return std::holds_alternative<Failed>(outcome) ||
                                 std::holds_alternative<Refusal>(outcome);
                        })) {
          callback(std::nullopt,
                   QStringLiteral("provider service returned a transient "
                                  "failure as a receipt"));
          return;
        }
        std::optional<Wire::Events> events;
        if (object.contains(QStringLiteral("events"))) {
          const auto eventsBytes =
              base64Frame(object.value(QStringLiteral("events")));
          const auto eventsFrame =
              eventsBytes ? Wire::decode(*eventsBytes) : std::nullopt;
          const auto *decodedEvents =
              eventsFrame ? std::get_if<Wire::Events>(&*eventsFrame) : nullptr;
          if (decodedEvents == nullptr ||
              decodedEvents->conversation != submit.conversation ||
              decodedEvents->events.size() != submit.operations.size() ||
              !verifiesEventRun(*decodedEvents, submit.conversation)) {
            callback(
                std::nullopt,
                QStringLiteral(
                    "forwarded batch event page does not match its receipt"));
            return;
          }
          for (qsizetype i = 0; i < submit.operations.size(); ++i) {
            const Event &event = decodedEvents->events.at(i);
            const auto *applied =
                std::get_if<Applied>(&resolved->outcomes.at(i));
            if (applied == nullptr || applied->seq != event.seq ||
                event.actor != actor ||
                event.type() != operationType(submit.operations.at(i)) ||
                Canonical::payloadBytes(event.operation) !=
                    Canonical::payloadBytes(submit.operations.at(i))) {
              callback(std::nullopt,
                       QStringLiteral(
                           "home events do not represent the submitted batch"));
              return;
            }
          }
          events = *decodedEvents;
        }
        if (accepted != events.has_value()) {
          callback(std::nullopt,
                   QStringLiteral(
                       "forwarded batch receipt and event page disagree"));
          return;
        }
        callback(ProviderBatchResult{std::in_place_type<ProviderBatchResponse>,
                                     ProviderBatchResponse{*resolved,
                                                           std::move(events)}},
                 {});
      });
}

void ProviderServiceClient::stageAttachment(
    const ConversationId &conversation, const AttachmentReference &reference,
    const QByteArray &bytes, Callback<bool> callback) {
  if (conversation.isNull() || bytes.size() != reference.size()) {
    callback(std::nullopt, QStringLiteral("attachment metadata or byte count is invalid"));
    return;
  }
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("conversation"), conversation.value);
  query.addQueryItem(QStringLiteral("digest"), reference.digest());
  query.addQueryItem(QStringLiteral("media_type"), reference.mediaType());
  query.addQueryItem(QStringLiteral("size"), QString::number(reference.size()));
  query.addQueryItem(QStringLiteral("name"), reference.name());
  const QString path = QStringLiteral("/v1/attachments/stage?")
      + query.toString(QUrl::FullyEncoded);
  postRaw(path, bytes, QByteArrayLiteral("application/octet-stream"),
      [callback = std::move(callback)](QByteArray body, QByteArray contentType,
                                       QHash<QByteArray, QByteArray>, QString error) mutable {
        if (!error.isEmpty()) {
          callback(std::nullopt, error);
          return;
        }
        if (contentType.toLower() == QByteArrayLiteral("application/json")) {
          const auto refusal = Wire::decode(body);
          if (refusal && std::holds_alternative<Wire::RefusalFrame>(*refusal)) {
            callback(std::nullopt, QStringLiteral("provider attachment request was refused"));
            return;
          }
        }
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (contentType.toLower() != QByteArrayLiteral("application/json")
            || parseError.error != QJsonParseError::NoError || !document.isObject()
            || !onlyKeys(document.object(), {QStringLiteral("staged")})
            || !document.object().value(QStringLiteral("staged")).toBool()) {
          callback(std::nullopt, QStringLiteral("provider did not confirm attachment staging"));
          return;
        }
        callback(true, {});
      });
}

void ProviderServiceClient::fetchAttachment(
    const ConversationId &conversation, const QString &digest,
    Callback<ProviderAttachmentDownload> callback) {
  if (conversation.isNull()
      || !QRegularExpression(QStringLiteral("^sha256:[0-9a-f]{64}$"))
              .match(digest).hasMatch()) {
    callback(std::nullopt, QStringLiteral("attachment request metadata is invalid"));
    return;
  }
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("conversation"), conversation.value);
  query.addQueryItem(QStringLiteral("digest"), digest);
  const QString path = QStringLiteral("/v1/attachments/read?")
      + query.toString(QUrl::FullyEncoded);
  postRaw(path, QByteArrayLiteral("{}"), QByteArrayLiteral("application/json"),
      [digest, callback = std::move(callback)](QByteArray body, QByteArray contentType,
                  QHash<QByteArray, QByteArray> headers, QString error) mutable {
        if (!error.isEmpty()) {
          callback(std::nullopt, error);
          return;
        }
        if (contentType.toLower() == QByteArrayLiteral("application/json")) {
          const auto refusal = Wire::decode(body);
          if (refusal && std::holds_alternative<Wire::RefusalFrame>(*refusal)) {
            callback(std::nullopt, QStringLiteral("provider attachment read was refused"));
            return;
          }
        }
        const QByteArray encodedName = headers.value(QByteArrayLiteral("x-wave-name"));
        const QByteArray nameBytes = QByteArray::fromBase64(
            encodedName, QByteArray::AbortOnBase64DecodingErrors);
        bool sizeOk = false;
        const qint64 size = QString::fromLatin1(headers.value(
            QByteArrayLiteral("x-wave-size"))).toLongLong(&sizeOk);
        const QString mediaType = QString::fromLatin1(headers.value(
            QByteArrayLiteral("x-wave-media-type")));
        const auto reference = contentType.toLower() == QByteArrayLiteral("application/octet-stream")
            && headers.value(QByteArrayLiteral("x-wave-digest")) == digest.toLatin1()
            && !encodedName.isEmpty() && nameBytes.toBase64() == encodedName && sizeOk
            ? AttachmentReference::create(digest, mediaType, size, QString::fromUtf8(nameBytes))
            : std::nullopt;
        if (!reference || QString::fromUtf8(nameBytes).toUtf8() != nameBytes
            || body.size() != reference->size()) {
          callback(std::nullopt, QStringLiteral("provider attachment metadata is malformed"));
          return;
        }
        const auto verified = AttachmentReference::fromBytes(reference->mediaType(),
                                                              reference->name(), body);
        if (!verified || *verified != *reference) {
          callback(std::nullopt, QStringLiteral("provider attachment failed integrity verification"));
          return;
        }
        callback(ProviderAttachmentDownload{*reference, body}, {});
      });
}

} // namespace Wave::Server
