// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QSet>
#include <QStringList>
#include <QSslCertificate>
#include <QUrl>
#include <QObject>

#include <functional>
#include <optional>

class QXmppClient;
class QXmppDiscoInfo;
class QXmppMessage;
class QXmppDiscoveryManager;

namespace Wave::Server
{

struct ProviderService
{
    Host home;
    QString account;
    QUrl endpoint;
};

struct ProviderInvitationNotice
{
    ConversationId conversation;
    Host home;
    Actor inviter;
    Actor invitee;
};

struct ProviderInvalidationNotice
{
    ConversationId conversation;
    Seq seq;
};

/// Default-deny allowlist for provider domains. XMPP authentication does not
/// populate this policy; an operator must explicitly trust each peer.
class ProviderTrustPolicy
{
public:
    bool trust(const QString &domain);
    bool revoke(const QString &domain);
    bool trusts(const QString &domain) const;
    QStringList trustedProviders() const;

private:
    QSet<QString> m_domains;
};

/// XMPP control plane for one provider identity. Wave data and authorization
/// remain on the provider service; this class only discovers peers and sends
/// the post-commit invitation notification.
class ProviderXmppControl final : public QObject
{
    Q_OBJECT

public:
    using DiscoveryCallback = std::function<void(std::optional<ProviderService>, QString)>;

    ProviderXmppControl(Host home, QUrl serviceEndpoint, QString password,
                        QString xmppHost = {}, quint16 xmppPort = 0,
                        QList<QSslCertificate> caCertificates = {},
                        QObject *parent = nullptr);
    ~ProviderXmppControl() override;

    std::optional<QString> configurationError() const;
    bool isConnected() const;
    QString account() const;
    void start();
    void stop();

    bool trustProvider(const QString &domain);
    bool revokeProvider(const QString &domain);
    bool trustsProvider(const QString &domain) const;
    ProviderTrustPolicy &trustPolicy() { return m_trust; }

    /// Sends advisory availability to a trusted provider's service account.
    /// The notification never grants membership or changes authorization.
    bool announceAvailability(const QString &domain, bool available);

    /// Requires an explicit trust entry. The callback receives either a
    /// service whose disco feature, account domain and endpoint form validate,
    /// or a local diagnostic. No weaker route is attempted.
    void discoverProvider(const QString &domain, DiscoveryCallback callback);

    /// Call only after the home has committed the matching AddParticipant.
    /// Returns whether the notice was accepted for asynchronous sending; it is
    /// never a membership grant or a delivery guarantee.
    bool sendCommittedInvitation(const ProviderInvitationNotice &notice);

    /// Sends an authenticated, payloadless hint to a trusted provider. The
    /// receiver must fetch from its own verified history frontier.
    bool sendInvalidationNotice(const QString &providerDomain,
                                const ProviderInvalidationNotice &notice);

    static QString serviceFeature();
    static QString serviceFormType();
    static QXmppDiscoInfo serviceDiscoInfo(const QUrl &endpoint);
    static std::optional<ProviderService> parseServiceDiscoInfo(
        const QString &account, const QXmppDiscoInfo &info);
    static QXmppMessage invitationMessage(const ProviderInvitationNotice &notice,
                                           const QString &senderAccount);
    static std::optional<ProviderInvitationNotice> parseInvitationMessage(
        const QXmppMessage &message, const Actor &intendedRecipient,
        const ProviderTrustPolicy &trust);
    static QXmppMessage invalidationMessage(const ProviderInvalidationNotice &notice,
                                             const QString &senderAccount,
                                             const QString &recipientAccount);
    static std::optional<ProviderInvalidationNotice> parseInvalidationMessage(
        const QXmppMessage &message, const QString &intendedRecipientAccount,
        const ProviderTrustPolicy &trust);

Q_SIGNALS:
    void providerConnected();
    void connectionError(const QString &detail);
    /// Availability is advisory and must never be used as an ACL decision.
    void peerAvailabilityChanged(const QString &bareJid, bool available);
    void invitationNoticeResult(const QString &recipient, bool accepted, const QString &error);
    void invalidationNoticeReceived(const QString &conversationId, qint64 seq);
    void invalidationNoticeResult(const QString &recipient, bool accepted, const QString &error);

private:
    Host m_home;
    QUrl m_endpoint;
    QString m_password;
    QString m_account;
    QString m_xmppHost;
    quint16 m_xmppPort = 0;
    QList<QSslCertificate> m_caCertificates;
    std::optional<QString> m_configurationError;
    ProviderTrustPolicy m_trust;
    QXmppClient *m_client = nullptr;
    QXmppDiscoveryManager *m_discovery = nullptr;
};

} // namespace Wave::Server
