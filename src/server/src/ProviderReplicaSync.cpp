// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderReplicaSync.h"

#include <QPointer>
#include <QTimer>

namespace Wave::Server {

ProviderReplicaSync::ProviderReplicaSync(
    Host localProvider, EventStore &replicas, ProviderXmppControl &xmpp,
    QSslCertificate clientCertificate, QSslKey clientKey,
    QList<QSslCertificate> authorities, int reconciliationIntervalMs,
    QObject *parent)
    : QObject(parent), m_localProvider(std::move(localProvider)),
      m_replicas(replicas), m_xmpp(xmpp),
      m_clientCertificate(std::move(clientCertificate)),
      m_clientKey(std::move(clientKey)), m_authorities(std::move(authorities)) {
  m_timer.setInterval(qMax(1000, reconciliationIntervalMs));
  connect(&m_timer, &QTimer::timeout, this,
          &ProviderReplicaSync::reconcileNow);
  connect(&m_xmpp, &ProviderXmppControl::providerConnected, this,
          &ProviderReplicaSync::reconcileNow);
  connect(&m_xmpp, &ProviderXmppControl::invalidationNoticeReceived, this,
          [this](const QString &id, qint64) {
            const ConversationId conversation{id};
            const QString home = conversation.hostSuffix();
            if (!currentlyEntitled(conversation)) {
              refreshHome(home);
              return;
            }
            ensureClient(home, [this, conversation, home](ProviderServiceClient *client,
                                                          QString error) {
              if (client == nullptr) {
                Q_EMIT syncFailed(conversation, error);
                return;
              }
              requestPage(conversation, home, client);
            });
          });
}

void ProviderReplicaSync::start() {
  if (!m_timer.isActive())
    m_timer.start();
  reconcileNow();
}

bool ProviderReplicaSync::currentlyEntitled(
    const ConversationId &conversation) const {
  return m_entitled.value(conversation.hostSuffix()).contains(conversation);
}

bool ProviderReplicaSync::canServeReplica(
    const ConversationId &conversation) const {
  return currentlyEntitled(conversation) && !m_quarantined.contains(conversation);
}

void ProviderReplicaSync::stageAttachment(
    const ConversationId &conversation, const AttachmentReference &reference,
    const QByteArray &bytes, AttachmentStageCallback callback) {
  const QString home = conversation.hostSuffix();
  if (!canServeReplica(conversation)) {
    callback(false, QStringLiteral("remote conversation is not an authorized replica"));
    return;
  }
  QPointer<ProviderReplicaSync> self(this);
  ensureClient(home, [self, conversation, reference, bytes,
                      callback = std::move(callback)](ProviderServiceClient *client,
                                                       QString error) mutable {
    if (!self)
      return;
    if (client == nullptr) {
      callback(false, error);
      return;
    }
    client->stageAttachment(conversation, reference, bytes,
        [self, conversation, callback = std::move(callback)](
            std::optional<bool> staged, QString stageError) mutable {
          if (!self)
            return;
          if (!self->canServeReplica(conversation)) {
            callback(false, QStringLiteral("remote conversation entitlement was revoked"));
            return;
          }
          callback(staged.value_or(false), std::move(stageError));
        });
  });
}

void ProviderReplicaSync::fetchAttachment(
    const ConversationId &conversation, const QString &digest,
    AttachmentFetchCallback callback) {
  const QString home = conversation.hostSuffix();
  if (!canServeReplica(conversation) || m_attachments == nullptr) {
    callback(std::nullopt, QStringLiteral("remote attachment read is unavailable"));
    return;
  }
  QPointer<ProviderReplicaSync> self(this);
  ensureClient(home, [self, conversation, digest,
                      callback = std::move(callback)](ProviderServiceClient *client,
                                                       QString error) mutable {
    if (!self)
      return;
    if (client == nullptr) {
      callback(std::nullopt, error);
      return;
    }
    client->fetchAttachment(conversation, digest,
        [self, conversation, callback = std::move(callback)](
            std::optional<ProviderAttachmentDownload> downloaded,
            QString downloadError) mutable {
          if (!self)
            return;
          if (!self->canServeReplica(conversation)) {
            callback(std::nullopt, QStringLiteral("remote conversation entitlement was revoked"));
            return;
          }
          if (!downloaded) {
            callback(std::nullopt, std::move(downloadError));
            return;
          }
          if (const auto failure = self->m_attachments->stage(
                  downloaded->reference, downloaded->bytes)) {
            callback(std::nullopt, failure->reason);
            return;
          }
          if (const auto failure = self->m_attachments->promote(downloaded->reference)) {
            callback(std::nullopt, failure->reason);
            return;
          }
          callback(std::move(downloaded), {});
        });
  });
}

void ProviderReplicaSync::forward(const Actor &actor, const Wire::Submit &submit,
                                  ForwardCallback callback) {
  const QString home = submit.conversation.hostSuffix();
  ConversationId entitledConversation = submit.conversation;
  if (!currentlyEntitled(entitledConversation) && !submit.operations.isEmpty()) {
    const auto *create = std::get_if<CreateConversation>(&submit.operations.first());
    if (create && create->anchor && create->conversation == submit.conversation
        && create->host.domain == home
        && create->anchor->conversation.hostSuffix() == home
        && create->anchor->conversation != submit.conversation) {
      entitledConversation = create->anchor->conversation;
    }
  }
  if (!currentlyEntitled(entitledConversation) ||
      m_quarantined.contains(entitledConversation)) {
    callback(std::nullopt,
             QStringLiteral("remote conversation is not an authorized replica"));
    return;
  }
  ensureClient(home, [this, actor, submit, home,
                      callback = std::move(callback)](
                         ProviderServiceClient *client, QString error) mutable {
    if (client == nullptr) {
      callback(std::nullopt, error);
      return;
    }
    client->submit(actor, submit,
        [this, conversation = submit.conversation, home,
         callback = std::move(callback)](
            std::optional<ProviderBatchResult> result, QString submitError) mutable {
          if (!result || !submitError.isEmpty()) {
            callback(std::move(result), std::move(submitError));
            return;
          }
          auto *response = std::get_if<ProviderBatchResponse>(&*result);
          if (response == nullptr || !response->acceptedEvents) {
            callback(std::move(result), {});
            return;
          }
          const Wire::Events accepted = *response->acceptedEvents;
          const StoreResult stored = m_replicas.ingestDelivered(accepted.events);
          const auto *applied = std::get_if<Applied>(&stored);
          if (applied != nullptr && applied->seq == accepted.toSeq) {
            Q_EMIT pageCommitted(conversation, applied->seq);
            callback(std::move(result), {});
            return;
          }

          // Another home commit may have landed between our held frontier and
          // this accepted batch. The response remains uncertain to the caller
          // until a verified history read fills that gap; retrying its exact
          // batch id is safe because the home retains the original receipt.
          auto completed = std::make_shared<bool>(false);
          auto caughtConnection =
              std::make_shared<QMetaObject::Connection>();
          auto failedConnection =
              std::make_shared<QMetaObject::Connection>();
          auto finish = std::make_shared<ForwardCallback>(std::move(callback));
          *caughtConnection = connect(
              this, &ProviderReplicaSync::caughtUp, this,
              [this, conversation, accepted, result = std::move(result),
               completed, caughtConnection, failedConnection,
               finish](const ConversationId &caught, Seq through) mutable {
                if (*completed || caught != conversation ||
                    through < accepted.toSeq)
                  return;
                *completed = true;
                disconnect(*caughtConnection);
                disconnect(*failedConnection);
                (*finish)(std::move(result), {});
              });
          *failedConnection = connect(
              this, &ProviderReplicaSync::syncFailed, this,
              [conversation, completed, caughtConnection, failedConnection,
               finish](const ConversationId &failed, const QString &reason) mutable {
                if (*completed || failed != conversation)
                  return;
                *completed = true;
                disconnect(*caughtConnection);
                disconnect(*failedConnection);
                (*finish)(std::nullopt, reason);
              });
          requestPage(conversation, home, m_clients.value(home));
        });
  });
}

void ProviderReplicaSync::reconcileNow() {
  const QStringList trusted = m_xmpp.trustPolicy().trustedProviders();
  const QSet<QString> trustedSet(trusted.cbegin(), trusted.cend());
  for (auto it = m_entitled.begin(); it != m_entitled.end();) {
    if (!trustedSet.contains(it.key())) {
      const QString home = it.key();
      it = m_entitled.erase(it);
      Q_EMIT membershipRefreshed(home, {});
    } else {
      ++it;
    }
  }
  for (const QString &home : trusted)
    refreshHome(home);
}

void ProviderReplicaSync::ensureClient(const QString &home,
                                       ClientCallback callback) {
  if (ProviderServiceClient *client = m_clients.value(home)) {
    callback(client, {});
    return;
  }
  auto pending = m_discoveries.find(home);
  if (pending != m_discoveries.end()) {
    pending->callbacks.append(std::move(callback));
    return;
  }
  m_discoveries.insert(home, PendingDiscovery{{std::move(callback)}});
  QPointer<ProviderReplicaSync> self(this);
  m_xmpp.discoverProvider(home,
      [self, home](std::optional<ProviderService> service, QString error) {
        if (!self)
          return;
        QList<ClientCallback> callbacks =
            self->m_discoveries.take(home).callbacks;
        ProviderServiceClient *client = nullptr;
        if (service) {
          client = new ProviderServiceClient(
              self->m_localProvider, *service, self->m_xmpp.trustPolicy(),
              self->m_clientCertificate, self->m_clientKey,
              self->m_authorities, self);
          if (const auto failure = client->configurationError()) {
            error = *failure;
            client->deleteLater();
            client = nullptr;
          } else {
            self->m_clients.insert(home, client);
          }
        }
        for (auto &pendingCallback : callbacks)
          pendingCallback(client, error);
      });
}

void ProviderReplicaSync::refreshHome(const QString &home) {
  if (home == m_localProvider.domain || !m_xmpp.trustPolicy().trusts(home))
    return;
  ensureClient(home, [this, home](ProviderServiceClient *client, QString error) {
    if (client == nullptr)
      return; // The timer retries transient discovery/service failures.
    client->membership([this, home](std::optional<Wire::Membership> membership,
                                    QString membershipError) {
      if (!membership)
        return; // Preserve the last known set; network failure is not revocation.
      QSet<ConversationId> current;
      for (const ConversationId &conversation : membership->conversations)
        current.insert(conversation);
      m_entitled.insert(home, current);
      Q_EMIT membershipRefreshed(home, membership->conversations);
      for (const ConversationId &conversation : membership->conversations)
        ensureClient(home, [this, conversation, home](ProviderServiceClient *service,
                                                       QString error) {
          if (service == nullptr) {
            Q_EMIT syncFailed(conversation, error);
            return;
          }
          requestPage(conversation, home, service);
        });
    });
  });
}

void ProviderReplicaSync::requestPage(const ConversationId &conversation,
                                      const QString &home,
                                      ProviderServiceClient *client) {
  if (!currentlyEntitled(conversation))
    return;
  if (m_quarantined.contains(conversation))
    return;
  if (m_syncing.contains(conversation)) {
    m_syncAgain.insert(conversation);
    return;
  }
  m_syncing.insert(conversation);

  const Seq frontier = m_replicas.lastSeq(conversation);
  const auto hash = m_replicas.historyHashAt(conversation, frontier);
  if (!hash || m_replicas.historyBreakpoint(conversation)) {
    finishSync(conversation, home,
               QStringLiteral("local replica does not have a verified frontier"));
    return;
  }
  Wire::Request request;
  request.conversation = conversation;
  request.afterSeq = frontier;
  request.history = HistoryExpectation::verifyAgainst(*hash);
  client->history(request,
      [this, conversation, home, client](std::optional<Wire::Frame> frame,
                                        QString error) {
        if (!currentlyEntitled(conversation) ||
            !m_xmpp.trustPolicy().trusts(home)) {
          finishSync(conversation, home,
                     QStringLiteral("replica entitlement changed during history request"));
          return;
        }
        if (!frame) {
          finishSync(conversation, home, error);
          return;
        }
        if (const auto *page = std::get_if<Wire::Events>(&*frame)) {
          if (page->events.isEmpty()) {
            finishSync(conversation, home);
            return;
          }
          const StoreResult result = m_replicas.ingestDelivered(page->events);
          const auto *applied = std::get_if<Applied>(&result);
          if (applied == nullptr || applied->seq != page->toSeq) {
            const auto *failure = std::get_if<Failed>(&result);
            finishSync(conversation, home,
                       failure ? failure->reason
                               : QStringLiteral("replica page did not commit through its endpoint"));
            return;
          }
          Q_EMIT pageCommitted(conversation, applied->seq);
          QTimer::singleShot(0, this, [this, conversation, home, client] {
            m_syncing.remove(conversation);
            requestPage(conversation, home, client);
          });
          return;
        }
        if (std::holds_alternative<Wire::HistoryMismatchFrame>(*frame)) {
          m_quarantined.insert(conversation);
          finishSync(conversation, home,
                     QStringLiteral("home history differs at the local verified frontier"));
        } else {
          m_entitled[home].remove(conversation);
          Q_EMIT membershipRefreshed(home, m_entitled[home].values());
          finishSync(conversation, home,
                     QStringLiteral("home refused the authorized replica history read"));
        }
      });
}

void ProviderReplicaSync::finishSync(const ConversationId &conversation,
                                     const QString &home, QString error) {
  m_syncing.remove(conversation);
  if (!error.isEmpty())
    Q_EMIT syncFailed(conversation, error);
  else
    Q_EMIT caughtUp(conversation, m_replicas.lastSeq(conversation));
  if (m_syncAgain.remove(conversation) && currentlyEntitled(conversation))
    refreshHome(home);
}

} // namespace Wave::Server
