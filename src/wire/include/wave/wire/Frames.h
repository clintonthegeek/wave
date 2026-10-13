// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Event.h"
#include "wave/Operation.h"
#include "wave/ConversationSearch.h"
#include "wave/Refusal.h"
#include "wave/Types.h"
#include "wave/WaveTransport.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <variant>

namespace Wave::Wire
{

/// ## Why this exists at all, when `LocalTransport` already speaks these types
///
/// T-202 is the second implementation of `WaveTransport`, and the point of a second
/// implementation is the seam, not the code. Everything the seam needs is already expressed
/// in `OperationBatch`, `Event` and `OperationOutcome`; what a socket adds is a **wire**, and
/// a wire is where two implementations quietly stop agreeing.
///
/// So the rules here are narrow on purpose:
///
///   * **The closed frame set.** The `FrameType` enum and `Frame` variant list every legal
///     client and server frame, including the separate Stage-8 robot first frame, and one
///     `Refusal` with no members. An unknown `type` decodes to *nothing* rather than to a best guess, because
///     guessing is how a peer ends up executing an instruction nobody wrote. `Membership` is
///     the ids this actor may read, and nothing about the ones they may not. `publish_draft`
///     and `draft` are the ephemeral pair (§9.4): a preview is not an event, and it is not
///     smuggled in as a flag on `submit`.
///   * **Canonical bytes travel verbatim.** An event's payload rides the wire as the exact
///     bytes `Canonical::payloadBytes` produced, inside a JSON string so nothing can re-encode
///     it. On arrival the receiver rebuilds the `Operation`, recomputes
///     `Canonical::eventId`, and **rejects the frame if it disagrees with the `event_id` that
///     came with it**. That check is the entire reason the payload is a string: a tampered or
///     mis-marshalled event cannot pass it, and there is no second encoding anywhere that
///     could disagree with the first.
///   * **No batch is carried without its content hash.** `Canonical::batchContentHash` already
///     exists for §7.1's dedupe, so §7.1 works across a network for free — provided the hash
///     is on the wire. A transport that dropped it would break idempotency the moment a retry
///     crossed a process boundary.
///
/// `Refused` carries no members and is the **only** thing a server may send for an
/// authorisation failure (§7.3). It is not an empty `Resolved` and not a `Failed`: a refusal
/// that carried a reason would be a channel.

enum class FrameType : std::uint8_t {
    // Client → server.
    Hello,
    Auth,
    Submit,
    Request,
    Subscribe,
    Unsubscribe,
    PublishDraft,
    WithdrawDraft,
    UploadAttachment,
    DownloadAttachment,
    Search,
    RobotHello,
    // Server → client.
    Welcome,
    UnsupportedVersion,
    Refused,
    Resolved,
    Events,
    HistoryMismatch,
    Membership,
    Draft,
    DraftWithdrawn,
    AttachmentUploadReady,
    AttachmentUploaded,
    AttachmentDownload,
    SearchResults,
};

QString frameTypeId(FrameType type);

/// Nothing for an unrecognised id. Deliberately: see the header on guessing.
std::optional<FrameType> frameTypeFromId(const QString &id);

/// Whether the *client* sends this. A server that receives one of its own frames, or a client
/// that receives a client frame, is talking to something that is not this protocol — and that
/// is worth refusing rather than ignoring, because ignoring a login frame looks exactly like a
/// client that failed to log in.
bool frameSentByClient(FrameType type);

// ---------------------------------------------------------------------------
// Client → server
// ---------------------------------------------------------------------------

/// §7.1's "envelope is authenticated": the credentials are in the first frame, not in every
/// batch. `password` is only ever sent on a first connection; a reconnect uses `Auth`.
struct Hello
{
    Actor user;
    QString password;
    struct Offer
    {
        /// False only for a pre-negotiation peer; that peer is protocol v1.
        bool present = false;
        /// Ascending, unique protocol versions. Empty is invalid when present.
        QList<int> supportedProtocols;
        /// Unique adapter ids understood by this client.
        QStringList documentAdapters;
    } offer;
};

/// A bearer token from an earlier `Welcome`. Preferred over re-sending a password, and the
/// reason a `Welcome` has to hand the token back at all.
struct Auth
{
    QByteArray token;
    Hello::Offer offer;
};

/// One §7.2 submission. `contentHash` is `Canonical::batchContentHash` and is **not** trusted:
/// the server recomputes it from `operations` and refuses a batch whose stated hash disagrees.
struct Submit
{
    ConversationId conversation;
    QString batchId;
    QList<Operation> operations;
    QString contentHash;
};

/// §9.1: events after `afterSeq`, optionally quoting the history hash the caller believes
/// holds there. Both endpoints are quoted because a bare sequence cursor cannot detect the two
/// ends disagreeing about the past.
struct Request
{
    ConversationId conversation;
    Seq afterSeq = NoSeq;
    HistoryExpectation history;
};

/// Both subscriptions are the same frame with a different intent, kept apart in the closed set
/// so a future one can differ without a protocol change being smuggled in as a flag.
///
/// `afterSeq` and `history` are §9.1's quote, the same fields `Request` carries. A subscribe
/// that named only an id would backfill a forked cache with a log it can only discard.
struct Subscribe
{
    ConversationId conversation;
    Seq afterSeq = NoSeq;
    HistoryExpectation history;
};

struct Unsubscribe
{
    ConversationId conversation;
};

/// §9.4. The publisher does not name themselves. The session already has.
struct PublishDraft
{
    DraftPreview draft;
};

struct WithdrawDraft
{
    ConversationId conversation;
    BlockId block;
};

/// Stage-8 user transfer metadata. Raw bytes follow in exactly one binary frame.
struct UploadAttachment
{
    ConversationId conversation;
    AttachmentReference reference;
};

struct DownloadAttachment
{
    ConversationId conversation;
    QString digest;
};

struct SearchRequestFrame
{
    QString requestId;
    SearchRequest request;
};

/// Stage-8 service authentication. This is a distinct first-frame shape from
/// human hello so robot credentials cannot be confused or payload-attributed.
struct RobotHello
{
    QString credentialId;
    QString secret;
    Hello::Offer offer;
};

// ---------------------------------------------------------------------------
// Server → client
// ---------------------------------------------------------------------------

struct Welcome
{
    Actor actor;
    QByteArray token;
    qint64 expiresAt = 0;
    std::optional<int> protocolVersion;
    std::optional<QString> documentAdapter;
};

/// Sent after credentials are authenticated when the peer's advertised protocol set has no
/// intersection with this server's. It carries no conversation or account information.
struct UnsupportedVersionFrame
{
    QList<int> supportedProtocols;
};

/// §7.3's constant. No members, by construction — the type cannot carry a reason.
struct RefusalFrame
{
    friend bool operator==(const RefusalFrame &, const RefusalFrame &) = default;
};

struct Resolved
{
    ConversationId conversation;
    QString batchId;
    QList<OperationOutcome> outcomes;
};

struct Events
{
    ConversationId conversation;
    Seq fromSeq = NoSeq;
    Seq toSeq = NoSeq;
    /// §9.1: the hash at `toSeq`, so the caller can quote it on its next request and the two
    /// ends can detect a divergence rather than carry one.
    HistoryHash historyHash;
    QList<Event> events;
};

struct HistoryMismatchFrame
{
    ConversationId conversation;
    Seq requestedAfter = NoSeq;
    HistoryHash expected;
    HistoryHash served;
};

/// §9.3. Ids this actor may currently read, in join order. Empty is a real answer.
/// No titles, counts, or hashes: any of those would say something about a conversation
/// the frame is not allowed to describe.
struct Membership
{
    QList<ConversationId> conversations;
};

/// §9.4, as relayed. `author` is the authenticated publisher, written by the host.
struct Draft
{
    Actor author;
    DraftPreview draft;
};

struct DraftWithdrawn
{
    Actor author;
    ConversationId conversation;
    BlockId block;
};

struct AttachmentUploadReady {};
struct AttachmentUploaded {};
struct AttachmentDownload
{
    AttachmentReference reference;
};

enum class SearchStatus : std::uint8_t { Ok, InvalidRequest, StaleCursor, Unavailable };

struct SearchResultsFrame
{
    QString requestId;
    SearchStatus status = SearchStatus::Ok;
    SearchPage page;
};

// ---------------------------------------------------------------------------

/// Every frame, and nothing else. A closed `std::variant` rather than a `QJsonObject` with a
/// type tag: a type tag plus an object bag is an untyped payload, and this codebase has a rule
/// about those.
using Frame = std::variant<Hello, Auth, RobotHello, Submit, Request, Subscribe, Unsubscribe, PublishDraft,
                           WithdrawDraft, UploadAttachment, DownloadAttachment, SearchRequestFrame, Welcome,
                           UnsupportedVersionFrame, RefusalFrame, Resolved, Events,
                           HistoryMismatchFrame, Membership, Draft, DraftWithdrawn,
                           AttachmentUploadReady, AttachmentUploaded, AttachmentDownload,
                           SearchResultsFrame>;

FrameType frameTypeOf(const Frame &frame);

/// The frame's bytes. Nothing when it cannot be encoded — which today means an operation whose
/// type has no id, so an unencodable frame is a programming error rather than a runtime state.
std::optional<QByteArray> encode(const Frame &frame);

/// The frame in `bytes`. Nothing for anything malformed: a bad `type`, a missing member, a
/// member of the wrong JSON kind, or an event whose recomputed `event_id` disagrees with the
/// one it arrived with.
///
/// Refusing rather than repairing is the whole policy. A transport that skipped an
/// unparseable field would deliver an event that differs from the one the host committed,
/// which is a silent divergence — the exact outcome §9.1's hash chain exists to prevent.
std::optional<Frame> decode(const QByteArray &bytes);

} // namespace Wave::Wire
