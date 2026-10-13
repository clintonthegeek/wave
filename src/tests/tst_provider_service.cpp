// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Canonical.h"
#include "wave/EventStore.h"
#include "wave/LocalTransport.h"
#include "wave/server/ProviderServiceClient.h"
#include "wave/server/ProviderServiceServer.h"
#include "wave/wire/Frames.h"

#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace Wave;

namespace {
bool runOpenSsl(const QStringList &arguments, QString *diagnostic) {
  QProcess process;
  process.start(QStringLiteral("openssl"), arguments);
  if (!process.waitForStarted(5000) || !process.waitForFinished(15000) ||
      process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    *diagnostic = QString::fromUtf8(process.readAllStandardError());
    return false;
  }
  return true;
}

bool makeIdentity(const QString &dir, const QString &name,
                  QString *diagnostic) {
  const QString key = dir + QLatin1Char('/') + name + QStringLiteral(".key");
  const QString csr = dir + QLatin1Char('/') + name + QStringLiteral(".csr");
  const QString cert = dir + QLatin1Char('/') + name + QStringLiteral(".crt");
  const QString ext = dir + QLatin1Char('/') + name + QStringLiteral(".ext");
  QFile extension(ext);
  if (!extension.open(QIODevice::WriteOnly | QIODevice::Text)) {
    *diagnostic = QStringLiteral("could not write certificate extension file");
    return false;
  }
  extension.write(
      QStringLiteral("subjectAltName=DNS:%1\nbasicConstraints=critical,CA:"
                     "FALSE\nextendedKeyUsage=serverAuth,clientAuth\nkeyUsage="
                     "digitalSignature,keyEncipherment\n")
          .arg(name)
          .toUtf8());
  extension.close();
  const QString caKey = dir + QStringLiteral("/ca.key");
  const QString caCert = dir + QStringLiteral("/ca.crt");
  return runOpenSsl({QStringLiteral("req"), QStringLiteral("-new"),
                     QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
                     QStringLiteral("-nodes"), QStringLiteral("-keyout"), key,
                     QStringLiteral("-out"), csr, QStringLiteral("-subj"),
                     QStringLiteral("/CN=") + name},
                    diagnostic) &&
         runOpenSsl({QStringLiteral("x509"), QStringLiteral("-req"),
                     QStringLiteral("-in"), csr, QStringLiteral("-CA"), caCert,
                     QStringLiteral("-CAkey"), caKey,
                     QStringLiteral("-CAcreateserial"), QStringLiteral("-out"),
                     cert, QStringLiteral("-days"), QStringLiteral("1"),
                     QStringLiteral("-extfile"), ext},
                    diagnostic);
}

QByteArray tlsPost(quint16 port, const QByteArray &path, const QByteArray &body,
                   const QSslCertificate &ca, const QSslCertificate &clientCert,
                   const QSslKey &clientKey, QByteArray protocol = QByteArrayLiteral("3")) {
  QSslSocket client;
  QSslConfiguration config = QSslConfiguration::defaultConfiguration();
  config.setCaCertificates({ca});
  config.setLocalCertificate(clientCert);
  config.setPrivateKey(clientKey);
  config.setPeerVerifyMode(QSslSocket::VerifyPeer);
  client.setSslConfiguration(config);
  QByteArray response;
  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  QObject::connect(&client, &QSslSocket::encrypted, &client,
                   [&client, path, body, protocol] {
                     QByteArray request = "POST " + path +
                         " HTTP/1.1\r\nHost: alpha.example\r\nContent-Type: "
                         "application/json\r\n";
                     if (!protocol.isNull())
                       request += "X-Wave-Protocol: " + protocol + "\r\n";
                     request += "Content-Length: " + QByteArray::number(body.size()) +
                         "\r\n\r\n" + body;
                     client.write(request);
                   });
  QObject::connect(&client, &QSslSocket::readyRead, &loop,
                   [&client, &response] { response += client.readAll(); });
  QObject::connect(&client, &QSslSocket::disconnected, &loop,
                   &QEventLoop::quit);
  QObject::connect(&client, &QSslSocket::errorOccurred, &loop,
                   [&loop](QAbstractSocket::SocketError) { loop.quit(); });
  client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), port,
                                QStringLiteral("alpha.example"));
  timeout.start(8000);
  loop.exec();
  response += client.readAll();
  return response;
}

QByteArray responseBody(const QByteArray &response) {
  const qsizetype separator = response.indexOf("\r\n\r\n");
  return separator < 0 ? QByteArray{} : response.mid(separator + 4);
}

template <typename T, typename Start>
QPair<std::optional<T>, QString> awaitService(Start start) {
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  std::optional<T> value;
  QString error;
  bool completed = false;
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  start([&](std::optional<T> result, QString detail) {
    value = std::move(result);
    error = std::move(detail);
    completed = true;
    loop.quit();
  });
  timer.start(10000);
  if (!completed)
    loop.exec();
  if (!completed)
    error = QStringLiteral("provider service client callback timed out");
  return {std::move(value), error};
}

} // namespace

class TestProviderService final : public QObject {
  Q_OBJECT
private Q_SLOTS:
  void mutuallyAuthenticatedMembershipRequestReturnsClosedWireFrame();
};

void TestProviderService::
    mutuallyAuthenticatedMembershipRequestReturnsClosedWireFrame() {
  QTemporaryDir directory;
  QVERIFY2(directory.isValid(),
           "could not create isolated certificate and database directory");
  const QString caKey = directory.filePath(QStringLiteral("ca.key"));
  const QString caCert = directory.filePath(QStringLiteral("ca.crt"));
  QString diagnostic;
  QVERIFY2(
      runOpenSsl({QStringLiteral("req"), QStringLiteral("-x509"),
                  QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
                  QStringLiteral("-nodes"), QStringLiteral("-keyout"), caKey,
                  QStringLiteral("-out"), caCert, QStringLiteral("-subj"),
                  QStringLiteral("/CN=wave-test-ca"), QStringLiteral("-days"),
                  QStringLiteral("1"), QStringLiteral("-addext"),
                  QStringLiteral("basicConstraints=critical,CA:TRUE"),
                  QStringLiteral("-addext"),
                  QStringLiteral("keyUsage=critical,keyCertSign,cRLSign")},
                 &diagnostic),
      qPrintable(QStringLiteral("could not create local test CA: ") +
                 diagnostic));
  QVERIFY2(
      makeIdentity(directory.path(), QStringLiteral("alpha.example"),
                   &diagnostic),
      qPrintable(QStringLiteral("could not create home service certificate: ") +
                 diagnostic));
  QVERIFY2(makeIdentity(directory.path(), QStringLiteral("beta.example"),
                        &diagnostic),
           qPrintable(QStringLiteral(
                          "could not create client provider certificate: ") +
                      diagnostic));

  const auto ca = QSslCertificate::fromPath(caCert);
  const auto serverCert = QSslCertificate::fromPath(
      directory.filePath(QStringLiteral("alpha.example.crt")));
  const auto clientCert = QSslCertificate::fromPath(
      directory.filePath(QStringLiteral("beta.example.crt")));
  QVERIFY2(ca.size() == 1 && serverCert.size() == 1 && clientCert.size() == 1,
           "the generated test certificates could not be loaded");
  QFile serverKeyFile(directory.filePath(QStringLiteral("alpha.example.key")));
  QFile clientKeyFile(directory.filePath(QStringLiteral("beta.example.key")));
  QVERIFY2(serverKeyFile.open(QIODevice::ReadOnly) &&
               clientKeyFile.open(QIODevice::ReadOnly),
           "the generated test private keys could not be opened");
  const QSslKey serverKey(&serverKeyFile, QSsl::Rsa);
  const QSslKey clientKey(&clientKeyFile, QSsl::Rsa);
  QVERIFY2(!serverKey.isNull() && !clientKey.isNull(),
           "the generated RSA keys could not be parsed");

  EventStore store(directory.filePath(QStringLiteral("home.db")));
  QVERIFY2(!store.open(), "the provider event store did not open");
  AttachmentBlobStore blobs(directory.filePath(QStringLiteral("attachments")));
  QVERIFY2(!blobs.open(), "the provider attachment store did not open");
  LocalTransport transport(store);
  transport.setAttachmentBlobStore(&blobs);
  const ConversationId conversation{QString(32, QLatin1Char('1')) +
                                    QStringLiteral("@alpha.example")};
  const Actor homeActor{QStringLiteral("alice@alpha.example")};
  const Actor remoteActor{QStringLiteral("bob@beta.example")};
  transport.setActor(homeActor);
  const OperationBatch createBatch = OperationBatch::create(
      conversation,
      {CreateConversation{conversation, Host{QStringLiteral("alpha.example")},
                          QStringLiteral("Federated"), std::nullopt},
       AddParticipant{remoteActor, Role::Owner}});
  std::optional<QList<OperationOutcome>> createOutcomes;
  const auto capture = QObject::connect(
      &transport, &WaveTransport::batchResolved, &transport,
      [&createOutcomes, createBatch](const ConversationId &id,
                                     const QString &batchId,
                                     const QList<OperationOutcome> &outcomes) {
        if (id == createBatch.conversation && batchId == createBatch.batchId)
          createOutcomes = outcomes;
      },
      Qt::DirectConnection);
  transport.submit(createBatch);
  QObject::disconnect(capture);
  transport.setActor(Actor{});
  QVERIFY2(
      createOutcomes && createOutcomes->size() == 2 &&
          std::holds_alternative<Applied>(createOutcomes->first()),
      "home could not seed a current remote member for provider service reads");
  Server::ProviderTrustPolicy trust;
  QVERIFY2(trust.trust(QStringLiteral("beta.example")),
           "test policy did not trust the client provider");
  Server::ProviderServiceServer service(store, transport,
                                        Host{QStringLiteral("alpha.example")},
                                        trust, QStringLiteral("/service"));
  service.setAttachmentBlobStore(&blobs);
  quint16 port = 0;
  const auto listenFailure = service.listen(0, serverCert.first(), serverKey,
                                            ca, &port, QHostAddress::LocalHost);
  QVERIFY2(!listenFailure && port != 0,
           qPrintable(listenFailure ? listenFailure->reason
                                    : QStringLiteral("bound port was zero")));
  const auto stop = qScopeGuard([&service] { service.stopListening(); });

  const QByteArray untrustedIdentityResponse =
      tlsPost(port, "/service/v1/membership", "{}", ca.first(),
              serverCert.first(), serverKey);
  QVERIFY2(untrustedIdentityResponse.isEmpty(),
           "a CA-valid but untrusted provider certificate received a service "
           "response");

  const QByteArray membershipResponse =
      tlsPost(port, "/service/v1/membership", "{}", ca.first(),
              clientCert.first(), clientKey);
  QVERIFY2(membershipResponse.startsWith("HTTP/1.1 200 "),
           qPrintable(QStringLiteral("provider membership request failed: ") +
                      QString::fromUtf8(membershipResponse)));
  const auto frame = Wire::decode(responseBody(membershipResponse));
  QVERIFY2(frame && std::holds_alternative<Wire::Membership>(*frame),
           "membership response was not the existing Wire::Membership frame");
  QCOMPARE(std::get<Wire::Membership>(*frame).conversations,
           QList<ConversationId>{conversation});

  const QByteArray missingVersion = tlsPost(
      port, "/service/v1/membership", "{}", ca.first(), clientCert.first(),
      clientKey, QByteArray{});
  QVERIFY2(missingVersion.startsWith("HTTP/1.1 426 "),
           "an mTLS provider without the protocol-3 marker must be refused");
  const QByteArray oldVersion = tlsPost(
      port, "/service/v1/membership", "{}", ca.first(), clientCert.first(),
      clientKey, QByteArrayLiteral("2"));
  QVERIFY2(oldVersion.startsWith("HTTP/1.1 426 "),
           "an old provider protocol must not receive membership");

  const HistoryHash genesis{QByteArray(HistoryHash::ByteLength, '\0')};
  const Wire::Request request{conversation, NoSeq,
                              HistoryExpectation::verifyAgainst(genesis)};
  const auto requestBytes = Wire::encode(request);
  QVERIFY2(requestBytes.has_value(),
           "the provider history request did not encode");
  const QByteArray historyBody =
      QJsonDocument(
          QJsonObject{{QStringLiteral("frame"),
                       QString::fromLatin1(requestBytes->toBase64())}})
          .toJson(QJsonDocument::Compact);
  const QByteArray historyResponse =
      tlsPost(port, "/service/v1/history", historyBody, ca.first(),
              clientCert.first(), clientKey);
  QVERIFY2(historyResponse.startsWith("HTTP/1.1 200 "),
           "provider history request returned a non-success status");
  const auto historyFrame = Wire::decode(responseBody(historyResponse));
  QVERIFY2(historyFrame && std::holds_alternative<Wire::Events>(*historyFrame),
           "provider history did not return its existing Events frame");
  const Wire::Events page = std::get<Wire::Events>(*historyFrame);
  QCOMPARE(page.fromSeq, Seq{1});
  QCOMPARE(page.toSeq, Seq{2});
  QCOMPARE(page.events.size(), 2);

  const OperationBatch forwarded = OperationBatch::create(
      conversation,
      {RenameConversation{QStringLiteral("Changed through provider service")}});
  const auto submitBytes = Wire::encode(Wire::Submit{
      conversation, forwarded.batchId, forwarded.operations,
      Canonical::batchContentHash(conversation, forwarded.operations)});
  QVERIFY2(submitBytes.has_value(),
           "the immutable forwarded batch did not encode");
  const QByteArray submitBody =
      QJsonDocument(QJsonObject{{QStringLiteral("actor"), remoteActor.address},
                                {QStringLiteral("frame"),
                                 QString::fromLatin1(submitBytes->toBase64())}})
          .toJson(QJsonDocument::Compact);
  const QByteArray batchResponse =
      tlsPost(port, "/service/v1/batches", submitBody, ca.first(),
              clientCert.first(), clientKey);
  QVERIFY2(batchResponse.startsWith("HTTP/1.1 200 "),
           "provider batch request returned a non-success status");
  const QJsonDocument answer =
      QJsonDocument::fromJson(responseBody(batchResponse));
  QVERIFY2(answer.isObject() &&
               answer.object().contains(QStringLiteral("resolved")) &&
               answer.object().contains(QStringLiteral("events")),
           "accepted provider batch did not return its retained result and "
           "canonical events");
  const auto resolved = Wire::decode(QByteArray::fromBase64(
      answer.object().value(QStringLiteral("resolved")).toString().toLatin1()));
  QVERIFY2(resolved && std::holds_alternative<Wire::Resolved>(*resolved),
           "accepted provider batch result was not a Resolved frame");
  QCOMPARE(std::get<Wire::Resolved>(*resolved).batchId, forwarded.batchId);
  QCOMPARE(store.lastSeq(conversation), Seq{3});

  const QByteArray forgedActorBody =
      QJsonDocument(QJsonObject{{QStringLiteral("actor"),
                                 QStringLiteral("mallory@alpha.example")},
                                {QStringLiteral("frame"),
                                 QString::fromLatin1(submitBytes->toBase64())}})
          .toJson(QJsonDocument::Compact);
  const QByteArray forgedActorResponse =
      tlsPost(port, "/service/v1/batches", forgedActorBody, ca.first(),
              clientCert.first(), clientKey);
  const auto forgedFrame = Wire::decode(responseBody(forgedActorResponse));
  QVERIFY2(forgedFrame &&
               std::holds_alternative<Wire::RefusalFrame>(*forgedFrame),
           "a provider could assert an actor from a different provider domain");
  QCOMPARE(store.lastSeq(conversation), Seq{3});

  const QByteArray retryResponse =
      tlsPost(port, "/service/v1/batches", submitBody, ca.first(),
              clientCert.first(), clientKey);
  const QJsonDocument retry =
      QJsonDocument::fromJson(responseBody(retryResponse));
  QVERIFY2(retry.isObject(),
           "duplicate provider batch retry returned malformed JSON");
  QCOMPARE(retry.object().value(QStringLiteral("resolved")),
           answer.object().value(QStringLiteral("resolved")));
  QCOMPARE(retry.object().value(QStringLiteral("events")),
           answer.object().value(QStringLiteral("events")));
  QCOMPARE(store.lastSeq(conversation), Seq{3});

  QVERIFY2(trust.trust(QStringLiteral("alpha.example")),
           "client test policy could not trust the remote home domain");
  const QUrl endpoint(QStringLiteral("https://127.0.0.1:%1/service").arg(port));
  const Server::ProviderService discovered{
      Host{QStringLiteral("alpha.example")},
      QStringLiteral("wave-provider@alpha.example"), endpoint};
  Server::ProviderServiceClient consumer(Host{QStringLiteral("beta.example")},
                                         discovered, trust, clientCert.first(),
                                         clientKey, ca);
  QVERIFY2(!consumer.configurationError(),
           "provider service client rejected a valid discovered service");
  const auto [inventory, inventoryError] = awaitService<Wire::Membership>(
      [&consumer](auto callback) { consumer.membership(std::move(callback)); });
  QVERIFY2(inventory.has_value(), qPrintable(inventoryError));
  QCOMPARE(inventory->conversations, QList<ConversationId>{conversation});

  const auto [clientHistory, historyError] =
      awaitService<Wire::Frame>([&consumer, request](auto callback) {
        consumer.history(request, std::move(callback));
      });
  QVERIFY2(clientHistory.has_value(), qPrintable(historyError));
  QVERIFY2(std::holds_alternative<Wire::Events>(*clientHistory),
           "typed provider client rejected the valid complete history page");
  QCOMPARE(std::get<Wire::Events>(*clientHistory).events.size(), 3);

  const OperationBatch clientBatch = OperationBatch::create(
      conversation,
      {RenameConversation{QStringLiteral("Submitted by provider client")}});
  const Wire::Submit clientSubmit{
      conversation, clientBatch.batchId, clientBatch.operations,
      Canonical::batchContentHash(conversation, clientBatch.operations)};
  const auto [clientResult, clientError] =
      awaitService<Server::ProviderBatchResult>(
          [&consumer, remoteActor, clientSubmit](auto callback) {
            consumer.submit(remoteActor, clientSubmit, std::move(callback));
          });
  QVERIFY2(clientResult.has_value(), qPrintable(clientError));
  QVERIFY2(std::holds_alternative<Server::ProviderBatchResponse>(*clientResult),
           "typed provider client treated an accepted batch as a refusal");
  QCOMPARE(store.lastSeq(conversation), Seq{4});

  const QByteArray attachmentBytes("provider transfer\0with raw bytes",
                                   sizeof("provider transfer\0with raw bytes") - 1);
  const auto attachmentReference = AttachmentReference::fromBytes(
      QStringLiteral("application/octet-stream"), QStringLiteral("remote.bin"),
      attachmentBytes);
  QVERIFY2(attachmentReference.has_value(), "provider attachment metadata must be valid");
  const auto [staged, stageError] = awaitService<bool>([&](auto callback) {
    consumer.stageAttachment(conversation, *attachmentReference, attachmentBytes,
                             std::move(callback));
  });
  QVERIFY2(staged && *staged, qPrintable(stageError));

  TypedNode attachmentNode;
  attachmentNode.kind = TypedNodeKind::Attachment;
  attachmentNode.attachment = *attachmentReference;
  const BlockBody attachmentBody = BlockBody::fromNodes(
      BodyFormat::waveBlocksJson(), {attachmentNode});
  InsertBlock insert;
  insert.block = BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000a1")};
  insert.parentThread = ThreadId{QStringLiteral("root")};
  insert.positionIntent = InsertIntent::end();
  insert.body = attachmentBody.canonicalBody();
  insert.bodyFormat = BodyFormat::waveBlocksJson();
  const OperationBatch attachmentBatch = OperationBatch::create(
      conversation, {Operation{insert}});
  const Wire::Submit attachmentSubmit{
      conversation, attachmentBatch.batchId, attachmentBatch.operations,
      Canonical::batchContentHash(conversation, attachmentBatch.operations)};
  const auto [attachmentResult, attachmentSubmitError] =
      awaitService<Server::ProviderBatchResult>([&](auto callback) {
        consumer.submit(remoteActor, attachmentSubmit, std::move(callback));
      });
  QVERIFY2(attachmentResult.has_value(), qPrintable(attachmentSubmitError));
  QVERIFY(std::holds_alternative<Server::ProviderBatchResponse>(*attachmentResult));
  QCOMPARE(store.lastSeq(conversation), Seq{5});

  const auto [remoteDownload, downloadError] =
      awaitService<Server::ProviderAttachmentDownload>([&](auto callback) {
        consumer.fetchAttachment(conversation, attachmentReference->digest(),
                                 std::move(callback));
      });
  QVERIFY2(remoteDownload.has_value(), qPrintable(downloadError));
  QCOMPARE(remoteDownload->reference, *attachmentReference);
  QCOMPARE(remoteDownload->bytes, attachmentBytes);

  transport.setActor(homeActor);
  const OperationBatch revoke = OperationBatch::create(
      conversation, {Operation{RemoveParticipant{remoteActor}}});
  std::optional<QList<OperationOutcome>> revokeOutcomes;
  const auto revokeCapture = QObject::connect(
      &transport, &WaveTransport::batchResolved, &transport,
      [&revokeOutcomes, revoke](const ConversationId &, const QString &batchId,
                                const QList<OperationOutcome> &outcomes) {
        if (batchId == revoke.batchId)
          revokeOutcomes = outcomes;
      }, Qt::DirectConnection);
  transport.submit(revoke);
  QObject::disconnect(revokeCapture);
  transport.setActor(Actor{});
  QVERIFY2(revokeOutcomes && std::holds_alternative<Applied>(revokeOutcomes->first()),
           "the home could not revoke current provider entitlement");
  const auto [revokedAttachment, revokedAttachmentError] =
      awaitService<Server::ProviderAttachmentDownload>([&](auto callback) {
        consumer.fetchAttachment(conversation, attachmentReference->digest(),
                                 std::move(callback));
      });
  QVERIFY2(!revokedAttachment && !revokedAttachmentError.isEmpty(),
           "the home must refuse reads after provider membership is revoked");

  QVERIFY2(trust.revoke(QStringLiteral("alpha.example")),
           "provider service client trust revocation did not remove its entry");
  const auto [revokedInventory, revokedError] = awaitService<Wire::Membership>(
      [&consumer](auto callback) { consumer.membership(std::move(callback)); });
  QVERIFY2(
      !revokedInventory && revokedError.contains(QStringLiteral("revoked")),
      "provider service client sent another request after trust was revoked");
}

QTEST_GUILESS_MAIN(TestProviderService)
#include "tst_provider_service.moc"
