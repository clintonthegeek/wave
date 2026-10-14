// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/DraftCoalescer.h"
#include "wave/EventStore.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/LocalTransport.h"
#include "wave/Operation.h"
#include "wave/Types.h"
#include "wave/wire/Frames.h"
#include "wave/server/ProviderXmpp.h"
#include "wave/server/UserStore.h"

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QSslCertificate>
#include <QSslKey>

#include <optional>
#include <memory>

class QWebSocket;

namespace Wave { class EventSearchIndex; }

namespace Wave::Server
{

class ProviderReplicaSync;

/// The host's side of the socket: accepts connections, authenticates them, and answers the
/// client frames. Drafts are relayed and never written.
///
/// ## Why this is here and not in `wavewire`
///
/// The codec is protocol and lives in `Wave::Wire`, which knows nothing about accounts. This
/// needs `UserStore`, so it links `Wave::Server` — and the dependency runs one way, the same
/// way it runs everywhere else in this project. A transport that could read the credential
/// store is a transport that can log in as anybody.
///
/// ## The one rule this class exists to enforce
///
/// **A frame from a connection with no session is answered with `Refused` and nothing else.**
/// Not an error, not a `Failed`, not a `Resolved` with empty outcomes. §7.3 requires refusals
/// to be byte-identical regardless of reason, and the only way to keep that promise across a
/// network is to have exactly one answer and no room in it for a cause.
class SocketServer : public QObject
{
    Q_OBJECT

public:
    SocketServer(EventStore &store,
                 UserStore &users,
                 LocalTransport &transport,
                 QString homeDomain = QStringLiteral("waves.local"),
                 QObject *parent = nullptr);
    ~SocketServer() override;

    SocketServer(const SocketServer &) = delete;
    SocketServer &operator=(const SocketServer &) = delete;

    /// Binds to `port`, or to an ephemeral one when `port` is 0.
    ///
    /// Empty on success, and the reason is a diagnosis. Returns the bound port in `boundPort`
    /// so a caller that asked for 0 — every test, and any real deployment behind something that
    /// chooses the port — can find out what it got without guessing.
    std::optional<Failed> listen(quint16 port, quint16 *boundPort = nullptr);
    /// Secure listener for provisioned service use. It never falls back to plaintext.
    std::optional<Failed> listenSecure(const QHostAddress &address, quint16 port,
                                       const QList<QSslCertificate> &certificateChain,
                                       const QSslKey &privateKey,
                                       quint16 *boundPort = nullptr);
    void setProviderXmppControl(ProviderXmppControl *control);
    void setProviderReplicaSync(ProviderReplicaSync *sync);
    void setAttachmentBlobStore(AttachmentBlobStore *attachments);
    /// Stops listening. Connected sockets are **not** closed: a client that is mid-batch gets
    /// to finish it, because a batch that is committed and unanswered is a batch the client
    /// will retry, and a batch that is abandoned halfway is one it cannot know about.
    void stopListening();

    quint16 port() const { return m_port; }

    /// Connections currently open, authenticated or not. Diagnostics and tests.
    int connectionCount() const;

Q_SIGNALS:
    /// A frame was refused. For the server's own log and nobody else: the detail goes here and
    /// never onto the wire, which is the entire content of §7.3.
    void refusedFrame(const QString &detail);

    /// Something was appended to the log, so subscribers may be owed events. The host decides
    /// what to send; this says there is something to send.
    void logAppended(const ConversationId &conversation);

private:
    /// One connected peer. The session is `std::nullopt` until `hello` or `auth` succeeds, and
    /// every frame before that is answered with the constant refusal.
    struct Peer
    {
        QWebSocket *socket = nullptr;
        std::optional<Actor> actor;
        std::optional<QString> robotCredentialId;
        /// Negotiated before membership or history is disclosed. This build supports v1 only.
        int protocolVersion = 2;
        QString documentAdapter;
        QSet<ConversationId> subscriptions;
        /// **This peer's** cursor per conversation, so "what have I already been sent".
        ///
        /// It was one map for the whole server, which is wrong in a way only two clients can
        /// show: the first subscriber to arrive consumed the conversation's history, so the
        /// second one subscribed and was sent nothing at all — while the first test of this pair
        /// passed, because it only ever had one subscriber.
        ///
        /// A cursor belongs to a reader. Sharing it makes delivery depend on who asked first,
        /// which is not a thing a host may do.
        QHash<ConversationId, Seq> delivered;
        /// §9.3. What this peer was last told it may read. The first announcement is sent
        /// even when the list is empty — empty is the answer, and silence is "not yet told".
        /// Later announcements go out only when the set changes.
        bool toldMembership = false;
        QList<ConversationId> announcedMembership;
        /// Previews this peer has actually been shown to others. A disconnect
        /// withdraws these. A preview still inside the throttle has not been
        /// shown, so it is dropped instead.
        struct LiveDraft
        {
            ConversationId conversation;
            BlockId block;
            friend bool operator==(const LiveDraft &, const LiveDraft &) = default;
        };
        QList<LiveDraft> liveDrafts;
        std::optional<Wire::UploadAttachment> pendingAttachmentUpload;
    };

    struct PendingBatch
    {
        Peer *peer;
        Actor actor;
        ConversationId conversation;
        QList<Operation> operations;
    };

    void onNewConnection();
    void onTextMessageReceived(const QString &message);
    void onBinaryMessageReceived(const QByteArray &message);
    void onDisconnected();

    /// Sends a frame, and does nothing if the peer has gone.
    void send(Peer &peer, const Wire::Frame &frame);

    /// §7.3's answer. The *only* thing sent for anything the caller must not learn.
    void sendRefusal(Peer &peer, const QString &detail);

    /// §7.2's answer, routed back to the peer that submitted the batch.
    ///
    /// Keyed by `batchId` rather than returned from `submit`, because `WaveTransport` reports
    /// through a **signal** — that is the seam's whole shape, and a server that reached for a
    /// return value would be the one implementation of the interface that does not believe it.
    void onBatchResolved(const ConversationId &conversation, const QString &batchId,
                         const QList<OperationOutcome> &outcomes);

    void handleHello(Peer &peer, const Wire::Hello &hello);
    void handleRobotHello(Peer &peer, const Wire::RobotHello &hello);
    void handleAuth(Peer &peer, const Wire::Auth &auth);
    void handleSubmit(Peer &peer, const Wire::Submit &submit);
    void handleRequest(Peer &peer, const Wire::Request &request);
    void handleSubscribe(Peer &peer, const Wire::Subscribe &subscribe);
    void handleUnsubscribe(Peer &peer, const ConversationId &conversation);
    void handlePublishDraft(Peer &peer, const Wire::PublishDraft &publish);
    void handleWithdrawDraft(Peer &peer, const Wire::WithdrawDraft &withdraw);
    void handleUploadAttachment(Peer &peer, const Wire::UploadAttachment &upload);
    void handleDownloadAttachment(Peer &peer, const Wire::DownloadAttachment &download);
    void handleSearch(Peer &peer, const Wire::SearchRequestFrame &search);

    /// Sends `draft` to the other subscribers who may still read it. Not to
    /// `author`, and not into the log.
    void relayDraft(Peer &author, const DraftPreview &draft);
    void relayWithdraw(const Actor &author, const ConversationId &conversation, const BlockId &block);
    /// True when that preview had already been relayed.
    bool dropLiveDraft(Peer &author, const ConversationId &conversation, const BlockId &block);
    void withdrawLiveDrafts(Peer &author);
    void flushDrafts();
    void armDraftTimer(qint64 nowMs);
    bool isHomeConversation(const ConversationId &conversation) const;
    bool isLocalActor(const Actor &actor) const;

    /// §9.1. True when the quote agrees, or when the caller did not quote one.
    /// A disagreement sends the mismatch frame and returns false; the caller must
    /// not deliver events after that.
    bool historyAgrees(Peer &peer, const ConversationId &conversation, Seq afterSeq,
                       const HistoryExpectation &history);

    /// §9.3. Tells `peer` which conversations it may read, if that answer has
    /// changed since the last time it was told. A failed lookup sends nothing:
    /// an empty frame would claim the actor is in nothing.
    void announceMembership(Peer &peer);

    /// Every event past `seq` for `conversation` goes to the peers subscribed to it.
    ///
    /// Driven by the store rather than by a per-write callback, because the server is the only
    /// writer and the log is canonical: if an event reached the log, somebody has to deliver it,
    /// and the log is the only place that question can be asked reliably.
    void deliverToSubscribers(const ConversationId &conversation);

    EventStore &m_store;
    UserStore &m_users;
    LocalTransport &m_transport;
    QString m_homeDomain;
    QList<Peer *> m_peers;
    quint16 m_port = 0;
    /// The last sequence delivered per conversation, so a subscription delivers only what is
    /// new. Without it, every append would re-send the whole conversation.
    /// `batchId` → the peer to answer. `LocalTransport` is synchronous against this store, so a
    /// batch is answered during `submit`; a transport that answered later would need this to
    /// outlive the call, which is why it is a map and not a single pointer.
    QHash<QString, PendingBatch> m_pendingBatches;
    ProviderXmppControl *m_providerXmpp = nullptr;
    ProviderReplicaSync *m_providerReplicaSync = nullptr;
    AttachmentBlobStore *m_attachments = nullptr;
    QHash<QString, std::shared_ptr<EventSearchIndex>> m_searchIndexes;

    /// Per publisher, per block. A client that ignores its own throttle still
    /// cannot make every keystroke a broadcast.
    DraftCoalescer m_drafts;
    QTimer m_draftTimer;
};

} // namespace Wave::Server
