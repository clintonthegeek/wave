// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/wire/WebSocketTransport.h"

#include "wave/Canonical.h"
#include "wave/wire/Frames.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QUuid>
#include <QWebSocket>
#include <QHostAddress>

#include <algorithm>

namespace Wave::Wire
{

namespace
{
Hello::Offer currentOffer()
{
    return Hello::Offer{true, {3}, {QStringLiteral("wdlt1"), QStringLiteral("wpos2")}};
}

bool isLoopbackEndpoint(const QUrl &url)
{
    const QString host = url.host().toLower();
    if (host == QStringLiteral("localhost"))
        return true;
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}
}

WebSocketTransport::WebSocketTransport(QUrl url, QObject *parent)
    : WaveTransport(parent)
    , m_url(std::move(url))
{
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    connect(m_socket, &QWebSocket::connected, this, &WebSocketTransport::onConnected);
    connect(m_socket, &QWebSocket::disconnected, this, &WebSocketTransport::onDisconnected);
    connect(m_socket, &QWebSocket::textMessageReceived, this,
            &WebSocketTransport::onTextMessageReceived);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this,
            &WebSocketTransport::onBinaryMessageReceived);
    m_draftTimer.setSingleShot(true);
    connect(&m_draftTimer, &QTimer::timeout, this, &WebSocketTransport::flushDrafts);
    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &WebSocketTransport::beginConnect);
}

WebSocketTransport::~WebSocketTransport() = default;

void WebSocketTransport::setCredentials(const Actor &actor, const QString &password)
{
    if (actor != m_actor)
        m_token.clear();
    m_actor = actor;
    m_password = password;
    m_robotCredentialId.clear();
    m_robotSecret.clear();
}

void WebSocketTransport::setRobotCredentials(const QString &credentialId, const QString &secret)
{
    m_actor = {};
    m_password.clear();
    m_token.clear();
    m_robotCredentialId = credentialId;
    m_robotSecret = secret;
}

void WebSocketTransport::connectToHost()
{
    m_connectionDesired = true;
    m_reconnectTimer.stop();
    if (m_state == ConnectionState::Connecting || m_state == ConnectionState::Online)
        return;
    beginConnect();
}

void WebSocketTransport::beginConnect()
{
    if (!m_connectionDesired || m_state == ConnectionState::Connecting
        || m_state == ConnectionState::Online)
        return;
    m_negotiatedProtocolVersion.reset();
    const QString scheme = m_url.scheme().toLower();
    // The development listener is intentionally plaintext and loopback-only. Every remote
    // endpoint must use TLS; Qt's default SSL configuration verifies both issuer and hostname.
    if ((scheme != QStringLiteral("wss") && scheme != QStringLiteral("ws"))
        || (scheme == QStringLiteral("ws") && !isLoopbackEndpoint(m_url))) {
        Q_EMIT connectionProblem(ConnectionProblem::UnsupportedEndpoint);
        setState(ConnectionState::Offline);
        return;
    }
    setState(ConnectionState::Connecting);
    m_socket->open(m_url);
}

void WebSocketTransport::disconnectFromHost()
{
    m_connectionDesired = false;
    m_reconnectTimer.stop();
    m_socket->close();
}

void WebSocketTransport::scheduleReconnect()
{
    if (!m_connectionDesired || m_reconnectTimer.isActive())
        return;
    const int exponent = std::min(m_reconnectAttempt, 6);
    const int delayMs = std::min(30'000, 500 * (1 << exponent));
    ++m_reconnectAttempt;
    m_reconnectTimer.start(delayMs);
}

void WebSocketTransport::setState(ConnectionState state)
{
    if (m_state == state)
        return;
    m_state = state;
    Q_EMIT connectionStateChanged(state);
}

void WebSocketTransport::onConnected()
{
    // The envelope goes first and nothing else may precede it: the server answers any other
    // frame from an unauthenticated peer with the constant refusal.
    if (!m_robotCredentialId.isEmpty())
        send(RobotHello{m_robotCredentialId, m_robotSecret, currentOffer()});
    else if (hasToken())
        send(Auth{m_token, currentOffer()});
    else
        send(Hello{m_actor, m_password, currentOffer()});
}

void WebSocketTransport::onDisconnected()
{
    const bool failedDuringConnect = m_state == ConnectionState::Connecting && m_connectionDesired;
    setState(ConnectionState::Offline);
    if (failedDuringConnect)
        Q_EMIT connectionProblem(ConnectionProblem::EndpointUnavailable);
    m_negotiatedProtocolVersion.reset();

    // Everything in flight is answered, because §7.2's contract is *one final outcome per
    // operation*. A batch whose socket died with the answer in transit has no outcome otherwise,
    // and its optimistic block would stay on screen until the user reloaded.
    //
    // `Failed` with `retryMeaningful = true`, not a refusal: the batch was well-formed and may
    // well be committed on the host. The client should keep the provisional application and
    // retry — which is §7.3's rule for a host error and the reason this is not a refusal.
    m_drafts.clear();
    m_draftTimer.stop();
    const QList<OperationBatch> orphaned = m_inFlight.values();
    m_inFlight.clear();
    for (const OperationBatch &batch : orphaned) {
        resolveAsFailed(batch, QStringLiteral("the connection closed before the batch was answered"));
    }
    if (m_uploadCallback) {
        auto callback = std::move(m_uploadCallback);
        callback(std::nullopt, QStringLiteral("connection closed during attachment upload"));
    }
    if (m_downloadCallback) {
        auto callback = std::move(m_downloadCallback);
        callback(std::nullopt, QStringLiteral("connection closed during attachment download"));
    }
    const auto searchCallbacks = std::exchange(m_searchCallbacks, {});
    for (const auto &callback : searchCallbacks) {
        if (callback)
            callback(std::nullopt, QStringLiteral("connection closed during search"));
    }
    m_transferState = TransferState::None;
    m_uploadReference.reset();
    m_downloadReference.reset();
    m_requestedDownloadDigest.clear();
    m_uploadBytes.clear();
    scheduleReconnect();
}

void WebSocketTransport::send(const Frame &frame)
{
    const auto bytes = encode(frame);
    if (!bytes.has_value())
        return;
    m_socket->sendTextMessage(QString::fromUtf8(*bytes));
}

void WebSocketTransport::resolveAsFailed(const OperationBatch &batch, const QString &reason)
{
    QList<OperationOutcome> outcomes;
    outcomes.reserve(batch.operations.size());
    for (qsizetype i = 0; i < batch.operations.size(); ++i)
        outcomes.append(OperationOutcome{Failed{reason, true}});
    Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
}

void WebSocketTransport::submit(const OperationBatch &batch)
{
    // §7.1: "must not silently drop". Offline is answered, not ignored — the alternative is a
    // paragraph the user can see and that nothing will ever commit.
    if (isOffline()) {
        resolveAsFailed(batch, QStringLiteral("offline: the batch was not sent"));
        return;
    }

    // §7.1's idempotency key travels with the batch, and `content_hash` is recomputed here
    // rather than trusted from the caller — the server checks it too, but a mismatch this side
    // is a bug worth reporting as one instead of watching it come back as a refusal.
    const QString contentHash = Canonical::batchContentHash(batch.conversation, batch.operations);
    m_inFlight.insert(batch.batchId, batch);
    send(Wire::Submit{batch.conversation, batch.batchId, batch.operations, contentHash});
}

void WebSocketTransport::requestOperations(const ConversationId &conversation, Seq afterSeq,
                                           const HistoryExpectation &history)
{
    if (isOffline())
        return;
    send(Request{conversation, afterSeq, history});
}

void WebSocketTransport::subscribe(const ConversationId &conversation, Seq afterSeq,
                                   const HistoryExpectation &history)
{
    if (isOffline())
        return;
    send(Subscribe{conversation, afterSeq, history});
}

void WebSocketTransport::publishDraft(const DraftPreview &draft)
{
    // Dropped, not failed. A preview has no optimistic block to withdraw, and
    // holding it until the socket returns would publish text the editor has
    // since committed.
    if (isOffline() || draft.block.value.isEmpty() || draft.text.size() > DraftPreviewMaxChars)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString key = draftPreviewKey(Actor{}, draft.conversation, draft.block);
    if (const auto sendNow = m_drafts.note(key, Actor{}, draft, now))
        send(PublishDraft{sendNow->draft});
    armDraftTimer(now);
}

void WebSocketTransport::withdrawDraft(const ConversationId &conversation, const BlockId &block)
{
    m_drafts.cancel(draftPreviewKey(Actor{}, conversation, block));
    armDraftTimer(QDateTime::currentMSecsSinceEpoch());
    if (isOffline() || block.value.isEmpty())
        return;
    send(WithdrawDraft{conversation, block});
}

void WebSocketTransport::uploadAttachment(const ConversationId &conversation,
                                          const QString &mediaType,
                                          const QString &name,
                                          const QByteArray &bytes,
                                          UploadCallback callback)
{
    if (m_transferState != TransferState::None) {
        callback(std::nullopt, QStringLiteral("another attachment transfer is in flight"));
        return;
    }
    if (isOffline() || m_negotiatedProtocolVersion != 3) {
        callback(std::nullopt, QStringLiteral("attachment transfer is unavailable in this session"));
        return;
    }
    const auto reference = AttachmentReference::fromBytes(mediaType, name, bytes);
    if (!reference) {
        callback(std::nullopt, QStringLiteral("attachment metadata or size is invalid"));
        return;
    }
    m_transferState = TransferState::UploadReady;
    m_uploadCallback = std::move(callback);
    m_uploadReference = *reference;
    m_uploadBytes = bytes;
    send(UploadAttachment{conversation, *reference});
}

void WebSocketTransport::downloadAttachment(const ConversationId &conversation,
                                            const QString &digest,
                                            DownloadCallback callback)
{
    if (m_transferState != TransferState::None) {
        callback(std::nullopt, QStringLiteral("another attachment transfer is in flight"));
        return;
    }
    if (isOffline() || m_negotiatedProtocolVersion != 3) {
        callback(std::nullopt, QStringLiteral("attachment transfer is unavailable in this session"));
        return;
    }
    static const QRegularExpression digestPattern(QStringLiteral("^sha256:[0-9a-f]{64}$"));
    if (!digestPattern.match(digest).hasMatch()) {
        callback(std::nullopt, QStringLiteral("attachment digest is malformed"));
        return;
    }
    m_transferState = TransferState::DownloadMetadata;
    m_downloadCallback = std::move(callback);
    m_requestedDownloadDigest = digest;
    send(DownloadAttachment{conversation, digest});
}

void WebSocketTransport::search(const SearchRequest &request,
                                ConversationSearch::Callback callback)
{
    if (!callback)
        return;
    if (isOffline() || m_negotiatedProtocolVersion != 3) {
        callback(std::nullopt, QStringLiteral("search is unavailable in this session"));
        return;
    }
    if (searchUnicodeScalarCount(request.query) > 256 || request.query.trimmed().isEmpty()
        || request.limit < 1 || request.limit > 100 || request.cursor.size() > 64) {
        callback(std::nullopt, QStringLiteral("search request is invalid"));
        return;
    }
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_searchCallbacks.insert(requestId, std::move(callback));
    send(SearchRequestFrame{requestId, request});
}

void WebSocketTransport::flushDrafts()
{
    if (isOffline()) {
        m_drafts.clear();
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const DraftCoalescer::Held &held : m_drafts.flush(now))
        send(PublishDraft{held.draft});
    armDraftTimer(now);
}

void WebSocketTransport::armDraftTimer(qint64 nowMs)
{
    const qint64 due = m_drafts.nextDue(nowMs);
    if (due < 0) {
        m_draftTimer.stop();
        return;
    }
    m_draftTimer.start(static_cast<int>(qMax<qint64>(0, due - nowMs)));
}

void WebSocketTransport::unsubscribe(const ConversationId &conversation)
{
    if (isOffline())
        return;
    send(Unsubscribe{conversation});
}

void WebSocketTransport::onTextMessageReceived(const QString &message)
{
    const auto decoded = decode(message.toUtf8());
    if (!decoded.has_value()) {
        // A frame this build cannot read is not something to guess at. Nothing is answered,
        // because there is no batch id to answer with, and inventing one would deliver outcomes
        // for a submission nobody made.
        return;
    }

    const Wire::FrameType type = frameTypeOf(*decoded);
    if (Wire::frameSentByClient(type)) {
        // The server sent a client frame. Ignoring is the right answer here and refusing is not:
        // this class has no session to refuse, and the client has nothing to disclose anyway.
        return;
    }

    if (const auto *welcome = std::get_if<Welcome>(&*decoded)) {
        if (welcome->protocolVersion != 3 || welcome->documentAdapter != QStringLiteral("wdlt1")) {
            m_connectionDesired = false;
            setState(ConnectionState::Offline);
            m_socket->close();
            return;
        }
        m_negotiatedProtocolVersion = welcome->protocolVersion;
        m_token = welcome->token;
        m_reconnectAttempt = 0;
        setState(ConnectionState::Online);
        return;
    }

    if (const auto *unsupported = std::get_if<UnsupportedVersionFrame>(&*decoded)) {
        m_connectionDesired = false;
        Q_EMIT protocolNegotiationFailed(unsupported->supportedProtocols);
        Q_EMIT connectionProblem(ConnectionProblem::IncompatibleProtocol);
        setState(ConnectionState::Offline);
        m_socket->close();
        return;
    }

    if (std::holds_alternative<RefusalFrame>(*decoded)) {
        if (m_transferState != TransferState::None) {
            if (m_uploadCallback) {
                auto callback = std::move(m_uploadCallback);
                callback(std::nullopt, QStringLiteral("attachment transfer was refused"));
            }
            if (m_downloadCallback) {
                auto callback = std::move(m_downloadCallback);
                callback(std::nullopt, QStringLiteral("attachment transfer was refused"));
            }
            m_transferState = TransferState::None;
            m_uploadReference.reset();
            m_downloadReference.reset();
            m_requestedDownloadDigest.clear();
            m_uploadBytes.clear();
            return;
        }
        // §7.3: one refusal, no reason, and it means *not online* — there is no other way for
        // the server to say it. The caller is not told whether the password was wrong or the
        // account is disabled, which is the point.
        //
        // The token is **dropped**, because a token the host just refused is a token that will
        // be refused again. Keeping it meant every subsequent `connectToHost()` replayed the bad
        // token and went nowhere, and `hasToken()` answered true to a caller deciding whether
        // it could reconnect.
        m_token.clear();
        if (m_uploadCallback) {
            auto callback = std::move(m_uploadCallback);
            callback(std::nullopt, QStringLiteral("attachment transfer was refused"));
        }
        if (m_downloadCallback) {
            auto callback = std::move(m_downloadCallback);
            callback(std::nullopt, QStringLiteral("attachment transfer was refused"));
        }
        m_transferState = TransferState::None;
        m_uploadReference.reset();
        m_downloadReference.reset();
        m_requestedDownloadDigest.clear();
        m_uploadBytes.clear();
        m_connectionDesired = false;
        Q_EMIT connectionProblem(ConnectionProblem::AuthenticationRejected);
        setState(ConnectionState::Offline);
        return;
    }

    if (const auto *resolved = std::get_if<Resolved>(&*decoded)) {
        m_inFlight.remove(resolved->batchId);
        Q_EMIT batchResolved(resolved->conversation, resolved->batchId, resolved->outcomes);
        return;
    }

    if (const auto *events = std::get_if<Events>(&*decoded)) {
        Q_EMIT operationsDelivered(events->conversation, events->fromSeq, events->toSeq,
                                   events->events, events->historyHash);
        return;
    }

    if (const auto *mismatch = std::get_if<HistoryMismatchFrame>(&*decoded)) {
        Q_EMIT historyMismatch(mismatch->conversation, mismatch->requestedAfter, mismatch->expected,
                               mismatch->served);
        return;
    }

    if (const auto *membership = std::get_if<Membership>(&*decoded)) {
        Q_EMIT membershipAnnounced(membership->conversations);
        return;
    }

    if (const auto *draft = std::get_if<Draft>(&*decoded)) {
        Q_EMIT draftPreviewed(draft->author, draft->draft);
        return;
    }

    if (const auto *withdrawn = std::get_if<DraftWithdrawn>(&*decoded)) {
        Q_EMIT draftWithdrawn(withdrawn->author, withdrawn->conversation, withdrawn->block);
        return;
    }

    if (std::holds_alternative<AttachmentUploadReady>(*decoded)) {
        if (m_transferState != TransferState::UploadReady || !m_uploadReference)
            return;
        m_transferState = TransferState::UploadAck;
        m_socket->sendBinaryMessage(m_uploadBytes);
        return;
    }
    if (std::holds_alternative<AttachmentUploaded>(*decoded)) {
        if (m_transferState != TransferState::UploadAck || !m_uploadReference)
            return;
        auto callback = std::move(m_uploadCallback);
        AttachmentReference reference = *m_uploadReference;
        m_transferState = TransferState::None;
        m_uploadReference.reset();
        m_uploadBytes.clear();
        if (callback)
            callback(reference, {});
        return;
    }
    if (const auto *download = std::get_if<AttachmentDownload>(&*decoded)) {
        if (m_transferState != TransferState::DownloadMetadata) {
            m_socket->close();
            return;
        }
        if (download->reference.digest() != m_requestedDownloadDigest) {
            auto callback = std::move(m_downloadCallback);
            m_transferState = TransferState::None;
            m_requestedDownloadDigest.clear();
            if (callback)
                callback(std::nullopt, QStringLiteral("host returned a different attachment digest"));
            m_socket->close();
            return;
        }
        m_downloadReference = download->reference;
        m_transferState = TransferState::DownloadBytes;
        return;
    }
    if (const auto *search = std::get_if<SearchResultsFrame>(&*decoded)) {
        const auto callback = m_searchCallbacks.take(search->requestId);
        if (!callback) {
            m_socket->close();
            return;
        }
        if (search->status == SearchStatus::Ok)
            callback(search->page, {});
        else if (search->status == SearchStatus::StaleCursor)
            callback(std::nullopt, QStringLiteral("search cursor is stale"));
        else if (search->status == SearchStatus::InvalidRequest)
            callback(std::nullopt, QStringLiteral("search request is invalid"));
        else
            callback(std::nullopt, QStringLiteral("search is unavailable"));
        return;
    }
}

void WebSocketTransport::onBinaryMessageReceived(const QByteArray &message)
{
    if (m_transferState != TransferState::DownloadBytes || !m_downloadReference) {
        m_socket->close();
        return;
    }
    const auto reference = *m_downloadReference;
    const auto verified = AttachmentReference::fromBytes(reference.mediaType(), reference.name(), message);
    auto callback = std::move(m_downloadCallback);
    m_transferState = TransferState::None;
    m_downloadReference.reset();
    m_requestedDownloadDigest.clear();
    if (!verified || *verified != reference) {
        if (callback)
            callback(std::nullopt, QStringLiteral("downloaded attachment failed integrity verification"));
        m_socket->close();
        return;
    }
    if (callback)
        callback(message, {});
}

} // namespace Wave::Wire
