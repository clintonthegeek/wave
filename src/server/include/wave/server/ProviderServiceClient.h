// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/server/ProviderXmpp.h"
#include "wave/wire/Frames.h"

#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QSslKey>
#include <QUrl>

#include <functional>
#include <optional>
#include <variant>

class QNetworkAccessManager;

namespace Wave::Server {

struct ProviderBatchResponse {
  Wire::Resolved resolved;
  std::optional<Wire::Events> acceptedEvents;
};

using ProviderBatchResult =
    std::variant<Wire::RefusalFrame, ProviderBatchResponse>;

/// Typed asynchronous client for an XMPP-discovered provider service. It
/// authenticates the endpoint as the named home even when HTTPS resolves to a
/// different host, and checks complete history pages before returning them.
class ProviderServiceClient final : public QObject {
  Q_OBJECT
public:
  template <typename T>
  using Callback = std::function<void(std::optional<T>, QString)>;

  ProviderServiceClient(Host localProvider, ProviderService remoteService,
                        ProviderTrustPolicy &trust,
                        QSslCertificate clientCertificate, QSslKey clientKey,
                        QList<QSslCertificate> authorities,
                        QObject *parent = nullptr);
  ~ProviderServiceClient() override;

  std::optional<QString> configurationError() const {
    return m_configurationError;
  }
  void membership(Callback<Wire::Membership> callback);
  void history(const Wire::Request &request, Callback<Wire::Frame> callback);
  void submit(const Actor &actor, const Wire::Submit &submit,
              Callback<ProviderBatchResult> callback);

private:
  using BytesCallback = std::function<void(QByteArray, QString)>;
  void post(const QString &path, QByteArray body, BytesCallback callback);
  QUrl route(const QString &path) const;

  Host m_localProvider;
  ProviderService m_remoteService;
  ProviderTrustPolicy &m_trust;
  QSslCertificate m_clientCertificate;
  QSslKey m_clientKey;
  QList<QSslCertificate> m_authorities;
  QNetworkAccessManager *m_manager = nullptr;
  std::optional<QString> m_configurationError;
};

} // namespace Wave::Server
