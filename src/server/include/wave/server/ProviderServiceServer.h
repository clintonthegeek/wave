// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/EventStore.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/LocalTransport.h"
#include "wave/server/ProviderXmpp.h"

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QSslKey>

class QSslSocket;
class QTcpServer;

namespace Wave::Server {

/// Mutually authenticated HTTPS service for provider inventory, history and
/// batch forwarding. It uses the same store and transport as local clients.
class ProviderServiceServer final : public QObject {
  Q_OBJECT
public:
  ProviderServiceServer(EventStore &store, LocalTransport &transport, Host home,
                        ProviderTrustPolicy &trust, QString basePath = {},
                        QObject *parent = nullptr);

  std::optional<Failed>
  listen(quint16 port, const QSslCertificate &certificate,
         const QSslKey &privateKey,
         const QList<QSslCertificate> &clientAuthorities,
         quint16 *boundPort = nullptr,
         const QHostAddress &address = QHostAddress::AnyIPv4);
  void stopListening();
  void setAttachmentBlobStore(AttachmentBlobStore *attachments) { m_attachments = attachments; }
  /// Test-only feature opt-in before protocol-3 coordinated release.
  void enableAttachmentTestMode(bool enabled) { m_attachmentTestMode = enabled; }
  quint16 port() const { return m_port; }

private:
  void onNewConnection();
  void onEncrypted();
  void onReadyRead();
  void onDisconnected();
  void process(QSslSocket *socket, const QByteArray &request, const QByteArray &contentType);
  void respond(QSslSocket *socket, int status, QByteArray body);
  void respondBytes(QSslSocket *socket, int status, QByteArray body,
                    const AttachmentReference &reference);
  std::optional<QString> peerDomain(const QSslSocket *socket) const;

  EventStore &m_store;
  LocalTransport &m_transport;
  Host m_home;
  ProviderTrustPolicy &m_trust;
  AttachmentBlobStore *m_attachments = nullptr;
  bool m_attachmentTestMode = false;
  QString m_basePath;
  QTcpServer *m_server = nullptr;
  quint16 m_port = 0;
  QSslCertificate m_certificate;
  QSslKey m_privateKey;
  QList<QSslCertificate> m_clientAuthorities;
  QHash<QSslSocket *, QByteArray> m_input;
};

} // namespace Wave::Server
