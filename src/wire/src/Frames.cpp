// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/wire/Frames.h"

#include "wave/Canonical.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>

#include <limits>

namespace Wave::Wire
{

namespace
{

QString typeId(FrameType type)
{
    switch (type) {
    case FrameType::Hello:
        return QStringLiteral("hello");
    case FrameType::Auth:
        return QStringLiteral("auth");
    case FrameType::Submit:
        return QStringLiteral("submit");
    case FrameType::Request:
        return QStringLiteral("request");
    case FrameType::Subscribe:
        return QStringLiteral("subscribe");
    case FrameType::Unsubscribe:
        return QStringLiteral("unsubscribe");
    case FrameType::PublishDraft:
        return QStringLiteral("publish_draft");
    case FrameType::WithdrawDraft:
        return QStringLiteral("withdraw_draft");
    case FrameType::UploadAttachment:
        return QStringLiteral("attachment_upload");
    case FrameType::DownloadAttachment:
        return QStringLiteral("attachment_download_request");
    case FrameType::Search:
        return QStringLiteral("search");
    case FrameType::RobotHello:
        return QStringLiteral("robot_hello");
    case FrameType::Welcome:
        return QStringLiteral("welcome");
    case FrameType::UnsupportedVersion:
        return QStringLiteral("unsupported_version");
    case FrameType::Refused:
        return QStringLiteral("refused");
    case FrameType::Resolved:
        return QStringLiteral("resolved");
    case FrameType::Events:
        return QStringLiteral("events");
    case FrameType::HistoryMismatch:
        return QStringLiteral("mismatch");
    case FrameType::Membership:
        return QStringLiteral("membership");
    case FrameType::Draft:
        return QStringLiteral("draft");
    case FrameType::DraftWithdrawn:
        return QStringLiteral("draft_withdrawn");
    case FrameType::AttachmentUploadReady:
        return QStringLiteral("attachment_upload_ready");
    case FrameType::AttachmentUploaded:
        return QStringLiteral("attachment_uploaded");
    case FrameType::AttachmentDownload:
        return QStringLiteral("attachment_download");
    case FrameType::SearchResults:
        return QStringLiteral("search_results");
    }
    return QString();
}

QString searchScopeId(SearchScope scope)
{
    switch (scope) {
    case SearchScope::Current: return QStringLiteral("current");
    case SearchScope::History: return QStringLiteral("history");
    case SearchScope::Both: return QStringLiteral("both");
    }
    return {};
}

std::optional<SearchScope> searchScopeFromId(const QString &id)
{
    if (id == QLatin1String("current")) return SearchScope::Current;
    if (id == QLatin1String("history")) return SearchScope::History;
    if (id == QLatin1String("both")) return SearchScope::Both;
    return std::nullopt;
}

QString searchSourceId(SearchSource source)
{
    return source == SearchSource::Current ? QStringLiteral("current")
                                           : QStringLiteral("history");
}

std::optional<SearchSource> searchSourceFromId(const QString &id)
{
    if (id == QLatin1String("current")) return SearchSource::Current;
    if (id == QLatin1String("history")) return SearchSource::History;
    return std::nullopt;
}

QString searchFieldId(SearchField field)
{
    switch (field) {
    case SearchField::Title: return QStringLiteral("title");
    case SearchField::Body: return QStringLiteral("body");
    case SearchField::AttachmentName: return QStringLiteral("attachment_name");
    }
    return {};
}

std::optional<SearchField> searchFieldFromId(const QString &id)
{
    if (id == QLatin1String("title")) return SearchField::Title;
    if (id == QLatin1String("body")) return SearchField::Body;
    if (id == QLatin1String("attachment_name")) return SearchField::AttachmentName;
    return std::nullopt;
}

QString searchStatusId(SearchStatus status)
{
    switch (status) {
    case SearchStatus::Ok: return QStringLiteral("ok");
    case SearchStatus::InvalidRequest: return QStringLiteral("invalid_request");
    case SearchStatus::StaleCursor: return QStringLiteral("stale_cursor");
    case SearchStatus::Unavailable: return QStringLiteral("unavailable");
    }
    return {};
}

std::optional<SearchStatus> searchStatusFromId(const QString &id)
{
    if (id == QLatin1String("ok")) return SearchStatus::Ok;
    if (id == QLatin1String("invalid_request")) return SearchStatus::InvalidRequest;
    if (id == QLatin1String("stale_cursor")) return SearchStatus::StaleCursor;
    if (id == QLatin1String("unavailable")) return SearchStatus::Unavailable;
    return std::nullopt;
}

bool validSearchRequestId(const QString &id)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"));
    return pattern.match(id).hasMatch();
}

/// Reads a member that must be a string. `ok` says whether it was, so one helper covers
/// "absent", "wrong kind" and "present" without three near-identical blocks per member.
QString requiredString(const QJsonObject &object, const QByteArray &key, bool *ok)
{
    const QJsonValue value = object.value(QLatin1String(key.constData()));
    if (!value.isString()) {
        *ok = false;
        return QString();
    }
    return value.toString();
}

/// Reads a member that must be a JSON integer. `QJsonValue::toInteger` would quietly accept a
/// double and truncate it, and a truncated sequence number is an event from the wrong place.
qint64 requiredInteger(const QJsonObject &object, const QByteArray &key, bool *ok)
{
    const QJsonValue value = object.value(QLatin1String(key.constData()));
    if (!value.isDouble()) {
        *ok = false;
        return 0;
    }
    const double raw = value.toDouble();
    // Outside this range a double has lost the integer's value, so treating it as one would be
    // a lie rather than a rounding.
    if (raw != static_cast<double>(static_cast<qlonglong>(raw))) {
        *ok = false;
        return 0;
    }
    return static_cast<qlonglong>(raw);
}

bool requiredBool(const QJsonObject &object, const QByteArray &key, bool *ok)
{
    const QJsonValue value = object.value(QLatin1String(key.constData()));
    if (!value.isBool()) {
        *ok = false;
        return false;
    }
    return value.toBool();
}

bool validOffer(const Hello::Offer &offer)
{
    if (!offer.present)
        return offer.supportedProtocols.isEmpty() && offer.documentAdapters.isEmpty();
    if (offer.supportedProtocols.isEmpty())
        return false;
    int previous = 0;
    for (int version : offer.supportedProtocols) {
        if (version <= previous)
            return false;
        previous = version;
    }
    QSet<QString> adapters;
    for (const QString &adapter : offer.documentAdapters) {
        if (adapter.isEmpty() || adapters.contains(adapter))
            return false;
        adapters.insert(adapter);
    }
    return true;
}

bool exactKeys(const QJsonObject &object, std::initializer_list<QString> keys)
{
    if (object.size() != static_cast<qsizetype>(keys.size()))
        return false;
    for (const QString &key : keys) {
        if (!object.contains(key))
            return false;
    }
    return true;
}

bool protocolListFromJson(const QJsonValue &value, QList<int> *protocols)
{
    if (!value.isArray())
        return false;
    int previous = 0;
    for (const QJsonValue &entry : value.toArray()) {
        if (!entry.isDouble())
            return false;
        const double raw = entry.toDouble();
        if (raw < 1 || raw > std::numeric_limits<int>::max()
            || raw != static_cast<double>(static_cast<int>(raw)) || raw <= previous)
            return false;
        previous = static_cast<int>(raw);
        protocols->append(previous);
    }
    return !protocols->isEmpty();
}

bool offerFromJson(const QJsonObject &object, Hello::Offer *offer)
{
    const bool hasProtocols = object.contains(QStringLiteral("supported_protocols"));
    const bool hasAdapters = object.contains(QStringLiteral("document_adapters"));
    if (!hasProtocols && !hasAdapters)
        return true;
    if (!hasProtocols || !hasAdapters)
        return false;
    offer->present = true;
    if (!protocolListFromJson(object.value(QStringLiteral("supported_protocols")),
                              &offer->supportedProtocols))
        return false;
    const QJsonValue adapters = object.value(QStringLiteral("document_adapters"));
    if (!adapters.isArray())
        return false;
    QSet<QString> seen;
    for (const QJsonValue &entry : adapters.toArray()) {
        if (!entry.isString() || entry.toString().isEmpty() || seen.contains(entry.toString()))
            return false;
        seen.insert(entry.toString());
        offer->documentAdapters.append(entry.toString());
    }
    return true;
}

/// The payload rides the wire as the *exact* canonical bytes, inside a JSON string.
///
/// This is the load-bearing choice in the whole file. `QJsonDocument` round-trips a JSON
/// *string* faithfully — whatever it escapes on the way out, it decodes on the way back — but a
/// JSON *value* it does not: a number, a key order, a `\uXXXX` escape can all come back
/// different, and one differing byte is a different canonical encoding and therefore a different
/// `event_id`. As a string, the bytes that `Canonical::payloadBytes` produced arrive intact and
/// the `event_id` check below is a real check rather than a comparison of two things this codec
/// mangled in different ways.
QByteArray payloadString(const Operation &operation)
{
    return Canonical::payloadBytes(operation);
}

std::optional<Operation> operationFromPayload(const OperationType type,
                                              const QByteArray &payload, bool *ok)
{
    auto decoded = Canonical::decodePayload(type, payload);
    if (!decoded.has_value()) {
        *ok = false;
        return std::nullopt;
    }
    return decoded;
}

// --- events -----------------------------------------------------------------

QJsonObject eventToJson(const Event &event)
{
    QJsonObject object;
    object.insert(QStringLiteral("event_id"), event.id.value);
    object.insert(QStringLiteral("conversation_id"), event.conversation.value);
    object.insert(QStringLiteral("seq"), static_cast<qlonglong>(event.seq.value));
    object.insert(QStringLiteral("actor"), event.actor.address);
    object.insert(QStringLiteral("occurred_at"), static_cast<qlonglong>(event.occurredAt));
    object.insert(QStringLiteral("recorded_at"), static_cast<qlonglong>(event.recordedAt));
    object.insert(QStringLiteral("type"), Canonical::operationTypeId(event.type()));
    object.insert(QStringLiteral("payload"), QString::fromUtf8(payloadString(event.operation)));
    object.insert(QStringLiteral("prev_hash"), QString::fromLatin1(event.prevHash.bytes().toHex()));
    object.insert(QStringLiteral("history_hash"),
                  QString::fromLatin1(event.historyHash.bytes().toHex()));
    return object;
}

/// Rebuilds an event and **checks its own `event_id`**.
///
/// The three derived members travel with the frame so a reader can see what the sender believed,
/// and so a mismatch is detectable. A frame whose recomputed id disagrees is dropped: it means
/// either a corrupted message or two peers that do not share a canonical encoding, and both are
/// things to stop on rather than paper over.
std::optional<Event> eventFromJson(const QJsonObject &object, bool *ok)
{
    Event event;
    event.id = EventId{requiredString(object, QByteArrayLiteral("event_id"), ok)};
    event.conversation = ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"),
                                                       ok)};
    event.seq = Seq{requiredInteger(object, QByteArrayLiteral("seq"), ok)};
    event.actor = Actor{requiredString(object, QByteArrayLiteral("actor"), ok)};
    event.occurredAt = requiredInteger(object, QByteArrayLiteral("occurred_at"), ok);
    event.recordedAt = requiredInteger(object, QByteArrayLiteral("recorded_at"), ok);

    const QString typeIdText = requiredString(object, QByteArrayLiteral("type"), ok);
    OperationType type = OperationType::CreateConversation;
    if (!*ok || !Canonical::operationTypeFromId(typeIdText, &type)) {
        *ok = false;
        return std::nullopt;
    }

    const QByteArray payload = requiredString(object, QByteArrayLiteral("payload"), ok).toUtf8();
    if (!*ok)
        return std::nullopt;
    const auto operation = operationFromPayload(type, payload, ok);
    if (!*ok || !operation.has_value())
        return std::nullopt;
    event.operation = *operation;

    event.prevHash = HistoryHash{QByteArray::fromHex(
        requiredString(object, QByteArrayLiteral("prev_hash"), ok).toLatin1())};
    event.historyHash = HistoryHash{QByteArray::fromHex(
        requiredString(object, QByteArrayLiteral("history_hash"), ok).toLatin1())};
    if (!*ok)
        return std::nullopt;

    if (Canonical::eventId(event) != event.id) {
        *ok = false;
        return std::nullopt;
    }
    return event;
}

// --- outcomes ----------------------------------------------------------------

QJsonObject outcomeToJson(const OperationOutcome &outcome)
{
    QJsonObject object;
    if (const auto *applied = std::get_if<Applied>(&outcome)) {
        object.insert(QStringLiteral("kind"), QStringLiteral("applied"));
        object.insert(QStringLiteral("seq"), static_cast<qlonglong>(applied->seq.value));
    } else if (const auto *rejected = std::get_if<Rejected>(&outcome)) {
        object.insert(QStringLiteral("kind"), QStringLiteral("rejected"));
        object.insert(QStringLiteral("reason"), rejectionReasonId(rejected->reason));
        object.insert(QStringLiteral("detail"), rejected->detail);
    } else if (std::holds_alternative<Refusal>(outcome)) {
        object.insert(QStringLiteral("kind"), QStringLiteral("refused"));
    } else if (const auto *failed = std::get_if<Failed>(&outcome)) {
        object.insert(QStringLiteral("kind"), QStringLiteral("failed"));
        object.insert(QStringLiteral("reason"), failed->reason);
        object.insert(QStringLiteral("retry"), failed->retryMeaningful);
    }
    return object;
}

std::optional<OperationOutcome> outcomeFromJson(const QJsonObject &object, bool *ok)
{
    const QString kind = requiredString(object, QByteArrayLiteral("kind"), ok);
    if (!*ok)
        return std::nullopt;

    if (kind == QLatin1String("applied"))
        return OperationOutcome{Applied{Seq{requiredInteger(object, QByteArrayLiteral("seq"), ok)}}};

    if (kind == QLatin1String("rejected")) {
        Rejected rejected;
        const QString reasonId = requiredString(object, QByteArrayLiteral("reason"), ok);
        if (!*ok || !rejectionReasonFromId(reasonId, &rejected.reason)) {
            *ok = false;
            return std::nullopt;
        }
        // A detail is permitted here and only here: a rejection implies the actor was already
        // entitled to the content, which is the whole difference between it and a refusal.
        rejected.detail = requiredString(object, QByteArrayLiteral("detail"), ok);
        if (!*ok)
            return std::nullopt;
        return OperationOutcome{rejected};
    }

    if (kind == QLatin1String("refused"))
        return OperationOutcome{Refusal::instance()};

    if (kind == QLatin1String("failed")) {
        Failed failed;
        failed.reason = requiredString(object, QByteArrayLiteral("reason"), ok);
        failed.retryMeaningful = requiredBool(object, QByteArrayLiteral("retry"), ok);
        if (!*ok)
            return std::nullopt;
        return OperationOutcome{failed};
    }

    *ok = false;
    return std::nullopt;
}

} // namespace

QString frameTypeId(FrameType type)
{
    return typeId(type);
}

std::optional<FrameType> frameTypeFromId(const QString &id)
{
    static const QList<FrameType> all{
        FrameType::Hello,       FrameType::Auth,         FrameType::Submit,
        FrameType::Request,      FrameType::Subscribe,    FrameType::Unsubscribe,
        FrameType::PublishDraft, FrameType::WithdrawDraft, FrameType::Welcome,
        FrameType::UnsupportedVersion, FrameType::Refused, FrameType::Resolved, FrameType::Events,
        FrameType::HistoryMismatch, FrameType::Membership, FrameType::Draft,
        FrameType::DraftWithdrawn, FrameType::UploadAttachment, FrameType::DownloadAttachment,
        FrameType::Search,
        FrameType::AttachmentUploadReady, FrameType::AttachmentUploaded,
        FrameType::AttachmentDownload, FrameType::SearchResults,
        FrameType::RobotHello,
    };
    for (FrameType candidate : all) {
        if (typeId(candidate) == id)
            return candidate;
    }
    return std::nullopt;
}

bool frameSentByClient(FrameType type)
{
    switch (type) {
    case FrameType::Hello:
    case FrameType::Auth:
    case FrameType::Submit:
    case FrameType::Request:
    case FrameType::Subscribe:
    case FrameType::Unsubscribe:
    case FrameType::PublishDraft:
    case FrameType::WithdrawDraft:
    case FrameType::UploadAttachment:
    case FrameType::DownloadAttachment:
    case FrameType::Search:
    case FrameType::RobotHello:
        return true;
    case FrameType::Welcome:
    case FrameType::UnsupportedVersion:
    case FrameType::Refused:
    case FrameType::Resolved:
    case FrameType::Events:
    case FrameType::HistoryMismatch:
    case FrameType::Membership:
    case FrameType::Draft:
    case FrameType::DraftWithdrawn:
    case FrameType::AttachmentUploadReady:
    case FrameType::AttachmentUploaded:
    case FrameType::AttachmentDownload:
    case FrameType::SearchResults:
        return false;
    }
    return false;
}

FrameType frameTypeOf(const Frame &frame)
{
    return std::visit(
        [](const auto &held) -> FrameType {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, Hello>)
                return FrameType::Hello;
            else if constexpr (std::is_same_v<T, Auth>)
                return FrameType::Auth;
            else if constexpr (std::is_same_v<T, Submit>)
                return FrameType::Submit;
            else if constexpr (std::is_same_v<T, Request>)
                return FrameType::Request;
            else if constexpr (std::is_same_v<T, Subscribe>)
                return FrameType::Subscribe;
            else if constexpr (std::is_same_v<T, Unsubscribe>)
                return FrameType::Unsubscribe;
            else if constexpr (std::is_same_v<T, PublishDraft>)
                return FrameType::PublishDraft;
            else if constexpr (std::is_same_v<T, WithdrawDraft>)
                return FrameType::WithdrawDraft;
            else if constexpr (std::is_same_v<T, UploadAttachment>)
                return FrameType::UploadAttachment;
            else if constexpr (std::is_same_v<T, DownloadAttachment>)
                return FrameType::DownloadAttachment;
            else if constexpr (std::is_same_v<T, SearchRequestFrame>)
                return FrameType::Search;
            else if constexpr (std::is_same_v<T, RobotHello>)
                return FrameType::RobotHello;
            else if constexpr (std::is_same_v<T, Welcome>)
                return FrameType::Welcome;
            else if constexpr (std::is_same_v<T, UnsupportedVersionFrame>)
                return FrameType::UnsupportedVersion;
            else if constexpr (std::is_same_v<T, RefusalFrame>)
                return FrameType::Refused;
            else if constexpr (std::is_same_v<T, Resolved>)
                return FrameType::Resolved;
            else if constexpr (std::is_same_v<T, Events>)
                return FrameType::Events;
            else if constexpr (std::is_same_v<T, HistoryMismatchFrame>)
                return FrameType::HistoryMismatch;
            else if constexpr (std::is_same_v<T, Membership>)
                return FrameType::Membership;
            else if constexpr (std::is_same_v<T, Draft>)
                return FrameType::Draft;
            else if constexpr (std::is_same_v<T, DraftWithdrawn>)
                return FrameType::DraftWithdrawn;
            else if constexpr (std::is_same_v<T, AttachmentUploadReady>)
                return FrameType::AttachmentUploadReady;
            else if constexpr (std::is_same_v<T, AttachmentUploaded>)
                return FrameType::AttachmentUploaded;
            else if constexpr (std::is_same_v<T, AttachmentDownload>)
                return FrameType::AttachmentDownload;
            else if constexpr (std::is_same_v<T, SearchResultsFrame>)
                return FrameType::SearchResults;
            else
                return FrameType::Refused;
        },
        frame);
}

std::optional<QByteArray> encode(const Frame &frame)
{
    if (const auto *publish = std::get_if<PublishDraft>(&frame)) {
        if (publish->draft.text.size() > DraftPreviewMaxChars)
            return std::nullopt;
    } else if (const auto *draft = std::get_if<Draft>(&frame)) {
        if (draft->draft.text.size() > DraftPreviewMaxChars)
            return std::nullopt;
    }
    if (const auto *hello = std::get_if<Hello>(&frame); hello && !validOffer(hello->offer))
        return std::nullopt;
    if (const auto *auth = std::get_if<Auth>(&frame); auth && !validOffer(auth->offer))
        return std::nullopt;
    if (const auto *robot = std::get_if<RobotHello>(&frame)) {
        static const QRegularExpression secretPattern(QStringLiteral("^[0-9a-f]{64}$"));
        if (!validSearchRequestId(robot->credentialId) || !secretPattern.match(robot->secret).hasMatch()
            || !validOffer(robot->offer))
            return std::nullopt;
    }
    if (const auto *search = std::get_if<SearchRequestFrame>(&frame)) {
        if (!validSearchRequestId(search->requestId)
            || searchUnicodeScalarCount(search->request.query) > 256
            || search->request.query.trimmed().isEmpty()
            || search->request.limit < 1 || search->request.limit > 100
            || search->request.cursor.size() > 64
            || searchScopeId(search->request.scope).isEmpty())
            return std::nullopt;
    }
    if (const auto *results = std::get_if<SearchResultsFrame>(&frame)) {
        if (!validSearchRequestId(results->requestId)
            || results->page.results.size() > 100
            || (results->status != SearchStatus::Ok
                && (!results->page.results.isEmpty() || results->page.nextCursor)))
            return std::nullopt;
        for (const SearchResult &result : results->page.results) {
            if (result.conversation.isNull() || result.seq.value < 0
                || searchUnicodeScalarCount(result.snippet) > 160)
                return std::nullopt;
        }
        if (results->page.nextCursor && results->page.nextCursor->size() > 64)
            return std::nullopt;
    }
    if (const auto *unsupported = std::get_if<UnsupportedVersionFrame>(&frame)) {
        Hello::Offer check{true, unsupported->supportedProtocols, {}};
        if (!validOffer(check))
            return std::nullopt;
    }
    if (const auto *welcome = std::get_if<Welcome>(&frame)) {
        if (!welcome->protocolVersion.has_value() && welcome->documentAdapter.has_value())
            return std::nullopt;
        if (welcome->protocolVersion.has_value() && *welcome->protocolVersion < 1)
            return std::nullopt;
        if (welcome->protocolVersion == 1 && welcome->documentAdapter.has_value())
            return std::nullopt;
        if (welcome->protocolVersion.has_value() && *welcome->protocolVersion >= 2
            && (!welcome->documentAdapter.has_value() || welcome->documentAdapter->isEmpty()))
            return std::nullopt;
    }

    QJsonObject object;
    object.insert(QStringLiteral("type"), typeId(frameTypeOf(frame)));

    std::visit(
        [&object](const auto &held) {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, Hello>) {
                object.insert(QStringLiteral("user"), held.user.address);
                object.insert(QStringLiteral("password"), held.password);
                if (held.offer.present) {
                    QJsonArray protocols;
                    for (int version : held.offer.supportedProtocols)
                        protocols.append(version);
                    QJsonArray adapters;
                    for (const QString &adapter : held.offer.documentAdapters)
                        adapters.append(adapter);
                    object.insert(QStringLiteral("supported_protocols"), protocols);
                    object.insert(QStringLiteral("document_adapters"), adapters);
                }
            } else if constexpr (std::is_same_v<T, Auth>) {
                object.insert(QStringLiteral("token"), QString::fromLatin1(held.token.toHex()));
                if (held.offer.present) {
                    QJsonArray protocols;
                    for (int version : held.offer.supportedProtocols)
                        protocols.append(version);
                    QJsonArray adapters;
                    for (const QString &adapter : held.offer.documentAdapters)
                        adapters.append(adapter);
                    object.insert(QStringLiteral("supported_protocols"), protocols);
                    object.insert(QStringLiteral("document_adapters"), adapters);
                }
            } else if constexpr (std::is_same_v<T, RobotHello>) {
                object.insert(QStringLiteral("credential_id"), held.credentialId);
                object.insert(QStringLiteral("secret"), held.secret);
                QJsonArray protocols;
                for (int version : held.offer.supportedProtocols)
                    protocols.append(version);
                QJsonArray adapters;
                for (const QString &adapter : held.offer.documentAdapters)
                    adapters.append(adapter);
                object.insert(QStringLiteral("supported_protocols"), protocols);
                object.insert(QStringLiteral("document_adapters"), adapters);
            } else if constexpr (std::is_same_v<T, Submit>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("batch_id"), held.batchId);
                object.insert(QStringLiteral("content_hash"), held.contentHash);
                // Each operation is `{type, payload}` — the same shape an event uses. A bare
                // payload string cannot work: `decodePayload` is keyed by type, and the
                // canonical bytes of a `block.insert` do not say they are one. The type sits in
                // the envelope and the canonical bytes stay a string, so nothing re-encodes them.
                QJsonArray operations;
                for (const Operation &operation : held.operations) {
                    QJsonObject entry;
                    entry.insert(QStringLiteral("type"),
                                 Canonical::operationTypeId(operationType(operation)));
                    entry.insert(QStringLiteral("payload"),
                                 QString::fromUtf8(payloadString(operation)));
                    operations.append(entry);
                }
                object.insert(QStringLiteral("operations"), operations);
            } else if constexpr (std::is_same_v<T, Request>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("after_seq"), static_cast<qlonglong>(held.afterSeq.value));
                object.insert(QStringLiteral("verify"), held.history.verify);
                object.insert(QStringLiteral("expected_hash"),
                              QString::fromLatin1(held.history.expected.bytes().toHex()));
            } else if constexpr (std::is_same_v<T, Subscribe>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("after_seq"), static_cast<qlonglong>(held.afterSeq.value));
                object.insert(QStringLiteral("verify"), held.history.verify);
                object.insert(QStringLiteral("expected_hash"),
                              QString::fromLatin1(held.history.expected.bytes().toHex()));
            } else if constexpr (std::is_same_v<T, Unsubscribe>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
            } else if constexpr (std::is_same_v<T, PublishDraft>) {
                object.insert(QStringLiteral("conversation_id"), held.draft.conversation.value);
                object.insert(QStringLiteral("block_id"), held.draft.block.value);
                object.insert(QStringLiteral("revision"),
                              static_cast<qlonglong>(held.draft.baseRevision.value));
                object.insert(QStringLiteral("text"), held.draft.text);
                object.insert(QStringLiteral("cursor"), held.draft.cursor);
            } else if constexpr (std::is_same_v<T, WithdrawDraft>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("block_id"), held.block.value);
            } else if constexpr (std::is_same_v<T, UploadAttachment>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("digest"), held.reference.digest());
                object.insert(QStringLiteral("media_type"), held.reference.mediaType());
                object.insert(QStringLiteral("size"), static_cast<double>(held.reference.size()));
                object.insert(QStringLiteral("name"), held.reference.name());
            } else if constexpr (std::is_same_v<T, DownloadAttachment>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("digest"), held.digest);
            } else if constexpr (std::is_same_v<T, SearchRequestFrame>) {
                object.insert(QStringLiteral("request_id"), held.requestId);
                object.insert(QStringLiteral("query"), held.request.query);
                object.insert(QStringLiteral("scope"), searchScopeId(held.request.scope));
                object.insert(QStringLiteral("limit"), held.request.limit);
                object.insert(QStringLiteral("cursor"), held.request.cursor);
            } else if constexpr (std::is_same_v<T, Welcome>) {
                object.insert(QStringLiteral("actor"), held.actor.address);
                object.insert(QStringLiteral("token"), QString::fromLatin1(held.token.toHex()));
                object.insert(QStringLiteral("expires_at"), static_cast<qlonglong>(held.expiresAt));
                if (held.protocolVersion.has_value()) {
                    object.insert(QStringLiteral("protocol_version"), *held.protocolVersion);
                    object.insert(QStringLiteral("document_adapter"),
                                  held.documentAdapter.has_value()
                                      ? QJsonValue(*held.documentAdapter)
                                      : QJsonValue(QJsonValue::Null));
                }
            } else if constexpr (std::is_same_v<T, UnsupportedVersionFrame>) {
                QJsonArray protocols;
                for (int version : held.supportedProtocols)
                    protocols.append(version);
                object.insert(QStringLiteral("supported_protocols"), protocols);
            } else if constexpr (std::is_same_v<T, Resolved>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("batch_id"), held.batchId);
                QJsonArray outcomes;
                for (const OperationOutcome &outcome : held.outcomes)
                    outcomes.append(outcomeToJson(outcome));
                object.insert(QStringLiteral("outcomes"), outcomes);
            } else if constexpr (std::is_same_v<T, Events>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("from_seq"), static_cast<qlonglong>(held.fromSeq.value));
                object.insert(QStringLiteral("to_seq"), static_cast<qlonglong>(held.toSeq.value));
                object.insert(QStringLiteral("history_hash"),
                              QString::fromLatin1(held.historyHash.bytes().toHex()));
                QJsonArray events;
                for (const Event &event : held.events)
                    events.append(eventToJson(event));
                object.insert(QStringLiteral("events"), events);
            } else if constexpr (std::is_same_v<T, HistoryMismatchFrame>) {
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("requested_after"), static_cast<qlonglong>(held.requestedAfter.value));
                object.insert(QStringLiteral("expected"),
                              QString::fromLatin1(held.expected.bytes().toHex()));
                object.insert(QStringLiteral("served"),
                              QString::fromLatin1(held.served.bytes().toHex()));
            } else if constexpr (std::is_same_v<T, Membership>) {
                QJsonArray conversations;
                for (const ConversationId &conversation : held.conversations)
                    conversations.append(conversation.value);
                object.insert(QStringLiteral("conversations"), conversations);
            } else if constexpr (std::is_same_v<T, Draft>) {
                object.insert(QStringLiteral("actor"), held.author.address);
                object.insert(QStringLiteral("conversation_id"), held.draft.conversation.value);
                object.insert(QStringLiteral("block_id"), held.draft.block.value);
                object.insert(QStringLiteral("revision"),
                              static_cast<qlonglong>(held.draft.baseRevision.value));
                object.insert(QStringLiteral("text"), held.draft.text);
                object.insert(QStringLiteral("cursor"), held.draft.cursor);
            } else if constexpr (std::is_same_v<T, DraftWithdrawn>) {
                object.insert(QStringLiteral("actor"), held.author.address);
                object.insert(QStringLiteral("conversation_id"), held.conversation.value);
                object.insert(QStringLiteral("block_id"), held.block.value);
            } else if constexpr (std::is_same_v<T, AttachmentDownload>) {
                object.insert(QStringLiteral("digest"), held.reference.digest());
                object.insert(QStringLiteral("media_type"), held.reference.mediaType());
                object.insert(QStringLiteral("size"), static_cast<double>(held.reference.size()));
                object.insert(QStringLiteral("name"), held.reference.name());
            } else if constexpr (std::is_same_v<T, SearchResultsFrame>) {
                object.insert(QStringLiteral("request_id"), held.requestId);
                object.insert(QStringLiteral("status"), searchStatusId(held.status));
                QJsonArray results;
                for (const SearchResult &result : held.page.results) {
                    QJsonObject item;
                    item.insert(QStringLiteral("conversation"), result.conversation.value);
                    item.insert(QStringLiteral("block"), result.block
                        ? QJsonValue(result.block->value) : QJsonValue(QJsonValue::Null));
                    item.insert(QStringLiteral("seq"), static_cast<qlonglong>(result.seq.value));
                    item.insert(QStringLiteral("source"), searchSourceId(result.source));
                    item.insert(QStringLiteral("field"), searchFieldId(result.field));
                    item.insert(QStringLiteral("snippet"), result.snippet);
                    results.append(item);
                }
                object.insert(QStringLiteral("results"), results);
                object.insert(QStringLiteral("next_cursor"), held.page.nextCursor
                    ? QJsonValue(*held.page.nextCursor) : QJsonValue(QJsonValue::Null));
            }
            // `RefusalFrame` and `Unsubscribe` need no other members, and
            // `RefusalFrame` must have none: that is §7.3.
        },
        frame);

    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::optional<Frame> decode(const QByteArray &bytes)
{
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;

    const QJsonObject object = document.object();
    bool ok = true;

    const auto type = frameTypeFromId(requiredString(object, QByteArrayLiteral("type"), &ok));
    if (!ok || !type.has_value())
        return std::nullopt;

    switch (*type) {
    case FrameType::Hello: {
        Hello hello;
        hello.user = Actor{requiredString(object, QByteArrayLiteral("user"), &ok)};
        hello.password = requiredString(object, QByteArrayLiteral("password"), &ok);
        ok = ok && offerFromJson(object, &hello.offer);
        return ok ? std::optional<Frame>(hello) : std::nullopt;
    }
    case FrameType::Auth: {
        Auth auth;
        auth.token = QByteArray::fromHex(requiredString(object, QByteArrayLiteral("token"), &ok)
                                             .toLatin1());
        ok = ok && offerFromJson(object, &auth.offer);
        return ok ? std::optional<Frame>(auth) : std::nullopt;
    }
    case FrameType::RobotHello: {
        if (!exactKeys(object, {QStringLiteral("type"), QStringLiteral("credential_id"),
                                QStringLiteral("secret"), QStringLiteral("supported_protocols"),
                                QStringLiteral("document_adapters")}))
            return std::nullopt;
        RobotHello robot;
        robot.credentialId = requiredString(object, QByteArrayLiteral("credential_id"), &ok);
        robot.secret = requiredString(object, QByteArrayLiteral("secret"), &ok);
        ok = ok && offerFromJson(object, &robot.offer);
        static const QRegularExpression secretPattern(QStringLiteral("^[0-9a-f]{64}$"));
        if (!ok || !validSearchRequestId(robot.credentialId)
            || !secretPattern.match(robot.secret).hasMatch() || !validOffer(robot.offer))
            return std::nullopt;
        return Frame{robot};
    }
    case FrameType::Submit: {
        Submit submit;
        submit.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        submit.batchId = requiredString(object, QByteArrayLiteral("batch_id"), &ok);
        submit.contentHash = requiredString(object, QByteArrayLiteral("content_hash"), &ok);
        const QJsonValue array = object.value(QStringLiteral("operations"));
        if (!ok || !array.isArray())
            return std::nullopt;
        for (const QJsonValue &value : array.toArray()) {
            if (!value.isObject()) {
                ok = false;
                break;
            }
            const QJsonObject entry = value.toObject();
            OperationType type = OperationType::CreateConversation;
            if (!Canonical::operationTypeFromId(
                    requiredString(entry, QByteArrayLiteral("type"), &ok), &type)) {
                ok = false;
                break;
            }
            const QByteArray payload =
                requiredString(entry, QByteArrayLiteral("payload"), &ok).toUtf8();
            if (!ok)
                break;
            const auto operation = operationFromPayload(type, payload, &ok);
            if (!ok || !operation.has_value()) {
                ok = false;
                break;
            }
            submit.operations.append(*operation);
        }
        return ok ? std::optional<Frame>(submit) : std::nullopt;
    }
    case FrameType::Request: {
        Request request;
        request.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        request.afterSeq = Seq{requiredInteger(object, QByteArrayLiteral("after_seq"), &ok)};
        request.history.verify = requiredBool(object, QByteArrayLiteral("verify"), &ok);
        request.history.expected = HistoryHash{QByteArray::fromHex(
            requiredString(object, QByteArrayLiteral("expected_hash"), &ok).toLatin1())};
        return ok ? std::optional<Frame>(request) : std::nullopt;
    }
    case FrameType::Subscribe: {
        Subscribe subscribe;
        subscribe.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        subscribe.afterSeq = Seq{requiredInteger(object, QByteArrayLiteral("after_seq"), &ok)};
        subscribe.history.verify = requiredBool(object, QByteArrayLiteral("verify"), &ok);
        subscribe.history.expected = HistoryHash{QByteArray::fromHex(
            requiredString(object, QByteArrayLiteral("expected_hash"), &ok).toLatin1())};
        return ok ? std::optional<Frame>(subscribe) : std::nullopt;
    }
    case FrameType::PublishDraft:
    case FrameType::Draft: {
        DraftPreview preview;
        preview.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        preview.block = BlockId{requiredString(object, QByteArrayLiteral("block_id"), &ok)};
        preview.baseRevision = Revision{requiredInteger(object, QByteArrayLiteral("revision"), &ok)};
        preview.text = requiredString(object, QByteArrayLiteral("text"), &ok);
        const qint64 cursor = requiredInteger(object, QByteArrayLiteral("cursor"), &ok);
        // A preview with no block cannot be drawn, and a cursor past what an int
        // holds is not a caret. Over-long text is not a paragraph someone is typing.
        if (!ok || preview.conversation.value.isEmpty() || preview.block.value.isEmpty()
            || cursor < 0 || cursor > std::numeric_limits<int>::max()
            || preview.text.size() > DraftPreviewMaxChars)
            return std::nullopt;
        preview.cursor = static_cast<int>(cursor);
        if (*type == FrameType::PublishDraft)
            return Frame{PublishDraft{preview}};
        Draft relayed;
        relayed.author = Actor{requiredString(object, QByteArrayLiteral("actor"), &ok)};
        relayed.draft = preview;
        if (!ok || relayed.author.address.isEmpty())
            return std::nullopt;
        return Frame{relayed};
    }
    case FrameType::WithdrawDraft: {
        WithdrawDraft withdraw;
        withdraw.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        withdraw.block = BlockId{requiredString(object, QByteArrayLiteral("block_id"), &ok)};
        if (!ok || withdraw.conversation.value.isEmpty() || withdraw.block.value.isEmpty())
            return std::nullopt;
        return Frame{withdraw};
    }
    case FrameType::UploadAttachment: {
        if (!exactKeys(object, {QStringLiteral("type"), QStringLiteral("conversation_id"),
                                QStringLiteral("digest"), QStringLiteral("media_type"),
                                QStringLiteral("size"), QStringLiteral("name")}))
            return std::nullopt;
        const ConversationId conversation{
            requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        const QString digest = requiredString(object, QByteArrayLiteral("digest"), &ok);
        const QString mediaType = requiredString(object, QByteArrayLiteral("media_type"), &ok);
        const qint64 size = requiredInteger(object, QByteArrayLiteral("size"), &ok);
        const QString name = requiredString(object, QByteArrayLiteral("name"), &ok);
        const auto reference = ok ? AttachmentReference::create(digest, mediaType, size, name)
                                  : std::nullopt;
        if (!reference || conversation.value.isEmpty())
            return std::nullopt;
        return Frame{UploadAttachment{conversation, *reference}};
    }
    case FrameType::DownloadAttachment: {
        if (!exactKeys(object, {QStringLiteral("type"), QStringLiteral("conversation_id"),
                                QStringLiteral("digest")}))
            return std::nullopt;
        DownloadAttachment request;
        request.conversation = ConversationId{
            requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        request.digest = requiredString(object, QByteArrayLiteral("digest"), &ok);
        if (!ok || request.conversation.value.isEmpty()
            || !QRegularExpression(QStringLiteral("^sha256:[0-9a-f]{64}$"))
                    .match(request.digest).hasMatch())
            return std::nullopt;
        return Frame{request};
    }
    case FrameType::Search: {
        if (!exactKeys(object, {QStringLiteral("type"), QStringLiteral("request_id"),
                                QStringLiteral("query"), QStringLiteral("scope"),
                                QStringLiteral("limit"), QStringLiteral("cursor")}))
            return std::nullopt;
        SearchRequestFrame search;
        search.requestId = requiredString(object, QByteArrayLiteral("request_id"), &ok);
        search.request.query = requiredString(object, QByteArrayLiteral("query"), &ok);
        const auto scope = searchScopeFromId(
            requiredString(object, QByteArrayLiteral("scope"), &ok));
        const qint64 limit = requiredInteger(object, QByteArrayLiteral("limit"), &ok);
        search.request.cursor = requiredString(object, QByteArrayLiteral("cursor"), &ok);
        if (!ok || !validSearchRequestId(search.requestId) || !scope
            || searchUnicodeScalarCount(search.request.query) > 256
            || search.request.query.trimmed().isEmpty() || limit < 1 || limit > 100
            || search.request.cursor.size() > 64)
            return std::nullopt;
        search.request.scope = *scope;
        search.request.limit = static_cast<int>(limit);
        return Frame{search};
    }
    case FrameType::DraftWithdrawn: {
        DraftWithdrawn withdrawn;
        withdrawn.author = Actor{requiredString(object, QByteArrayLiteral("actor"), &ok)};
        withdrawn.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        withdrawn.block = BlockId{requiredString(object, QByteArrayLiteral("block_id"), &ok)};
        if (!ok || withdrawn.author.address.isEmpty() || withdrawn.conversation.value.isEmpty()
            || withdrawn.block.value.isEmpty())
            return std::nullopt;
        return Frame{withdrawn};
    }
    case FrameType::AttachmentUploadReady:
        if (!exactKeys(object, {QStringLiteral("type")}))
            return std::nullopt;
        return Frame{AttachmentUploadReady{}};
    case FrameType::AttachmentUploaded:
        if (!exactKeys(object, {QStringLiteral("type")}))
            return std::nullopt;
        return Frame{AttachmentUploaded{}};
    case FrameType::AttachmentDownload: {
        if (!exactKeys(object, {QStringLiteral("type"), QStringLiteral("digest"),
                                QStringLiteral("media_type"), QStringLiteral("size"),
                                QStringLiteral("name")}))
            return std::nullopt;
        const QString digest = requiredString(object, QByteArrayLiteral("digest"), &ok);
        const QString mediaType = requiredString(object, QByteArrayLiteral("media_type"), &ok);
        const qint64 size = requiredInteger(object, QByteArrayLiteral("size"), &ok);
        const QString name = requiredString(object, QByteArrayLiteral("name"), &ok);
        const auto reference = ok ? AttachmentReference::create(digest, mediaType, size, name)
                                  : std::nullopt;
        if (!reference)
            return std::nullopt;
        return Frame{AttachmentDownload{*reference}};
    }
    case FrameType::SearchResults: {
        if (!exactKeys(object, {QStringLiteral("type"), QStringLiteral("request_id"),
                                QStringLiteral("status"), QStringLiteral("results"),
                                QStringLiteral("next_cursor")}))
            return std::nullopt;
        SearchResultsFrame response;
        response.requestId = requiredString(object, QByteArrayLiteral("request_id"), &ok);
        const auto status = searchStatusFromId(
            requiredString(object, QByteArrayLiteral("status"), &ok));
        const QJsonValue resultsValue = object.value(QStringLiteral("results"));
        const QJsonValue cursorValue = object.value(QStringLiteral("next_cursor"));
        if (!ok || !validSearchRequestId(response.requestId) || !status
            || !resultsValue.isArray() || resultsValue.toArray().size() > 100)
            return std::nullopt;
        response.status = *status;
        for (const QJsonValue &value : resultsValue.toArray()) {
            if (!value.isObject())
                return std::nullopt;
            const QJsonObject item = value.toObject();
            if (!exactKeys(item, {QStringLiteral("conversation"), QStringLiteral("block"),
                                  QStringLiteral("seq"), QStringLiteral("source"),
                                  QStringLiteral("field"), QStringLiteral("snippet")}))
                return std::nullopt;
            SearchResult result;
            result.conversation = ConversationId{
                requiredString(item, QByteArrayLiteral("conversation"), &ok)};
            const QJsonValue blockValue = item.value(QStringLiteral("block"));
            if (blockValue.isString())
                result.block = BlockId{blockValue.toString()};
            else if (!blockValue.isNull())
                ok = false;
            const qint64 seq = requiredInteger(item, QByteArrayLiteral("seq"), &ok);
            const auto source = searchSourceFromId(
                requiredString(item, QByteArrayLiteral("source"), &ok));
            const auto field = searchFieldFromId(
                requiredString(item, QByteArrayLiteral("field"), &ok));
            result.snippet = requiredString(item, QByteArrayLiteral("snippet"), &ok);
            if (!ok || !source || !field || result.conversation.isNull() || seq < 0
                || (result.block && result.block->value.isEmpty())
                || searchUnicodeScalarCount(result.snippet) > 160)
                return std::nullopt;
            result.seq = Seq{seq};
            result.source = *source;
            result.field = *field;
            response.page.results.append(result);
        }
        if (cursorValue.isString()) {
            response.page.nextCursor = cursorValue.toString();
            if (response.page.nextCursor->isEmpty() || response.page.nextCursor->size() > 64)
                return std::nullopt;
        } else if (!cursorValue.isNull()) {
            return std::nullopt;
        }
        if (response.status != SearchStatus::Ok
            && (!response.page.results.isEmpty() || response.page.nextCursor))
            return std::nullopt;
        return Frame{response};
    }
    case FrameType::Unsubscribe:
        return Frame{Unsubscribe{ConversationId{
            requiredString(object, QByteArrayLiteral("conversation_id"), &ok)}}};
    case FrameType::Welcome: {
        Welcome welcome;
        welcome.actor = Actor{requiredString(object, QByteArrayLiteral("actor"), &ok)};
        welcome.token = QByteArray::fromHex(requiredString(object, QByteArrayLiteral("token"), &ok)
                                                .toLatin1());
        welcome.expiresAt = requiredInteger(object, QByteArrayLiteral("expires_at"), &ok);
        const bool hasVersion = object.contains(QStringLiteral("protocol_version"));
        const bool hasAdapter = object.contains(QStringLiteral("document_adapter"));
        if (hasVersion != hasAdapter)
            ok = false;
        if (hasVersion) {
            const qint64 version = requiredInteger(object, QByteArrayLiteral("protocol_version"), &ok);
            if (version < 1 || version > std::numeric_limits<int>::max())
                ok = false;
            else
                welcome.protocolVersion = static_cast<int>(version);
            const QJsonValue adapter = object.value(QStringLiteral("document_adapter"));
            if (adapter.isString())
                welcome.documentAdapter = adapter.toString();
            else if (!adapter.isNull())
                ok = false;
            if (welcome.protocolVersion == 1 && welcome.documentAdapter.has_value())
                ok = false;
            if (welcome.protocolVersion.has_value() && *welcome.protocolVersion >= 2
                && (!welcome.documentAdapter.has_value() || welcome.documentAdapter->isEmpty()))
                ok = false;
        }
        return ok ? std::optional<Frame>(welcome) : std::nullopt;
    }
    case FrameType::UnsupportedVersion: {
        UnsupportedVersionFrame unsupported;
        ok = protocolListFromJson(object.value(QStringLiteral("supported_protocols")),
                                  &unsupported.supportedProtocols);
        return ok ? std::optional<Frame>(unsupported) : std::nullopt;
    }
    case FrameType::Refused:
        return Frame{RefusalFrame{}};
    case FrameType::Resolved: {
        Resolved resolved;
        resolved.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        resolved.batchId = requiredString(object, QByteArrayLiteral("batch_id"), &ok);
        const QJsonValue array = object.value(QStringLiteral("outcomes"));
        if (!ok || !array.isArray())
            return std::nullopt;
        for (const QJsonValue &value : array.toArray()) {
            if (!value.isObject()) {
                ok = false;
                break;
            }
            const auto outcome = outcomeFromJson(value.toObject(), &ok);
            if (!ok || !outcome.has_value())
                return std::nullopt;
            resolved.outcomes.append(*outcome);
        }
        return ok ? std::optional<Frame>(resolved) : std::nullopt;
    }
    case FrameType::Events: {
        Events events;
        events.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        events.fromSeq = Seq{requiredInteger(object, QByteArrayLiteral("from_seq"), &ok)};
        events.toSeq = Seq{requiredInteger(object, QByteArrayLiteral("to_seq"), &ok)};
        events.historyHash = HistoryHash{QByteArray::fromHex(
            requiredString(object, QByteArrayLiteral("history_hash"), &ok).toLatin1())};
        const QJsonValue array = object.value(QStringLiteral("events"));
        if (!ok || !array.isArray())
            return std::nullopt;
        for (const QJsonValue &value : array.toArray()) {
            if (!value.isObject()) {
                ok = false;
                break;
            }
            const auto event = eventFromJson(value.toObject(), &ok);
            if (!ok || !event.has_value())
                return std::nullopt;
            events.events.append(*event);
        }
        return ok ? std::optional<Frame>(events) : std::nullopt;
    }
    case FrameType::HistoryMismatch: {
        HistoryMismatchFrame mismatch;
        mismatch.conversation =
            ConversationId{requiredString(object, QByteArrayLiteral("conversation_id"), &ok)};
        mismatch.requestedAfter =
            Seq{requiredInteger(object, QByteArrayLiteral("requested_after"), &ok)};
        mismatch.expected = HistoryHash{QByteArray::fromHex(
            requiredString(object, QByteArrayLiteral("expected"), &ok).toLatin1())};
        mismatch.served = HistoryHash{QByteArray::fromHex(
            requiredString(object, QByteArrayLiteral("served"), &ok).toLatin1())};
        return ok ? std::optional<Frame>(mismatch) : std::nullopt;
    }
    case FrameType::Membership: {
        Membership membership;
        const QJsonValue array = object.value(QStringLiteral("conversations"));
        if (!array.isArray())
            return std::nullopt;
        for (const QJsonValue &value : array.toArray()) {
            if (!value.isString())
                return std::nullopt;
            membership.conversations.append(ConversationId{value.toString()});
        }
        return Frame{membership};
    }
    }
    return std::nullopt;
}

} // namespace Wave::Wire
