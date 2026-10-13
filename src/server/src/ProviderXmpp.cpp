// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ProviderXmpp.h"

#include <QXmppClient.h>
#include <QXmppConfiguration.h>
#include <QXmppDataForm.h>
#include <QXmppDiscoveryIq.h>
#include <QXmppDiscoveryManager.h>
#include <QXmppMessage.h>
#include <QXmppPresence.h>
#include <QXmppSendResult.h>
#include <QXmppTask.h>
#include <QXmppUtils.h>
#include <QXmppXmlElement.h>
#include <QRegularExpression>

#include <algorithm>
#include <limits>

namespace Wave::Server
{

namespace
{
const QString kProviderNamespace = QStringLiteral("urn:wave:provider:1");
const QString kServiceLocalpart = QStringLiteral("wave-provider");

class ProviderDiscoExtension final : public QXmppClientExtension
{
public:
    QStringList discoveryFeatures() const override
    {
        return {QStringLiteral("urn:wave:provider:1")};
    }
};

std::optional<QString> actorDomain(const QString &address)
{
    const qsizetype at = address.indexOf(QLatin1Char('@'));
    if (at <= 0 || at != address.lastIndexOf(QLatin1Char('@'))
        || address.contains(QLatin1Char('/')) || address.contains(QRegularExpression(QStringLiteral("[\\s\\x00-\\x1f\\x7f]"))))
        return std::nullopt;

    const QString localpart = address.left(at);
    // RFC 7622's localpart excludes these unescaped characters. The complete
    // XMPP stack performs stringprep on authenticated JIDs; persisted Wave
    // actors must arrive in the same bare, canonical form.
    if (localpart.isEmpty() || localpart.contains(QRegularExpression(QStringLiteral("[&'/:<>\"@]"))))
        return std::nullopt;

    const QString domain = address.mid(at + 1);
    const auto canonical = canonicalProviderDomain(domain);
    if (!canonical || *canonical != domain)
        return std::nullopt;
    return domain;
}

bool validConversationForHome(const ConversationId &conversation, const QString &home)
{
    const QStringList parts = conversation.value.split(QLatin1Char('@'));
    if (parts.size() != 2 || parts.at(1) != home || parts.at(0).size() != 32)
        return false;
    return std::all_of(parts.at(0).cbegin(), parts.at(0).cend(), [](QChar ch) {
        return (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'));
    });
}

bool validEndpoint(const QUrl &endpoint)
{
    return endpoint.isValid() && endpoint.scheme() == QStringLiteral("https")
        && !endpoint.host().isEmpty() && endpoint.userInfo().isEmpty()
        && endpoint.fragment().isEmpty();
}

QString serviceAccount(const QString &domain)
{
    return kServiceLocalpart + QLatin1Char('@') + domain;
}

} // namespace

bool ProviderTrustPolicy::trust(const QString &domain)
{
    const auto canonical = canonicalProviderDomain(domain);
    if (!canonical)
        return false;
    m_domains.insert(*canonical);
    return true;
}

bool ProviderTrustPolicy::revoke(const QString &domain)
{
    const auto canonical = canonicalProviderDomain(domain);
    return canonical && m_domains.remove(*canonical) > 0;
}

bool ProviderTrustPolicy::trusts(const QString &domain) const
{
    const auto canonical = canonicalProviderDomain(domain);
    return canonical && m_domains.contains(*canonical);
}

QStringList ProviderTrustPolicy::trustedProviders() const
{
    QStringList domains = m_domains.values();
    std::sort(domains.begin(), domains.end());
    return domains;
}

ProviderXmppControl::ProviderXmppControl(Host home, QUrl serviceEndpoint,
                                         QString password, QString xmppHost,
                                         quint16 xmppPort,
                                         QList<QSslCertificate> caCertificates,
                                         QObject *parent)
    : QObject(parent)
    , m_home(std::move(home))
    , m_endpoint(std::move(serviceEndpoint))
    , m_password(std::move(password))
    , m_xmppHost(std::move(xmppHost))
    , m_xmppPort(xmppPort)
    , m_caCertificates(std::move(caCertificates))
{
    const auto canonical = canonicalProviderDomain(m_home.domain);
    if (!canonical) {
        m_configurationError = QStringLiteral("provider home domain is invalid");
        return;
    }
    m_home.domain = *canonical;
    m_account = serviceAccount(m_home.domain);

    if (!validEndpoint(m_endpoint)) {
        m_configurationError = QStringLiteral("provider service endpoint must be an absolute HTTPS URI without userinfo or fragment");
        return;
    }
    if (m_password.isEmpty()) {
        m_configurationError = QStringLiteral("XMPP provider account password is empty");
        return;
    }

    m_client = new QXmppClient(this);
    m_discovery = m_client->findExtension<QXmppDiscoveryManager>();
    m_client->addNewExtension<ProviderDiscoExtension>();
    m_discovery->setIdentities({QXmppDiscoIdentity(QStringLiteral("collaboration"),
                                                   QStringLiteral("service"),
                                                   QStringLiteral("Wave Provider"))});
    m_discovery->setInfoForms({serviceDiscoInfo(m_endpoint).dataForms().first()});

    connect(m_client, &QXmppClient::errorOccurred, this,
            [this](const QXmppError &error) { Q_EMIT connectionError(error.description); });
    connect(m_client, &QXmppClient::connected, this,
            [this] { Q_EMIT providerConnected(); });

    connect(m_client, &QXmppClient::presenceReceived, this,
            [this](const QXmppPresence &presence) {
                const QString bare = presence.from().section(QLatin1Char('/'), 0, 0);
                const auto domain = actorDomain(bare);
                if (!domain || !m_trust.trusts(*domain))
                    return;
                Q_EMIT peerAvailabilityChanged(bare,
                                               presence.type() == QXmppPresence::Available);
            });
    connect(m_client, &QXmppClient::messageReceived, this,
            [this](const QXmppMessage &message) {
                const auto notice = parseInvalidationMessage(message, m_account, m_trust);
                if (notice)
                    Q_EMIT invalidationNoticeReceived(notice->conversation.value,
                                                      notice->seq.value);
            });
}

ProviderXmppControl::~ProviderXmppControl() = default;

std::optional<QString> ProviderXmppControl::configurationError() const
{
    return m_configurationError;
}

bool ProviderXmppControl::isConnected() const
{
    return m_client != nullptr && m_client->isConnected();
}

QString ProviderXmppControl::account() const
{
    return m_account;
}

bool ProviderXmppControl::trustProvider(const QString &domain)
{
    const auto canonical = canonicalProviderDomain(domain);
    return canonical && *canonical != m_home.domain && m_trust.trust(*canonical);
}

bool ProviderXmppControl::revokeProvider(const QString &domain)
{
    return m_trust.revoke(domain);
}

bool ProviderXmppControl::trustsProvider(const QString &domain) const
{
    return m_trust.trusts(domain);
}

bool ProviderXmppControl::announceAvailability(const QString &domain, bool available)
{
    const auto canonical = canonicalProviderDomain(domain);
    if (!canonical || *canonical == m_home.domain || !m_trust.trusts(*canonical)
        || m_client == nullptr || !isConnected())
        return false;

    QXmppPresence presence;
    presence.setTo(serviceAccount(*canonical));
    if (!available)
        presence.setType(QXmppPresence::Unavailable);
    m_client->send(std::move(presence));
    return true;
}

void ProviderXmppControl::start()
{
    if (m_client == nullptr || m_configurationError)
        return;

    QXmppConfiguration configuration;
    configuration.setJid(m_account);
    configuration.setPassword(m_password);
    if (!m_xmppHost.isEmpty())
        configuration.setHost(m_xmppHost);
    if (m_xmppPort != 0)
        configuration.setPort(m_xmppPort);
    if (!m_caCertificates.isEmpty())
        configuration.setCaCertificates(m_caCertificates);
    configuration.setStreamSecurityMode(QXmppConfiguration::TLSRequired);
    configuration.setIgnoreSslErrors(false);
    // QXmpp disables PLAIN by default. It is safe here only because TLS is
    // mandatory and certificate validation remains enabled.
    configuration.setDisabledSaslMechanisms({});
    configuration.setAutoReconnectionEnabled(true);
    m_client->connectToServer(configuration);
}

void ProviderXmppControl::stop()
{
    if (m_client != nullptr)
        m_client->disconnectFromServer();
}

void ProviderXmppControl::discoverProvider(const QString &domain, DiscoveryCallback callback)
{
    const auto canonical = canonicalProviderDomain(domain);
    if (!canonical || *canonical == m_home.domain || !m_trust.trusts(*canonical)) {
        callback(std::nullopt, QStringLiteral("provider domain is invalid or not trusted"));
        return;
    }
    if (m_discovery == nullptr || !isConnected()) {
        callback(std::nullopt, QStringLiteral("XMPP provider account is not connected"));
        return;
    }

    const QString account = serviceAccount(*canonical);
    m_discovery->info(account, {}, QXmppDiscoveryManager::CachePolicy::Strict)
        .then(this, [account, callback = std::move(callback)](auto result) mutable {
            if (const auto *error = std::get_if<QXmppError>(&result)) {
                callback(std::nullopt, error->description);
                return;
            }
            auto service = parseServiceDiscoInfo(account, std::get<QXmppDiscoInfo>(result));
            if (!service) {
                callback(std::nullopt, QStringLiteral("discovered entity is not a valid Wave provider service"));
                return;
            }
            callback(std::move(service), {});
        });
}

bool ProviderXmppControl::sendCommittedInvitation(const ProviderInvitationNotice &notice)
{
    if (m_client == nullptr || !isConnected()
        || notice.home.domain != m_home.domain
        || !validConversationForHome(notice.conversation, m_home.domain))
        return false;

    const auto inviterDomain = actorDomain(notice.inviter.address);
    const auto inviteeDomain = actorDomain(notice.invitee.address);
    if (!inviterDomain || *inviterDomain != m_home.domain || !inviteeDomain
        || (*inviteeDomain != m_home.domain && !m_trust.trusts(*inviteeDomain)))
        return false;

    QXmppMessage message = invitationMessage(notice, m_account);
    const QString recipient = notice.invitee.address;
    m_client->send(std::move(message)).then(this, [this, recipient](auto result) {
        if (const auto *error = std::get_if<QXmppError>(&result)) {
            Q_EMIT invitationNoticeResult(recipient, false, error->description);
        } else {
            Q_EMIT invitationNoticeResult(recipient, true, {});
        }
    });
    return true;
}

bool ProviderXmppControl::sendInvalidationNotice(
    const QString &providerDomain, const ProviderInvalidationNotice &notice)
{
    const auto canonical = canonicalProviderDomain(providerDomain);
    if (!canonical || *canonical == m_home.domain || !m_trust.trusts(*canonical)
        || m_client == nullptr || !isConnected() || notice.seq.value <= 0
        || !validConversationForHome(notice.conversation, m_home.domain))
        return false;

    const QString recipient = serviceAccount(*canonical);
    QXmppMessage message = invalidationMessage(notice, m_account, recipient);
    m_client->send(std::move(message)).then(this, [this, recipient](auto result) {
        if (const auto *error = std::get_if<QXmppError>(&result)) {
            Q_EMIT invalidationNoticeResult(recipient, false, error->description);
        } else {
            Q_EMIT invalidationNoticeResult(recipient, true, {});
        }
    });
    return true;
}

QString ProviderXmppControl::serviceFeature()
{
    return kProviderNamespace;
}

QString ProviderXmppControl::serviceFormType()
{
    return kProviderNamespace;
}

QXmppDiscoInfo ProviderXmppControl::serviceDiscoInfo(const QUrl &endpoint)
{
    QXmppDataForm form(QXmppDataForm::Result);
    form.appendField(QXmppDataForm::Field(QXmppDataForm::Field::HiddenField,
                                          QStringLiteral("FORM_TYPE"), kProviderNamespace));
    form.appendField(QXmppDataForm::Field(QXmppDataForm::Field::TextSingleField,
                                          QStringLiteral("endpoint"), endpoint.toString()));
    return QXmppDiscoInfo({},
                          {QXmppDiscoIdentity(QStringLiteral("collaboration"),
                                              QStringLiteral("service"),
                                              QStringLiteral("Wave Provider"))},
                          {serviceFeature()}, {form});
}

std::optional<ProviderService> ProviderXmppControl::parseServiceDiscoInfo(
    const QString &account, const QXmppDiscoInfo &info)
{
    if (account != account.trimmed() || account.contains(QLatin1Char('/'))
        || !account.startsWith(kServiceLocalpart + QLatin1Char('@')))
        return std::nullopt;
    const QString domain = account.mid(kServiceLocalpart.size() + 1);
    const auto canonical = canonicalProviderDomain(domain);
    if (!canonical || *canonical != domain || !info.features().contains(serviceFeature()))
        return std::nullopt;

    const bool hasIdentity = std::any_of(info.identities().cbegin(), info.identities().cend(),
                                         [](const QXmppDiscoIdentity &identity) {
                                             return identity.category() == QStringLiteral("collaboration")
                                                 && identity.type() == QStringLiteral("service");
                                         });
    if (!hasIdentity)
        return std::nullopt;

    const auto form = info.dataForm(serviceFormType());
    if (!form || form->type() != QXmppDataForm::Result || form->fields().size() != 2)
        return std::nullopt;
    const auto formType = form->field(QStringLiteral("FORM_TYPE"));
    const auto endpointField = form->field(QStringLiteral("endpoint"));
    if (!formType || formType->type() != QXmppDataForm::Field::HiddenField
        || formType->value().toString() != serviceFormType() || !endpointField
        || endpointField->type() != QXmppDataForm::Field::TextSingleField)
        return std::nullopt;

    const QUrl endpoint(endpointField->value().toString());
    if (!validEndpoint(endpoint))
        return std::nullopt;
    return ProviderService{Host{*canonical}, account, endpoint};
}

QXmppMessage ProviderXmppControl::invitationMessage(const ProviderInvitationNotice &notice,
                                                     const QString &senderAccount)
{
    QXmppMessage message(senderAccount, notice.invitee.address);
    message.setType(QXmppMessage::Headline);
    message.setBody({});
    QXmpp::Xml::Element invite(QStringLiteral("invite"), kProviderNamespace);
    invite.setAttribute(QStringLiteral("conversation"), notice.conversation.value);
    invite.setAttribute(QStringLiteral("home"), notice.home.domain);
    invite.setAttribute(QStringLiteral("inviter"), notice.inviter.address);
    message.extensions().add(std::move(invite));
    return message;
}

std::optional<ProviderInvitationNotice> ProviderXmppControl::parseInvitationMessage(
    const QXmppMessage &message, const Actor &intendedRecipient,
    const ProviderTrustPolicy &trust)
{
    if (message.type() != QXmppMessage::Headline || !message.body().isEmpty()
        || message.extensions().size() != 1
        || QXmppUtils::jidToBareJid(message.to()) != intendedRecipient.address)
        return std::nullopt;

    const auto invite = message.extensions().get<QXmpp::Xml::Element>();
    if (!invite || invite->tag() != QStringLiteral("invite")
        || invite->xmlns() != kProviderNamespace || !invite->text().isEmpty()
        || !invite->children().empty())
        return std::nullopt;

    QSet<QString> semanticAttributes;
    for (const auto &attribute : invite->attributes()) {
        if (attribute.name == QStringLiteral("xmlns")) {
            if (attribute.value != kProviderNamespace)
                return std::nullopt;
            continue;
        }
        semanticAttributes.insert(attribute.name);
    }
    if (semanticAttributes != QSet<QString>{QStringLiteral("conversation"),
                                            QStringLiteral("home"),
                                            QStringLiteral("inviter")})
        return std::nullopt;

    const auto conversationValue = invite->attribute(QStringLiteral("conversation"));
    const auto homeValue = invite->attribute(QStringLiteral("home"));
    const auto inviterValue = invite->attribute(QStringLiteral("inviter"));
    if (!conversationValue || !homeValue || !inviterValue)
        return std::nullopt;

    const QString conversationText = *conversationValue;
    const QString homeText = *homeValue;
    const QString inviterText = *inviterValue;
    const auto home = canonicalProviderDomain(homeText);
    const auto senderDomain = actorDomain(message.from());
    const auto inviter = actorDomain(inviterText);
    const auto recipientDomain = actorDomain(intendedRecipient.address);
    const ConversationId conversation{conversationText};
    if (!home || *home != homeText || !senderDomain || *senderDomain != *home
        || !inviter || *inviter != *home || !recipientDomain
        || !validConversationForHome(conversation, *home) || !trust.trusts(*home)
        || message.from() != serviceAccount(*home))
        return std::nullopt;

    return ProviderInvitationNotice{conversation, Host{*home}, Actor{inviterText},
                                    intendedRecipient};
}

QXmppMessage ProviderXmppControl::invalidationMessage(
    const ProviderInvalidationNotice &notice, const QString &senderAccount,
    const QString &recipientAccount)
{
    QXmppMessage message(senderAccount, recipientAccount);
    message.setType(QXmppMessage::Headline);
    message.setBody({});
    QXmpp::Xml::Element invalidate(QStringLiteral("invalidate"), kProviderNamespace);
    invalidate.setAttribute(QStringLiteral("conversation"), notice.conversation.value);
    invalidate.setAttribute(QStringLiteral("seq"), QString::number(notice.seq.value));
    message.extensions().add(std::move(invalidate));
    return message;
}

std::optional<ProviderInvalidationNotice> ProviderXmppControl::parseInvalidationMessage(
    const QXmppMessage &message, const QString &intendedRecipientAccount,
    const ProviderTrustPolicy &trust)
{
    if (message.type() != QXmppMessage::Headline || !message.body().isEmpty()
        || message.extensions().size() != 1
        || QXmppUtils::jidToBareJid(message.to()) != intendedRecipientAccount)
        return std::nullopt;

    const auto invalidate = message.extensions().get<QXmpp::Xml::Element>();
    if (!invalidate || invalidate->tag() != QStringLiteral("invalidate")
        || invalidate->xmlns() != kProviderNamespace || !invalidate->text().isEmpty()
        || !invalidate->children().empty())
        return std::nullopt;

    QSet<QString> semanticAttributes;
    for (const auto &attribute : invalidate->attributes()) {
        if (attribute.name == QStringLiteral("xmlns")) {
            if (attribute.value != kProviderNamespace)
                return std::nullopt;
            continue;
        }
        semanticAttributes.insert(attribute.name);
    }
    if (semanticAttributes != QSet<QString>{QStringLiteral("conversation"),
                                            QStringLiteral("seq")})
        return std::nullopt;

    const auto conversationValue = invalidate->attribute(QStringLiteral("conversation"));
    const auto seqValue = invalidate->attribute(QStringLiteral("seq"));
    if (!conversationValue || !seqValue)
        return std::nullopt;

    const QString conversationText = *conversationValue;
    const QString seqText = *seqValue;
    bool seqOk = false;
    const qulonglong parsedSeq = seqText.toULongLong(&seqOk, 10);
    if (!seqOk || parsedSeq == 0
        || parsedSeq > static_cast<qulonglong>(std::numeric_limits<qint64>::max())
        || QString::number(parsedSeq) != seqText)
        return std::nullopt;

    const ConversationId conversation{conversationText};
    const QString sender = QXmppUtils::jidToBareJid(message.from());
    const auto home = actorDomain(sender);
    const auto recipientDomain = actorDomain(intendedRecipientAccount);
    if (!home || !recipientDomain || serviceAccount(*recipientDomain) != intendedRecipientAccount
        || message.from() != serviceAccount(*home)
        || !validConversationForHome(conversation, *home) || !trust.trusts(*home))
        return std::nullopt;

    return ProviderInvalidationNotice{conversation, Seq{static_cast<qint64>(parsedSeq)}};
}

} // namespace Wave::Server
