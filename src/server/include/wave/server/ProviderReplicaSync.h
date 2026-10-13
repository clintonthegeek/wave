// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/EventStore.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/server/ProviderServiceClient.h"
#include "wave/server/ProviderXmpp.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <functional>

namespace Wave::Server {

/// Reconciles locally entitled provider replicas against their home services.
/// XMPP notices and the periodic timer only schedule reads; verified history
/// pages are the sole path that advances EventStore's durable frontier.
class ProviderReplicaSync final : public QObject {
  Q_OBJECT
public:
  using ForwardCallback =
      std::function<void(std::optional<ProviderBatchResult>, QString)>;
  using AttachmentStageCallback = std::function<void(bool, QString)>;
  using AttachmentFetchCallback =
      std::function<void(std::optional<ProviderAttachmentDownload>, QString)>;
  ProviderReplicaSync(Host localProvider, EventStore &replicas,
                      ProviderXmppControl &xmpp,
                      QSslCertificate clientCertificate, QSslKey clientKey,
                      QList<QSslCertificate> authorities,
                      int reconciliationIntervalMs = 60000,
                      QObject *parent = nullptr);

  /// Starts the periodic authoritative membership/history sweep. Call
  /// `reconcileNow` after login or an XMPP reconnect for immediate recovery.
  void start();
  void reconcileNow();
  bool currentlyEntitled(const ConversationId &conversation) const;
  bool canServeReplica(const ConversationId &conversation) const;
  void forward(const Actor &actor, const Wire::Submit &submit,
               ForwardCallback callback);
  void setAttachmentBlobStore(AttachmentBlobStore *attachments)
  { m_attachments = attachments; }
  void stageAttachment(const ConversationId &conversation,
                       const AttachmentReference &reference, const QByteArray &bytes,
                       AttachmentStageCallback callback);
  void fetchAttachment(const ConversationId &conversation, const QString &digest,
                       AttachmentFetchCallback callback);

Q_SIGNALS:
  void membershipRefreshed(const QString &home, const QList<Wave::ConversationId> &ids);
  void pageCommitted(const Wave::ConversationId &conversation, Wave::Seq through);
  void caughtUp(const Wave::ConversationId &conversation, Wave::Seq through);
  void syncFailed(const Wave::ConversationId &conversation, const QString &detail);

private:
  using ClientCallback = std::function<void(ProviderServiceClient *, QString)>;
  struct PendingDiscovery {
    QList<ClientCallback> callbacks;
  };

  void ensureClient(const QString &home, ClientCallback callback);
  void refreshHome(const QString &home);
  void requestPage(const ConversationId &conversation, const QString &home,
                  ProviderServiceClient *client);
  void finishSync(const ConversationId &conversation, const QString &home,
                  QString error = {});

  Host m_localProvider;
  EventStore &m_replicas;
  AttachmentBlobStore *m_attachments = nullptr;
  ProviderXmppControl &m_xmpp;
  QSslCertificate m_clientCertificate;
  QSslKey m_clientKey;
  QList<QSslCertificate> m_authorities;
  QTimer m_timer;
  QHash<QString, ProviderServiceClient *> m_clients;
  QHash<QString, PendingDiscovery> m_discoveries;
  QHash<QString, QSet<ConversationId>> m_entitled;
  QSet<ConversationId> m_syncing;
  QSet<ConversationId> m_syncAgain;
  QSet<ConversationId> m_quarantined;
};

} // namespace Wave::Server
