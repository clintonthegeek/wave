// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/SocketServer.h"
#include "wave/server/ProviderReplicaSync.h"
#include "wave/EventSearchIndex.h"

#include "wave/wire/Frames.h"

#include <QDateTime>
#include <QPointer>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QSslSocket>

namespace Wave::Server
{

namespace
{
constexpr std::chrono::seconds kSessionLifetime{std::chrono::hours(24)};
const QList<int> kSupportedProtocols{3};

std::optional<int> selectProtocol(const Wire::Hello::Offer &offer)
{
    if (!offer.present || !offer.supportedProtocols.contains(3)
        || !offer.documentAdapters.contains(QStringLiteral("wdlt1"))
        || !offer.documentAdapters.contains(QStringLiteral("wpos2")))
        return std::nullopt;
    return 3;
}
}

SocketServer::SocketServer(EventStore &store, UserStore &users, LocalTransport &transport,
                           QString homeDomain, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_users(users)
    , m_transport(transport)
    , m_homeDomain(std::move(homeDomain))
{
    if (const auto canonical = canonicalProviderDomain(m_homeDomain))
        m_homeDomain = *canonical;
    m_transport.setActor(Actor{});
    connect(&m_transport, &WaveTransport::batchResolved, this, &SocketServer::onBatchResolved);
    m_draftTimer.setSingleShot(true);
    connect(&m_draftTimer, &QTimer::timeout, this, &SocketServer::flushDrafts);
}

SocketServer::~SocketServer()
{
    stopListening();
    for (Peer *peer : m_peers) {
        peer->socket->deleteLater();
        delete peer;
    }
    m_peers.clear();
}

std::optional<Failed> SocketServer::listen(quint16 port, quint16 *boundPort)
{
    const auto canonicalHome = canonicalProviderDomain(m_homeDomain);
    if (!canonicalHome) {
        return Failed{QStringLiteral("configured provider domain is invalid"), false};
    }
    for (const ConversationId &conversation : m_store.conversations()) {
        // Federation stores retain remote replicas across restart. Their read/write
        // routes remain gated by the synchronizer's current entitlement inventory.
        if (!isHomeConversation(conversation) && m_providerReplicaSync == nullptr) {
            return Failed{QStringLiteral("event store contains a conversation for another provider"), false};
        }
    }

    auto *server = new QWebSocketServer(QStringLiteral("wave"), QWebSocketServer::NonSecureMode, this);
    if (!server->listen(QHostAddress::LocalHost, port)) {
        const QString reason = QStringLiteral("cannot listen on port %1: %2")
                                   .arg(port)
                                   .arg(server->errorString());
        delete server;
        return Failed{reason, true};
    }

    m_port = server->serverPort();
    if (boundPort != nullptr)
        *boundPort = m_port;

    connect(server, &QWebSocketServer::newConnection, this, &SocketServer::onNewConnection);
    return std::nullopt;
}

std::optional<Failed> SocketServer::listenSecure(const QHostAddress &address, quint16 port,
                                                 const QList<QSslCertificate> &certificateChain,
                                                 const QSslKey &privateKey,
                                                 quint16 *boundPort)
{
    if (certificateChain.isEmpty() || certificateChain.first().isNull() || privateKey.isNull())
        return Failed{QStringLiteral("TLS certificate and private key are required"), false};
    if (!QSslSocket::supportsSsl())
        return Failed{QStringLiteral("TLS is unavailable in this Qt build"), false};
    const auto canonicalHome = canonicalProviderDomain(m_homeDomain);
    if (!canonicalHome)
        return Failed{QStringLiteral("configured provider domain is invalid"), false};
    for (const ConversationId &conversation : m_store.conversations()) {
        if (!isHomeConversation(conversation) && m_providerReplicaSync == nullptr)
            return Failed{QStringLiteral("event store contains a conversation for another provider"), false};
    }
    auto *server = new QWebSocketServer(QStringLiteral("wave"), QWebSocketServer::SecureMode, this);
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setLocalCertificateChain(certificateChain);
    tls.setPrivateKey(privateKey);
    tls.setPeerVerifyMode(QSslSocket::VerifyNone);
    server->setSslConfiguration(tls);
    if (!server->listen(address, port)) {
        const QString reason = QStringLiteral("cannot listen securely on %1:%2: %3")
                                   .arg(address.toString()).arg(port).arg(server->errorString());
        delete server;
        return Failed{reason, true};
    }
    m_port = server->serverPort();
    if (boundPort != nullptr)
        *boundPort = m_port;
    connect(server, &QWebSocketServer::newConnection, this, &SocketServer::onNewConnection);
    return std::nullopt;
}

void SocketServer::setProviderXmppControl(ProviderXmppControl *control)
{
    m_providerXmpp = control;
}

void SocketServer::setProviderReplicaSync(ProviderReplicaSync *sync)
{
    m_providerReplicaSync = sync;
    if (sync == nullptr)
        return;
    connect(sync, &ProviderReplicaSync::pageCommitted, this,
            [this](const ConversationId &conversation, Seq) {
                deliverToSubscribers(conversation);
                for (Peer *peer : m_peers)
                    announceMembership(*peer);
            });
    connect(sync, &ProviderReplicaSync::membershipRefreshed, this,
            [this, sync](const QString &, const QList<ConversationId> &) {
                for (Peer *peer : m_peers) {
                    for (auto it = peer->subscriptions.begin();
                         it != peer->subscriptions.end();) {
                        if (!isHomeConversation(*it) && !sync->canServeReplica(*it))
                            it = peer->subscriptions.erase(it);
                        else
                            ++it;
                    }
                    announceMembership(*peer);
                }
            });
    connect(sync, &ProviderReplicaSync::syncFailed, this,
            [this, sync](const ConversationId &conversation, const QString &) {
                if (sync->canServeReplica(conversation))
                    return;
                for (Peer *peer : m_peers) {
                    peer->subscriptions.remove(conversation);
                    announceMembership(*peer);
                }
            });
}

void SocketServer::stopListening()
{
    for (QObject *child : children()) {
        if (auto *server = qobject_cast<QWebSocketServer *>(child)) {
            server->close();
            server->deleteLater();
        }
    }
}

int SocketServer::connectionCount() const
{
    return m_peers.size();
}

void SocketServer::onNewConnection()
{
    auto *server = qobject_cast<QWebSocketServer *>(sender());
    if (server == nullptr)
        return;

    while (QWebSocket *socket = server->nextPendingConnection()) {
        // Reject oversized WebSocket messages while Qt is still receiving them; checking only
        // `binaryMessageReceived` would allocate an attacker-controlled payload before applying
        // the attachment limit.
        socket->setMaxAllowedIncomingFrameSize(AttachmentReference::MaximumBytes);
        socket->setMaxAllowedIncomingMessageSize(AttachmentReference::MaximumBytes);
        auto *peer = new Peer;
        peer->socket = socket;
        m_peers.append(peer);

        connect(socket, &QWebSocket::textMessageReceived, this,
                &SocketServer::onTextMessageReceived);
        connect(socket, &QWebSocket::binaryMessageReceived, this,
                &SocketServer::onBinaryMessageReceived);
        connect(socket, &QWebSocket::disconnected, this, &SocketServer::onDisconnected);
    }
}

void SocketServer::onDisconnected()
{
    auto *socket = qobject_cast<QWebSocket *>(sender());
    for (int i = 0; i < m_peers.size(); ++i) {
        if (m_peers.at(i)->socket == socket) {
            Peer *peer = m_peers.at(i);
            // Tell the others before the peer is gone, or the withdraw has
            // nobody left who remembers which previews were on screen.
            withdrawLiveDrafts(*peer);
            m_peers.removeAt(i);
            peer->socket->deleteLater();
            delete peer;
            return;
        }
    }
}

void SocketServer::setAttachmentBlobStore(AttachmentBlobStore *attachments)
{
    m_attachments = attachments;
}

void SocketServer::send(Peer &peer, const Wire::Frame &frame)
{
    const auto bytes = Wire::encode(frame);
    if (!bytes.has_value())
        return;
    peer.socket->sendTextMessage(QString::fromUtf8(*bytes));
}

void SocketServer::sendRefusal(Peer &peer, const QString &detail)
{
    // The detail goes to the server's log and never onto the wire. §7.3 is not a style
    // preference: a refusal that says "you are not a member" is a disclosure of who is.
    Q_EMIT refusedFrame(detail);
    send(peer, Wire::RefusalFrame{});
}

void SocketServer::onTextMessageReceived(const QString &message)
{
    auto *socket = qobject_cast<QWebSocket *>(sender());
    Peer *found = nullptr;
    for (Peer *peer : m_peers) {
        if (peer->socket == socket) {
            found = peer;
            break;
        }
    }
    if (found == nullptr)
        return;
    Peer &peer = *found;
    if (peer.pendingAttachmentUpload) {
        sendRefusal(peer, QStringLiteral("expected binary attachment payload"));
        peer.pendingAttachmentUpload.reset();
        peer.socket->close();
        return;
    }

    const auto decoded = Wire::decode(message.toUtf8());
    if (!decoded.has_value()) {
        // A frame this build cannot read is a peer that is not speaking this protocol. It is
        // not "unauthorised" — treating it as a refusal would be a lie about what happened, and
        // a lie in a security-relevant branch is how real defects hide.
        sendRefusal(peer, QStringLiteral("unreadable frame"));
        peer.socket->close();
        return;
    }

    const Wire::FrameType type = Wire::frameTypeOf(*decoded);
    if (Wire::frameSentByClient(type) != true) {
        // The client sent the server a server frame. Refused **and the connection closed**,
        // because there is no legitimate continuation: a peer that sends the server's own frames
        // is not speaking this protocol and will not start doing so.
        sendRefusal(peer, QStringLiteral("frame %1 is not a client frame")
                             .arg(Wire::frameTypeId(type)));
        peer.socket->close();
        return;
    }

    // `hello` and `auth` are the only frames an unauthenticated peer may send, and they are
    // the only ones that *do* something without a session.
    if (!peer.actor.has_value()) {
        if (const auto *hello = std::get_if<Wire::Hello>(&*decoded)) {
            handleHello(peer, *hello);
            return;
        }
        if (const auto *auth = std::get_if<Wire::Auth>(&*decoded)) {
            handleAuth(peer, *auth);
            return;
        }
        if (const auto *robotHello = std::get_if<Wire::RobotHello>(&*decoded)) {
            handleRobotHello(peer, *robotHello);
            return;
        }
        // Closed as well as refused. A peer with no session has nothing it may say, so leaving
        // the socket open would only invite it to keep talking.
        sendRefusal(peer, QStringLiteral("frame %1 before a session").arg(Wire::frameTypeId(type)));
        peer.socket->close();
        return;
    }

    if (const auto *submit = std::get_if<Wire::Submit>(&*decoded)) {
        handleSubmit(peer, *submit);
    } else if (const auto *request = std::get_if<Wire::Request>(&*decoded)) {
        handleRequest(peer, *request);
    } else if (const auto *subscribe = std::get_if<Wire::Subscribe>(&*decoded)) {
        handleSubscribe(peer, *subscribe);
    } else if (const auto *unsubscribe = std::get_if<Wire::Unsubscribe>(&*decoded)) {
        handleUnsubscribe(peer, unsubscribe->conversation);
    } else if (const auto *publish = std::get_if<Wire::PublishDraft>(&*decoded)) {
        handlePublishDraft(peer, *publish);
    } else if (const auto *withdraw = std::get_if<Wire::WithdrawDraft>(&*decoded)) {
        handleWithdrawDraft(peer, *withdraw);
    } else if (const auto *upload = std::get_if<Wire::UploadAttachment>(&*decoded)) {
        handleUploadAttachment(peer, *upload);
    } else if (const auto *download = std::get_if<Wire::DownloadAttachment>(&*decoded)) {
        handleDownloadAttachment(peer, *download);
    } else if (const auto *search = std::get_if<Wire::SearchRequestFrame>(&*decoded)) {
        handleSearch(peer, *search);
    } else {
        sendRefusal(peer, QStringLiteral("unhandled client frame %1")
                             .arg(Wire::frameTypeId(type)));
    }
}

void SocketServer::onBinaryMessageReceived(const QByteArray &message)
{
    auto *socket = qobject_cast<QWebSocket *>(sender());
    Peer *found = nullptr;
    for (Peer *peer : m_peers) {
        if (peer->socket == socket) {
            found = peer;
            break;
        }
    }
    if (found == nullptr)
        return;
    Peer &peer = *found;
    if (!peer.actor || !peer.pendingAttachmentUpload || m_attachments == nullptr
        || message.size() > AttachmentReference::MaximumBytes) {
        sendRefusal(peer, QStringLiteral("unexpected or oversized attachment payload"));
        peer.pendingAttachmentUpload.reset();
        peer.socket->close();
        return;
    }
    const Wire::UploadAttachment upload = *peer.pendingAttachmentUpload;
    peer.pendingAttachmentUpload.reset();
    if (!isHomeConversation(upload.conversation)) {
        if (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(upload.conversation)) {
            sendRefusal(peer, QStringLiteral("remote attachment conversation is unavailable"));
            return;
        }
        QPointer<SocketServer> self(this);
        QPointer<QWebSocket> clientSocket(peer.socket);
        m_providerReplicaSync->stageAttachment(
            upload.conversation, upload.reference, message,
            [self, clientSocket, actor = *peer.actor, conversation = upload.conversation](
                bool staged, QString error) {
              if (!self || !clientSocket)
                return;
              for (Peer *current : self->m_peers) {
                if (current->socket != clientSocket)
                  continue;
                if (!current->actor || *current->actor != actor
                    || !self->m_store.actorMayWrite(conversation, actor)) {
                  self->sendRefusal(*current, QStringLiteral("attachment upload authorization changed"));
                  return;
                }
                if (!staged) {
                  self->sendRefusal(*current, error);
                  return;
                }
                self->send(*current, Wire::AttachmentUploaded{});
                return;
              }
            });
        return;
    }
    const auto failure = m_attachments->stage(upload.reference, message);
    if (failure) {
        sendRefusal(peer, failure->reason);
        return;
    }
    send(peer, Wire::AttachmentUploaded{});
}

void SocketServer::handleUploadAttachment(Peer &peer, const Wire::UploadAttachment &upload)
{
    const bool featureEnabled = peer.protocolVersion == 3;
    if (!featureEnabled || m_attachments == nullptr || peer.pendingAttachmentUpload
        || !peer.actor || !m_store.actorMayWrite(upload.conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("attachment upload is unavailable or unauthorized"));
        return;
    }
    if (!isHomeConversation(upload.conversation)
        && (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(upload.conversation))) {
        sendRefusal(peer, QStringLiteral("remote attachment conversation is unavailable"));
        return;
    }
    peer.pendingAttachmentUpload = upload;
    send(peer, Wire::AttachmentUploadReady{});
}

void SocketServer::handleDownloadAttachment(Peer &peer,
                                            const Wire::DownloadAttachment &download)
{
    const bool featureEnabled = peer.protocolVersion == 3;
    if (!featureEnabled || m_attachments == nullptr || !peer.actor
        || !m_store.actorMayRead(download.conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("attachment download is unavailable or unauthorized"));
        return;
    }
    const auto reference = m_store.conversationAttachmentReference(
        download.conversation, download.digest);
    if (!reference) {
        sendRefusal(peer, QStringLiteral("attachment reference is unavailable"));
        return;
    }
    if (!isHomeConversation(download.conversation)) {
        if (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(download.conversation)) {
            sendRefusal(peer, QStringLiteral("remote attachment conversation is unavailable"));
            return;
        }
        QPointer<SocketServer> self(this);
        QPointer<QWebSocket> clientSocket(peer.socket);
        const Actor actor = *peer.actor;
        const AttachmentReference expected = *reference;
        m_providerReplicaSync->fetchAttachment(
            download.conversation, download.digest,
            [self, clientSocket, actor, conversation = download.conversation, expected](
                std::optional<ProviderAttachmentDownload> fetched, QString error) {
              if (!self || !clientSocket)
                return;
              for (Peer *current : self->m_peers) {
                if (current->socket != clientSocket)
                  continue;
                if (!current->actor || *current->actor != actor
                    || !self->m_store.actorMayRead(conversation, actor)) {
                  self->sendRefusal(*current, QStringLiteral("attachment read authorization changed"));
                  return;
                }
                if (!fetched || fetched->reference != expected) {
                  self->sendRefusal(*current, error.isEmpty()
                      ? QStringLiteral("attachment bytes are unavailable") : error);
                  return;
                }
                self->send(*current, Wire::AttachmentDownload{fetched->reference});
                current->socket->sendBinaryMessage(fetched->bytes);
                return;
              }
            });
        return;
    }
    QString error;
    const auto bytes = m_attachments->read(*reference, &error);
    if (!bytes || bytes->size() > AttachmentReference::MaximumBytes) {
        sendRefusal(peer, error.isEmpty() ? QStringLiteral("attachment bytes are unavailable")
                                          : error);
        return;
    }
    send(peer, Wire::AttachmentDownload{*reference});
    peer.socket->sendBinaryMessage(*bytes);
}

void SocketServer::handleSearch(Peer &peer, const Wire::SearchRequestFrame &request)
{
    Wire::SearchResultsFrame response;
    response.requestId = request.requestId;
    const bool featureEnabled = peer.protocolVersion == 3;
    if (!featureEnabled || !peer.actor) {
        response.status = Wire::SearchStatus::Unavailable;
        send(peer, response);
        return;
    }

    const Actor actor = *peer.actor;
    auto &index = m_searchIndexes[actor.address];
    if (!index)
        index = std::make_shared<EventSearchIndex>(m_store, actor);
    const auto fingerprint = index->currentReadableSetFingerprint();
    if (!fingerprint) {
        response.status = Wire::SearchStatus::Unavailable;
        send(peer, response);
        return;
    }
    const QPointer<QWebSocket> socket(peer.socket);
    index->search(request.request,
        [this, socket, actor, fingerprint = *fingerprint, index, response = std::move(response)](
            std::optional<SearchPage> page, QString error) mutable {
            if (!socket)
                return;
            if (!page) {
                if (error.contains(QStringLiteral("cursor"))
                    || error.contains(QStringLiteral("visibility changed")))
                    response.status = Wire::SearchStatus::StaleCursor;
                else if (error.contains(QStringLiteral("invalid")))
                    response.status = Wire::SearchStatus::InvalidRequest;
                else
                    response.status = Wire::SearchStatus::Unavailable;
            } else {
                response.page = std::move(*page);
            }

            // Queue serialization separately from index evaluation. The ACL is
            // checked again at this disclosure boundary, so revocation between
            // searching and sending cannot leak a stale snippet or cursor.
            QMetaObject::invokeMethod(this,
                [this, socket, actor, fingerprint, index, response = std::move(response)]() mutable {
                    Peer *current = nullptr;
                    for (Peer *candidate : m_peers) {
                        if (candidate->socket == socket) {
                            current = candidate;
                            break;
                        }
                    }
                    if (!current || !current->actor || *current->actor != actor)
                        return;
                    if (response.status == Wire::SearchStatus::Ok
                        && !index->reauthorize(response.page, fingerprint)) {
                        response.status = Wire::SearchStatus::StaleCursor;
                    }
                    send(*current, response);
                }, Qt::QueuedConnection);
        });
}

void SocketServer::handleHello(Peer &peer, const Wire::Hello &hello)
{
    const auto session = m_users.login(hello.user, hello.password, kSessionLifetime);
    if (!session.has_value()) {
        // One answer for a wrong password, an unknown user and a disabled account — the reason
        // is on this side of the socket, where it is useful, and nowhere else.
        sendRefusal(peer, QStringLiteral("login failed for %1").arg(hello.user.address));
        return;
    }
    if (!isLocalActor(session->user)) {
        sendRefusal(peer, QStringLiteral("actor is not owned by this provider"));
        return;
    }
    const auto selected = selectProtocol(hello.offer);
    if (!selected.has_value()) {
        send(peer, Wire::UnsupportedVersionFrame{kSupportedProtocols});
        return;
    }
    peer.actor = session->user;
    peer.protocolVersion = *selected;
    send(peer, Wire::Welcome{session->user, session->token, session->expiresAt,
                             selected, QStringLiteral("wdlt1")});
    announceMembership(peer);
}

void SocketServer::handleAuth(Peer &peer, const Wire::Auth &auth)
{
    const auto selected = selectProtocol(auth.offer);
    if (!selected.has_value()) {
        send(peer, Wire::UnsupportedVersionFrame{kSupportedProtocols});
        return;
    }
    const auto session = m_users.renewSession(auth.token, kSessionLifetime);
    if (!session.has_value()) {
        sendRefusal(peer, QStringLiteral("token rejected"));
        return;
    }
    if (!isLocalActor(session->user)) {
        sendRefusal(peer, QStringLiteral("actor is not owned by this provider"));
        return;
    }
    peer.actor = session->user;
    peer.protocolVersion = *selected;
    // The validated bearer token gets a fresh expiry without asking the user to
    // send the password again.
    send(peer, Wire::Welcome{session->user, session->token, session->expiresAt,
                             selected, QStringLiteral("wdlt1")});
    announceMembership(peer);
}

void SocketServer::handleRobotHello(Peer &peer, const Wire::RobotHello &hello)
{
    const auto selected = selectProtocol(hello.offer);
    if (!selected) {
        send(peer, Wire::UnsupportedVersionFrame{kSupportedProtocols});
        return;
    }
    const auto robot = m_users.authenticateRobot(hello.credentialId, hello.secret);
    if (!robot || !isLocalActor(robot->actor)) {
        sendRefusal(peer, QStringLiteral("robot credential was rejected"));
        return;
    }
    peer.actor = robot->actor;
    peer.robotCredentialId = robot->credentialId;
    peer.protocolVersion = *selected;
    send(peer, Wire::Welcome{robot->actor, {}, 0, selected, QStringLiteral("wdlt1")});
    announceMembership(peer);
}

void SocketServer::handleSubmit(Peer &peer, const Wire::Submit &submit)
{
    const bool remoteHome = !isHomeConversation(submit.conversation);
    ConversationId entitledConversation = submit.conversation;
    if (!submit.operations.isEmpty()) {
        const auto *create = std::get_if<CreateConversation>(&submit.operations.first());
        if (create && create->anchor && create->conversation == submit.conversation
            && create->host.domain == submit.conversation.hostSuffix()
            && create->anchor->conversation.hostSuffix() == submit.conversation.hostSuffix())
            entitledConversation = create->anchor->conversation;
    }
    if (remoteHome
        && (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(entitledConversation))) {
        sendRefusal(peer, QStringLiteral("conversation belongs to another provider"));
        return;
    }
    // The stated content hash is **not** trusted. §7.1's dedupe rests on the hash being the
    // operations' content, and a peer that could assert any hash would make every retry a new
    // batch. So it is recomputed here and a disagreement is a refusal.
    const QString recomputed =
        Canonical::batchContentHash(submit.conversation, submit.operations);
    if (recomputed != submit.contentHash) {
        sendRefusal(peer, QStringLiteral("batch content hash disagrees with its operations"));
        return;
    }

    if (peer.robotCredentialId) {
        const auto robot = m_users.robotAuthorization(*peer.robotCredentialId);
        if (!robot || !peer.actor || robot->actor != *peer.actor
            || !robot->conversations.contains(submit.conversation)) {
            sendRefusal(peer, QStringLiteral("robot credential is inactive or conversation is out of scope"));
            return;
        }
        for (const Operation &operation : submit.operations) {
            if (!robot->operations.contains(operationType(operation))) {
                sendRefusal(peer, QStringLiteral("robot credential operation is out of scope"));
                return;
            }
        }
    }

    // A submit to an existing object is also an existence probe. Refuse it at
    // the socket boundary before LocalTransport can return a `Resolved` frame
    // that echoes the private conversation id. A create for a genuinely new id
    // is the one exception: it cannot have membership yet, and anchored-create
    // authority is checked against the parent during admission. A duplicate
    // create for a private id is refused here too.
    const bool createsObject = !submit.operations.isEmpty()
        && std::holds_alternative<CreateConversation>(submit.operations.first());
    if (!peer.actor.has_value() || !m_store.actorMayRead(submit.conversation, *peer.actor)) {
        const std::optional<bool> exists = createsObject
            ? m_store.conversationExists(submit.conversation) : std::optional<bool>{true};
        if (!createsObject || !exists || *exists) {
            sendRefusal(peer, QStringLiteral("submit to a conversation this actor may not read"));
            return;
        }
    }

    // A membership add to another provider is allowed only by explicit local
    // provider trust. The XMPP account's authentication is not itself trust.
    for (const Operation &operation : submit.operations) {
        const auto *add = std::get_if<AddParticipant>(&operation);
        if (add == nullptr)
            continue;
        const qsizetype at = add->participant.address.lastIndexOf(QLatin1Char('@'));
        // Let the operation validator own malformed actor syntax so the batch
        // receives its ordinary per-operation Refused outcome. This boundary
        // only needs a valid domain to make the provider-trust decision.
        if (at <= 0 || at == add->participant.address.size() - 1)
            continue;
        const QString domain = add->participant.address.mid(at + 1);
        const auto canonical = canonicalProviderDomain(domain);
        if (!canonical || *canonical != domain)
            continue;
        const bool trusted = m_providerXmpp != nullptr && m_providerXmpp->trustsProvider(domain);
        if (!remoteHome && domain != m_homeDomain && !trusted) {
            sendRefusal(peer, QStringLiteral("participant provider %1 is not trusted (control=%2, trusted=%3)")
                                   .arg(domain)
                                   .arg(m_providerXmpp != nullptr ? QStringLiteral("present")
                                                                  : QStringLiteral("absent"))
                                   .arg(trusted));
            return;
        }
    }

    if (remoteHome) {
        const Actor actor = *peer.actor;
        const QPointer<QWebSocket> socket(peer.socket);
        m_providerReplicaSync->forward(
            actor, submit,
            [this, socket, submit](std::optional<ProviderBatchResult> result,
                                   QString error) {
                Peer *requester = nullptr;
                if (socket) {
                    for (Peer *candidate : m_peers) {
                        if (candidate->socket == socket) {
                            requester = candidate;
                            break;
                        }
                    }
                }
                if (!result || !error.isEmpty()) {
                    if (requester != nullptr) {
                        QList<OperationOutcome> outcomes;
                        const QString reason = error.isEmpty()
                            ? QStringLiteral("provider service request failed") : error;
                        for (qsizetype i = 0; i < submit.operations.size(); ++i)
                            outcomes.append(Failed{reason, true});
                        send(*requester, Wire::Resolved{submit.conversation,
                                                       submit.batchId, outcomes});
                    }
                    return;
                }
                if (std::holds_alternative<Wire::RefusalFrame>(*result)) {
                    if (requester != nullptr)
                        sendRefusal(*requester,
                                    QStringLiteral("home refused forwarded submission"));
                    return;
                }
                const auto &response = std::get<ProviderBatchResponse>(*result);
                if (requester != nullptr)
                    send(*requester, response.resolved);
            });
        return;
    }

    // The envelope is authenticated, so the actor comes from the session and never from the
    // frame. A client that could name its own actor would be a client that could be anybody.
    m_transport.setActor(*peer.actor);

    OperationBatch batch;
    batch.conversation = submit.conversation;
    batch.batchId = submit.batchId;
    batch.operations = submit.operations;
    // Register before submitting, not after: `LocalTransport` answers during the call, so a
    // registration made afterwards would be looking for a batch that has already been resolved.
    m_pendingBatches.insert(batch.batchId,
                            PendingBatch{&peer, *peer.actor, batch.conversation, batch.operations});
    m_transport.submit(batch);
    m_pendingBatches.remove(batch.batchId);
}

void SocketServer::onBatchResolved(const ConversationId &conversation, const QString &batchId,
                                   const QList<OperationOutcome> &outcomes)
{
    // **Two separate questions, and the first version conflated them.** The reply goes to the
    // peer that submitted this batch — and only if it is still here. The *delivery* to
    // subscribers goes to whoever wrote, because the first version returned early when no peer
    // was waiting, so a batch submitted outside this socket (a test's writer, a future admin
    // tool) was committed and never delivered. Subscribers are owed what is in the log, not what
    // arrived by WebSocket.
    const auto pending = m_pendingBatches.find(batchId);
    if (pending != m_pendingBatches.end()) {
        if (pending->peer != nullptr)
            send(*pending->peer, Wire::Resolved{conversation, batchId, outcomes});
    }

    // A refusal for a *batch* is one outcome per operation and is delivered as a `Resolved`
    // whose outcomes are the constant refusal — §7.3's rule is about the bytes on the wire, and
    // a `Resolved` full of refusals is the same bytes as any other such `Resolved`.
    const bool applied = !outcomes.isEmpty() && std::holds_alternative<Applied>(outcomes.first());
    if (applied) {
        Q_EMIT logAppended(conversation);
        deliverToSubscribers(conversation);
        // A membership change is an ordinary append. Peers whose set did not change
        // are told nothing; a peer who was just added or removed is told the new list.
        for (Peer *each : m_peers)
            announceMembership(*each);

        // XMPP carries only a lossy invalidation hint. The event log already
        // committed above and remains authoritative; each entitled remote
        // provider will fetch from its own verified frontier.
        if (m_providerXmpp != nullptr && isHomeConversation(conversation)) {
            const auto providers = m_store.currentProviderDomains(conversation);
            if (providers.has_value()) {
                const ProviderInvalidationNotice notice{conversation,
                                                         m_store.committedSeq(conversation)};
                for (const QString &domain : *providers) {
                    if (domain != m_homeDomain && m_store.providerMayRead(
                            conversation, Host{domain}))
                        m_providerXmpp->sendInvalidationNotice(domain, notice);
                }
            }
        }

        if (pending != m_pendingBatches.end() && m_providerXmpp != nullptr) {
            for (const Operation &operation : pending->operations) {
                const auto *add = std::get_if<AddParticipant>(&operation);
                if (add == nullptr)
                    continue;
                m_providerXmpp->sendCommittedInvitation(
                    ProviderInvitationNotice{conversation,
                                             Host{conversation.hostSuffix()},
                                             pending->actor,
                                             add->participant});
            }
        }
    }
}

void SocketServer::handleRequest(Peer &peer, const Wire::Request &request)
{
    if (!isHomeConversation(request.conversation)
        && (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(request.conversation))) {
        sendRefusal(peer, QStringLiteral("conversation belongs to another provider"));
        return;
    }
    // Before the history check. A mismatch frame carries the host's hash, and a
    // non-member who quoted one would otherwise learn that the conversation exists
    // and where its chain stands. §7.3: the refusal is the whole answer.
    if (!peer.actor.has_value() || !m_store.actorMayRead(request.conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("request for a conversation this actor may not read"));
        return;
    }

    const QList<Event> events = m_store.eventsAfter(request.conversation, request.afterSeq);

    // §9.1: if the caller quoted a history hash, the host checks its own at that point and
    // answers with a mismatch rather than delivering anything. This is what stops two ends
    // quietly disagreeing about the past. Membership was already asked, above: a mismatch
    // frame carries the host's hash.
    if (!historyAgrees(peer, request.conversation, request.afterSeq, request.history))
        return;

    const Seq fromSeq = request.afterSeq;
    const Seq toSeq = events.isEmpty() ? request.afterSeq : events.last().seq;
    const auto hash = m_store.historyHashAt(request.conversation, toSeq);
    send(peer, Wire::Events{request.conversation, fromSeq, toSeq,
                            hash.has_value() ? *hash : HistoryHash{}, events});

    if (!events.isEmpty())
        peer.delivered[request.conversation] = toSeq;
}

bool SocketServer::historyAgrees(Peer &peer, const ConversationId &conversation, Seq afterSeq,
                                 const HistoryExpectation &history)
{
    if (!history.verify)
        return true;

    const auto served = m_store.historyHashAt(conversation, afterSeq);
    if (!served.has_value() || served->bytes() != history.expected.bytes()) {
        send(peer, Wire::HistoryMismatchFrame{conversation, afterSeq, history.expected,
                                              served.has_value() ? *served : HistoryHash{}});
        return false;
    }
    return true;
}

void SocketServer::announceMembership(Peer &peer)
{
    if (!peer.actor.has_value())
        return;

    const auto held = m_store.conversationsFor(*peer.actor);
    if (!held.has_value())
        return;
    QList<ConversationId> current;
    for (const ConversationId &conversation : *held) {
        if (isHomeConversation(conversation)
            || (m_providerReplicaSync != nullptr
                && m_providerReplicaSync->canServeReplica(conversation)))
            current.append(conversation);
    }
    if (peer.toldMembership && current == peer.announcedMembership)
        return;

    peer.toldMembership = true;
    peer.announcedMembership = current;
    send(peer, Wire::Membership{current});
}

void SocketServer::handleSubscribe(Peer &peer, const Wire::Subscribe &subscribe)
{
    if (!isHomeConversation(subscribe.conversation)
        && (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(subscribe.conversation))) {
        sendRefusal(peer, QStringLiteral("conversation belongs to another provider"));
        return;
    }
    // One check for "not held" and "not a member". Both are `actorMayRead` false, and
    // both get the same refusal, so the wire cannot say which. A hosting-only check
    // was the disclosure: any authenticated peer could subscribe to any conversation
    // this server held.
    if (!peer.actor.has_value() || !m_store.actorMayRead(subscribe.conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("subscribe to a conversation this actor may not read"));
        return;
    }

    // Before the backlog, and before the subscription is recorded. A mismatch frame
    // is the same one `handleRequest` sends. Delivering the backlog anyway is how a
    // forked client re-downloads a log it will only discard, and recording the
    // subscription would then push the next append onto a past it does not hold.
    if (!historyAgrees(peer, subscribe.conversation, subscribe.afterSeq, subscribe.history))
        return;

    peer.subscriptions.insert(subscribe.conversation);
    // The caller's cursor, not ours. A fresh connection has no `delivered` entry, and
    // using that as zero re-sends the whole log to a client that already quoted a
    // later point. The quote above is what makes this cursor believable.
    const Seq from = subscribe.afterSeq;
    const QList<Event> events = m_store.eventsAfter(subscribe.conversation, from);
    if (!events.isEmpty()) {
        const auto hash = m_store.historyHashAt(subscribe.conversation, events.last().seq);
        send(peer, Wire::Events{subscribe.conversation, from, events.last().seq,
                                hash.has_value() ? *hash : HistoryHash{}, events});
        peer.delivered[subscribe.conversation] = events.last().seq;
        return;
    }

    const Seq tip = m_store.committedSeq(subscribe.conversation);
    const Seq cursor = from.value > tip.value ? tip : from;
    const Seq already = peer.delivered.value(subscribe.conversation, NoSeq);
    if (cursor.value > already.value)
        peer.delivered[subscribe.conversation] = cursor;
}

void SocketServer::handleUnsubscribe(Peer &peer, const ConversationId &conversation)
{
    if (!isHomeConversation(conversation)
        && (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(conversation))) {
        sendRefusal(peer, QStringLiteral("conversation belongs to another provider"));
        return;
    }
    // The same check as subscribe. Unsubscribing from something this actor may not
    // read is still a read of the question "does this exist for me".
    if (!peer.actor.has_value() || !m_store.actorMayRead(conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("subscribe to a conversation this actor may not read"));
        return;
    }
    peer.subscriptions.remove(conversation);
}

void SocketServer::handlePublishDraft(Peer &peer, const Wire::PublishDraft &publish)
{
    if (!isHomeConversation(publish.draft.conversation)) {
        if (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(publish.draft.conversation)
            || !peer.actor || !m_store.actorMayRead(publish.draft.conversation, *peer.actor))
            sendRefusal(peer, QStringLiteral("conversation belongs to another provider"));
        // Cross-provider drafts are not relayed. Drop an authorized preview;
        // refusing it would terminate an otherwise valid editing session.
        return;
    }
    if (!peer.actor.has_value() || !m_store.actorMayRead(publish.draft.conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("draft a conversation this actor may not read"));
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString key = draftPreviewKey(*peer.actor, publish.draft.conversation, publish.draft.block);
    if (const auto sendNow = m_drafts.note(key, *peer.actor, publish.draft, now))
        relayDraft(peer, sendNow->draft);
    armDraftTimer(now);
}

void SocketServer::handleWithdrawDraft(Peer &peer, const Wire::WithdrawDraft &withdraw)
{
    if (!isHomeConversation(withdraw.conversation)) {
        if (m_providerReplicaSync == nullptr
            || !m_providerReplicaSync->canServeReplica(withdraw.conversation)
            || !peer.actor || !m_store.actorMayRead(withdraw.conversation, *peer.actor))
            sendRefusal(peer, QStringLiteral("conversation belongs to another provider"));
        return;
    }
    if (!peer.actor.has_value() || !m_store.actorMayRead(withdraw.conversation, *peer.actor)) {
        sendRefusal(peer, QStringLiteral("draft a conversation this actor may not read"));
        return;
    }
    const QString key = draftPreviewKey(*peer.actor, withdraw.conversation, withdraw.block);
    const bool held = m_drafts.cancel(key);
    armDraftTimer(QDateTime::currentMSecsSinceEpoch());
    const bool shown = dropLiveDraft(peer, withdraw.conversation, withdraw.block);
    // A preview nobody has been shown does not need a withdraw. One that was
    // only held in the throttle is the same: it never left this process.
    if (shown)
        relayWithdraw(*peer.actor, withdraw.conversation, withdraw.block);
    Q_UNUSED(held)
}

void SocketServer::relayDraft(Peer &author, const DraftPreview &draft)
{
    if (!author.actor.has_value())
        return;
    const Peer::LiveDraft live{draft.conversation, draft.block};
    if (!author.liveDrafts.contains(live))
        author.liveDrafts.append(live);

    for (Peer *peer : m_peers) {
        if (peer == &author || !peer->actor.has_value())
            continue;
        if (!peer->subscriptions.contains(draft.conversation))
            continue;
        if (!m_store.actorMayRead(draft.conversation, *peer->actor)) {
            peer->subscriptions.remove(draft.conversation);
            continue;
        }
        send(*peer, Wire::Draft{*author.actor, draft});
    }
}

void SocketServer::relayWithdraw(const Actor &author, const ConversationId &conversation,
                                 const BlockId &block)
{
    for (Peer *peer : m_peers) {
        if (!peer->actor.has_value() || *peer->actor == author)
            continue;
        if (!peer->subscriptions.contains(conversation))
            continue;
        if (!m_store.actorMayRead(conversation, *peer->actor)) {
            peer->subscriptions.remove(conversation);
            continue;
        }
        if (!isHomeConversation(conversation)
            && (m_providerReplicaSync == nullptr
                || !m_providerReplicaSync->canServeReplica(conversation))) {
            peer->subscriptions.remove(conversation);
            continue;
        }
        send(*peer, Wire::DraftWithdrawn{author, conversation, block});
    }
}

bool SocketServer::dropLiveDraft(Peer &author, const ConversationId &conversation, const BlockId &block)
{
    const Peer::LiveDraft live{conversation, block};
    const bool shown = author.liveDrafts.contains(live);
    author.liveDrafts.removeAll(live);
    return shown;
}

void SocketServer::withdrawLiveDrafts(Peer &author)
{
    if (!author.actor.has_value())
        return;
    const Actor actor = *author.actor;
    const QList<Peer::LiveDraft> shown = author.liveDrafts;
    author.liveDrafts.clear();
    for (const Peer::LiveDraft &live : shown) {
        m_drafts.cancel(draftPreviewKey(actor, live.conversation, live.block));
        relayWithdraw(actor, live.conversation, live.block);
    }
    armDraftTimer(QDateTime::currentMSecsSinceEpoch());
}

void SocketServer::flushDrafts()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const DraftCoalescer::Held &held : m_drafts.flush(now)) {
        Peer *author = nullptr;
        for (Peer *peer : m_peers) {
            if (peer->actor.has_value() && *peer->actor == held.author) {
                author = peer;
                break;
            }
        }
        // The publisher left during the window. The held text is not shown.
        if (author == nullptr)
            continue;
        relayDraft(*author, held.draft);
    }
    armDraftTimer(now);
}

void SocketServer::armDraftTimer(qint64 nowMs)
{
    const qint64 due = m_drafts.nextDue(nowMs);
    if (due < 0) {
        m_draftTimer.stop();
        return;
    }
    m_draftTimer.start(static_cast<int>(qMax<qint64>(0, due - nowMs)));
}

bool SocketServer::isHomeConversation(const ConversationId &conversation) const
{
    return conversation.hostSuffix() == m_homeDomain;
}

bool SocketServer::isLocalActor(const Actor &actor) const
{
    const qsizetype at = actor.address.lastIndexOf(QLatin1Char('@'));
    if (at <= 0 || at == actor.address.size() - 1)
        return false;
    return actor.address.mid(at + 1) == m_homeDomain;
}

void SocketServer::deliverToSubscribers(const ConversationId &conversation)
{
    // Per peer, each with its own cursor. See `Peer::delivered` for why one shared cursor was
    // wrong: the first subscriber to arrive consumed the history and everyone after was told the
    // conversation was empty.
    for (Peer *peer : m_peers) {
        if (!peer->actor.has_value() || !peer->subscriptions.contains(conversation))
            continue;

        // Membership is checked at send time, not only at subscribe time. A peer who
        // was removed is still in `subscriptions` until this runs, and sending the
        // next event would be the disclosure §4.4 says ends immediately. Dropping the
        // subscription sends nothing — including no refusal, which would tell them
        // about a conversation they can no longer read by killing the session with a
        // reason. Their next explicit read is refused like any other non-member.
        if (!m_store.actorMayRead(conversation, *peer->actor)) {
            peer->subscriptions.remove(conversation);
            continue;
        }

        const Seq from = peer->delivered.value(conversation, NoSeq);
        const QList<Event> events = m_store.eventsAfter(conversation, from);
        if (events.isEmpty())
            continue;

        const auto hash = m_store.historyHashAt(conversation, events.last().seq);
        send(*peer, Wire::Events{conversation, from, events.last().seq,
                                 hash.has_value() ? *hash : HistoryHash{}, events});
        peer->delivered[conversation] = events.last().seq;
    }
}

} // namespace Wave::Server
