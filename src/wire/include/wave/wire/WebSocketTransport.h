// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/DraftCoalescer.h"
#include "wave/AttachmentTransfer.h"
#include "wave/ConversationSearch.h"
#include "wave/WaveTransport.h"
#include "wave/wire/Frames.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <optional>

class QWebSocket;

namespace Wave::Wire
{

/// `WaveTransport` over a WebSocket. T-202's point: the **second** implementation of T-003's
/// interface, which is the only way to find out whether the interface is right.
///
/// ## What this proves and what it does not
///
/// It proves the seam does not need to know what transport it is talking to: every operation
/// above this line is the same `OperationBatch`, the same signals, the same
/// `OperationOutcome`. It does not prove the network behaves — no amount of unit testing does
/// that — and the properties that only a real socket shows (a frame arriving in two pieces, a
/// peer that vanishes mid-batch) are T-204's job, not this one's.
///
/// ## Optimism is a property of this class, not a courtesy
///
/// §7.4: nothing here blocks. `submit` encodes and hands the frame to the socket, and the
/// caller has already rendered. There is no path in this file that waits for an answer, and no
/// lock, because a lock would be the first thing that made the UI stutter on a slow link.
///
/// ## `connectionState()` and `isOffline()` are one fact
///
/// `isOffline()` reads `connectionState()` and nothing else, so the two cannot disagree — a
/// transport reporting `Online` while refusing submissions is broken, and the interface says so.
class WebSocketTransport : public WaveTransport, public AttachmentTransfer, public ConversationSearch
{
    Q_OBJECT

public:
    /// `url` is a `ws://` endpoint. There is no default: a transport that invents its own
    /// endpoint is a transport that cannot be pointed at a test server.
    explicit WebSocketTransport(QUrl url, QObject *parent = nullptr);
    ~WebSocketTransport() override;

    /// Who this client is, and the credentials for the first connection.
    ///
    /// §7.1: the *envelope* is authenticated, so credentials go in the first frame and never in
    /// a batch. A batch that carried them would put a password in every operation's path,
    /// including any that got logged.
    void setCredentials(const Actor &actor, const QString &password);
    /// Authenticates as a provisioned service principal. The secret remains in
    /// this transport for reconnect and is never sent after the first frame of
    /// each connection; the host resolves its actor from the credential record.
    void setRobotCredentials(const QString &credentialId, const QString &secret);

    /// The token from the last `Welcome`. Persist it and a reconnect needs no password.
    QByteArray token() const { return m_token; }
    bool hasToken() const { return !m_token.isEmpty(); }

    /// Empty only when an older server used the implicit v1 welcome shape.
    std::optional<int> negotiatedProtocolVersion() const { return m_negotiatedProtocolVersion; }

    /// Adopts a token from a previous session, so a restart resumes rather than re-prompts.
    ///
    /// Deliberately separate from `setCredentials`: a credential is something a human typed and a
    /// token is something the client stored, and one call taking both would make it far too easy
    /// for a caller to keep a password in memory because it has nowhere else to put a token.
    void setToken(const QByteArray &token) { m_token = token; }

    /// Connects, or does nothing and stays `Offline` if the url is not a `ws://` one. §7.1's
    /// envelope is sent as soon as the socket opens.
    void connectToHost();

    void disconnectFromHost();

    // --- WaveTransport ---
    void submit(const OperationBatch &batch) override;
    void requestOperations(const ConversationId &conversation, Seq afterSeq,
                           const HistoryExpectation &history = HistoryExpectation{}) override;
    void subscribe(const ConversationId &conversation, Seq afterSeq = NoSeq,
                   const HistoryExpectation &history = HistoryExpectation{}) override;
    void unsubscribe(const ConversationId &conversation) override;
    void publishDraft(const DraftPreview &draft) override;
    void withdrawDraft(const ConversationId &conversation, const BlockId &block) override;
    void uploadAttachment(const ConversationId &conversation, const QString &mediaType,
                          const QString &name, const QByteArray &bytes,
                          UploadCallback callback) override;
    void downloadAttachment(const ConversationId &conversation, const QString &digest,
                            DownloadCallback callback) override;
    void search(const SearchRequest &request, ConversationSearch::Callback callback) override;
    ConnectionState connectionState() const override { return m_state; }
    bool isOffline() const override { return m_state != ConnectionState::Online; }
    QString describe() const override { return QStringLiteral("websocket %1").arg(m_url.toString()); }

    /// §7.1's "must not silently drop": a submit made while `Offline` is answered immediately
    /// with `Failed`, so the caller's optimistic block is withdrawn rather than left on screen
    /// forever. Reported rather than queued, because where the outgoing queue lives is a
    /// stage-5 decision and guessing now would be a promise this class cannot keep.
    int pendingSubmissions() const { return m_inFlight.size(); }

Q_SIGNALS:
    /// The authenticated host did not support any protocol version this client offered.
    void protocolNegotiationFailed(const QList<int> &serverSupportedProtocols);

private:
    void setState(ConnectionState state);
    void beginConnect();
    void scheduleReconnect();
    void onConnected();
    void onDisconnected();
    void onTextMessageReceived(const QString &message);
    void onBinaryMessageReceived(const QByteArray &message);

    void send(const Frame &frame);
    void resolveAsFailed(const OperationBatch &batch, const QString &reason);
    void flushDrafts();
    void armDraftTimer(qint64 nowMs);

    QUrl m_url;
    Actor m_actor;
    QString m_password;
    QString m_robotCredentialId;
    QString m_robotSecret;
    QByteArray m_token;
    std::optional<int> m_negotiatedProtocolVersion;
    QWebSocket *m_socket = nullptr;
    ConnectionState m_state = ConnectionState::Offline;
    QTimer m_reconnectTimer;
    bool m_connectionDesired = false;
    int m_reconnectAttempt = 0;

    /// Batches submitted and not yet answered. §7.2 needs the outcomes in submission order and
    /// §7.1 needs a repeated `batchId` to re-emit rather than re-apply, so the id is the key
    /// and a retry of the same id replaces the entry.
    QHash<QString, OperationBatch> m_inFlight;

    /// Previews not yet sent. Cleared when the socket drops: a queued keystroke
    /// would go out later as if the editor were still there.
    DraftCoalescer m_drafts;
    QTimer m_draftTimer;

    enum class TransferState { None, UploadReady, UploadAck, DownloadMetadata, DownloadBytes };
    TransferState m_transferState = TransferState::None;
    UploadCallback m_uploadCallback;
    DownloadCallback m_downloadCallback;
    std::optional<AttachmentReference> m_uploadReference;
    std::optional<AttachmentReference> m_downloadReference;
    QString m_requestedDownloadDigest;
    QByteArray m_uploadBytes;
    QHash<QString, ConversationSearch::Callback> m_searchCallbacks;
};

} // namespace Wave::Wire
