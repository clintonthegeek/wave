// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Canonical.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace Wave
{
namespace Canonical
{

// ---------------------------------------------------------------------------
// JSON primitives (CE-1 rules 1-5)
// ---------------------------------------------------------------------------

QByteArray jsonString(const QString &value)
{
    // Encode first, escape second. Escaping the UTF-8 bytes rather than the
    // QString is what makes rule 3 mechanical: every code point below U+0020 is
    // a single byte in UTF-8, so one pass over the bytes covers both the ASCII
    // escapes and the \u00xx ones without decoding anything back.
    //
    // Qt replaces an unpaired surrogate with '?' on UTF-8 encoding. That is a
    // lossy path and it is recorded here rather than papered over: a QString
    // holding an unpaired surrogate cannot come from a well-formed event, and if
    // one ever does the content hash is at least stable for a given input.
    const QByteArray utf8 = value.toUtf8();

    QByteArray out;
    out.reserve(utf8.size() + 2);
    out.append('"');
    for (const char c : utf8) {
        const auto byte = static_cast<unsigned char>(c);
        switch (byte) {
        case '"':
            out.append("\\\"");
            break;
        case '\\':
            out.append("\\\\");
            break;
        case '\b':
            out.append("\\b");
            break;
        case '\t':
            out.append("\\t");
            break;
        case '\n':
            out.append("\\n");
            break;
        case '\f':
            out.append("\\f");
            break;
        case '\r':
            out.append("\\r");
            break;
        default:
            if (byte < 0x20) {
                out.append(QByteArrayLiteral("\\u00")
                               .append(QByteArray::number(byte, 16)
                                           .rightJustified(2, '0')));
            } else {
                // Everything else raw, including '/', DEL and every byte of a
                // multi-byte sequence. Escaping any of those is the most common
                // way two canonical JSON writers stop agreeing.
                out.append(c);
            }
            break;
        }
    }
    out.append('"');
    return out;
}

QByteArray jsonInteger(qint64 value)
{
    // QByteArray::number is base 10 with no padding, which is exactly rule 4.
    // There is deliberately no double, no locale and no thousands separator in
    // this path: RFC 8785's ECMAScript number formatting is the part of the
    // JCS rules that a canonical *integer* encoding should not inherit.
    return QByteArray::number(value);
}

QByteArray jsonObject(const QList<QPair<QByteArray, QByteArray>> &orderedMembers)
{
    Q_ASSERT(std::is_sorted(orderedMembers.cbegin(), orderedMembers.cend(), [](const auto &a, const auto &b) {
        return a.first < b.first;
    }));
    Q_ASSERT(std::adjacent_find(orderedMembers.cbegin(), orderedMembers.cend(), [](const auto &a, const auto &b) {
        return a.first == b.first;
        })
        == orderedMembers.cend());

    // Sorted whatever the caller passed, because rule 1 is not optional. The
    // assertion above is what turns "the hash is different and nobody knows
    // why" into "this member list is not in ascending order", which is the
    // difference between a five-minute fix and a compatibility incident.
    QList<QPair<QByteArray, QByteArray>> members = orderedMembers;
    std::sort(members.begin(), members.end(), [](const auto &a, const auto &b) {
        return a.first < b.first;
    });

    QByteArray out;
    out.append('{');
    bool first = true;
    for (const auto &member : std::as_const(members)) {
        if (!first) {
            out.append(',');
        }
        first = false;
        out.append(jsonString(QString::fromUtf8(member.first)));
        out.append(':');
        out.append(member.second);
    }
    out.append('}');
    return out;
}

// ---------------------------------------------------------------------------
// Operation type names
// ---------------------------------------------------------------------------

QString operationTypeId(OperationType type)
{
    // The names in §4's table, verbatim. Not derived from the enum, because a
    // derived name is a name the spec never agreed to.
    switch (type) {
    case OperationType::CreateConversation:
        return QStringLiteral("conversation.create");
    case OperationType::RenameConversation:
        return QStringLiteral("conversation.rename");
    case OperationType::AddParticipant:
        return QStringLiteral("conversation.add_participant");
    case OperationType::RemoveParticipant:
        return QStringLiteral("conversation.remove_participant");
    case OperationType::InsertBlock:
        return QStringLiteral("block.insert");
    case OperationType::ReplaceBody:
        return QStringLiteral("block.replace_body");
    case OperationType::MoveBlock:
        return QStringLiteral("block.move");
    case OperationType::SetDeleted:
        return QStringLiteral("block.set_deleted");
    case OperationType::ApplyDelta:
        return QStringLiteral("block.apply_delta");
    }
    return QString();
}

bool operationTypeFromId(const QString &id, OperationType *out)
{
    static const std::array<std::pair<const char *, OperationType>, 9> table{{
        {"conversation.create", OperationType::CreateConversation},
        {"conversation.rename", OperationType::RenameConversation},
        {"conversation.add_participant", OperationType::AddParticipant},
        {"conversation.remove_participant", OperationType::RemoveParticipant},
        {"block.insert", OperationType::InsertBlock},
        {"block.replace_body", OperationType::ReplaceBody},
        {"block.move", OperationType::MoveBlock},
        {"block.set_deleted", OperationType::SetDeleted},
        {"block.apply_delta", OperationType::ApplyDelta},
    }};
    for (const auto &entry : table) {
        if (id == QLatin1String(entry.first)) {
            if (out) {
                *out = entry.second;
            }
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Payloads
// ---------------------------------------------------------------------------

namespace
{

QByteArray nullable(const std::optional<QString> &value)
{
    return value ? jsonString(*value) : QByteArrayLiteral("null");
}

template<typename Id>
std::optional<QString> asOptionalString(const std::optional<Id> &id)
{
    if (!id) {
        return std::nullopt;
    }
    return std::optional<QString>{id->value};
}

/// §4.5.2's structural one-of. Exactly one member is present, because "before X
/// and after Y" is not a position, it is two positions and a bug.
QByteArray positionIntentBytes(const std::optional<InsertIntent> &intent)
{
    if (!intent) {
        return QByteArrayLiteral("null");
    }
    switch (intent->kind()) {
    case InsertIntent::Kind::Before:
        return jsonObject({{QByteArrayLiteral("before"), jsonString(intent->neighbour().value)}});
    case InsertIntent::Kind::After:
        return jsonObject({{QByteArrayLiteral("after"), jsonString(intent->neighbour().value)}});
    case InsertIntent::Kind::End:
        return jsonObject({{QByteArrayLiteral("end"), QByteArrayLiteral("true")}});
    }
    return QByteArrayLiteral("null");
}

/// §4.5.3's four recognised keys, always all four (§12 calls the key set
/// provisional and additive), then any unrecognised key verbatim.
///
/// An unrecognised value is a string or nothing: `BlockAttrs` holds unknown keys
/// as `QMap<QString, QString>` because §12 requires them preserved rather than
/// dropped, and a nested or numeric unknown value has nowhere to be preserved
/// *to*. Encoding one as a JSON string would change its type silently, so the
/// encoder refuses it — see `decodePayload` below.
QByteArray attrsBytesImpl(const BlockAttrs &attrs)
{
    QList<QPair<QString, QByteArray>> members{
        {QStringLiteral("kind"), jsonString(blockKindId(attrs.kind))},
        {QStringLiteral("lang"), jsonString(attrs.lang)},
        {QStringLiteral("level"), attrs.level ? jsonInteger(*attrs.level) : QByteArrayLiteral("null")},
        {QStringLiteral("marker"), jsonString(attrs.marker)},
    };
    for (auto it = attrs.unrecognised.cbegin(); it != attrs.unrecognised.cend(); ++it) {
        members.append({it.key(), jsonString(it.value())});
    }
    // The recognised four are already in ascending order and the unrecognised
    // ones come out of a QMap, so one sort covers both. Rule 1 does the rest.
    std::sort(members.begin(), members.end());
    QList<QPair<QByteArray, QByteArray>> named;
    named.reserve(members.size());
    for (const auto &member : std::as_const(members)) {
        named.append({member.first.toUtf8(), member.second});
    }
    return jsonObject(named);
}

QByteArray conversationAnchorBytes(const std::optional<ConversationAnchor> &anchor)
{
    if (!anchor) {
        return QByteArrayLiteral("null");
    }
    const QByteArray position = anchor->anchor.position.isNull()
        ? QByteArrayLiteral("null")
        : jsonString(QString::fromUtf8(anchor->anchor.position.token()));
    return jsonObject({
        {QByteArrayLiteral("block_id"), jsonString(anchor->anchor.block.value)},
        {QByteArrayLiteral("conversation_id"), jsonString(anchor->conversation.value)},
        {QByteArrayLiteral("position"), position},
    });
}

} // namespace

QByteArray attrsJson(const BlockAttrs &attrs)
{
    return attrsBytesImpl(attrs);
}

QByteArray payloadBytes(const Operation &operation)
{
    return std::visit(
        [](const auto &payload) -> QByteArray {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, CreateConversation>) {
                return jsonObject({
                    {QByteArrayLiteral("anchor"), conversationAnchorBytes(payload.anchor)},
                    {QByteArrayLiteral("conversation_id"), jsonString(payload.conversation.value)},
                    {QByteArrayLiteral("host"), jsonString(payload.host.domain)},
                    {QByteArrayLiteral("title"), jsonString(payload.title)},
                });
            } else if constexpr (std::is_same_v<T, RenameConversation>) {
                return jsonObject({{QByteArrayLiteral("title"), jsonString(payload.title)}});
            } else if constexpr (std::is_same_v<T, AddParticipant>) {
                return jsonObject({
                    {QByteArrayLiteral("participant"), jsonString(payload.participant.address)},
                    {QByteArrayLiteral("role"), jsonString(roleId(payload.role))},
                });
            } else if constexpr (std::is_same_v<T, RemoveParticipant>) {
                return jsonObject({
                    {QByteArrayLiteral("participant"), jsonString(payload.participant.address)},
                });
            } else if constexpr (std::is_same_v<T, InsertBlock>) {
                return jsonObject({
                    {QByteArrayLiteral("anchor_block_id"), nullable(asOptionalString(payload.anchorBlock))},
                    {QByteArrayLiteral("attrs"), attrsBytesImpl(payload.attrs)},
                    {QByteArrayLiteral("block_id"), jsonString(payload.block.value)},
                    {QByteArrayLiteral("body"), jsonString(payload.body)},
                    {QByteArrayLiteral("body_format"), jsonString(payload.bodyFormat.id())},
                    {QByteArrayLiteral("parent_thread_id"), nullable(asOptionalString(payload.parentThread))},
                    {QByteArrayLiteral("position"), positionIntentBytes(payload.positionIntent)},
                });
            } else if constexpr (std::is_same_v<T, ReplaceBody>) {
                QList<QPair<QByteArray, QByteArray>> members{
                    {QByteArrayLiteral("block_id"), jsonString(payload.block.value)},
                    {QByteArrayLiteral("body"), jsonString(payload.body)},
                    {QByteArrayLiteral("body_format"), jsonString(payload.bodyFormat.id())},
                };
                if (payload.documentUpdate)
                    members.append({QByteArrayLiteral("document_update"), jsonString(QString::fromLatin1(*payload.documentUpdate))});
                members.append({QByteArrayLiteral("expected_revision"), jsonInteger(payload.expectedRevision.value)});
                return jsonObject(members);
            } else if constexpr (std::is_same_v<T, MoveBlock>) {
                return jsonObject({
                    {QByteArrayLiteral("anchor_block_id"), nullable(asOptionalString(payload.anchorBlock))},
                    {QByteArrayLiteral("block_id"), jsonString(payload.block.value)},
                    {QByteArrayLiteral("parent_thread_id"), nullable(asOptionalString(payload.parentThread))},
                    {QByteArrayLiteral("position"), positionIntentBytes(payload.positionIntent)},
                });
            } else if constexpr (std::is_same_v<T, SetDeleted>) {
                return jsonObject({
                    {QByteArrayLiteral("block_id"), jsonString(payload.block.value)},
                    {QByteArrayLiteral("deleted"), payload.deleted ? QByteArrayLiteral("true") : QByteArrayLiteral("false")},
                });
            } else if constexpr (std::is_same_v<T, ApplyDelta>) {
                QByteArray replyBytes = QByteArrayLiteral("null");
                QByteArray formatBytes = QByteArrayLiteral("null");
                if (payload.reply) {
                    const ReplyMutation &reply = *payload.reply;
                    const QByteArray position = jsonString(QString::fromLatin1(reply.anchorPosition.token()));
                    if (reply.action == ReplyMutationAction::Create) {
                        replyBytes = jsonObject({
                            {QByteArrayLiteral("action"), jsonString(QStringLiteral("create"))},
                            {QByteArrayLiteral("anchor_position"), position},
                            {QByteArrayLiteral("attrs"), attrsBytesImpl(reply.attrs)},
                            {QByteArrayLiteral("block_id"), jsonString(reply.block.value)},
                            {QByteArrayLiteral("body"), jsonString(reply.body)},
                            {QByteArrayLiteral("body_format"), jsonString(reply.bodyFormat.id())},
                        });
                    } else {
                        replyBytes = jsonObject({
                            {QByteArrayLiteral("action"), jsonString(QStringLiteral("set_deleted"))},
                            {QByteArrayLiteral("anchor_position"), position},
                            {QByteArrayLiteral("block_id"), jsonString(reply.block.value)},
                            {QByteArrayLiteral("deleted"), reply.deleted ? QByteArrayLiteral("true") : QByteArrayLiteral("false")},
                        });
                    }
                }
                if (payload.format) {
                    const FormatMutation &format = *payload.format;
                    const QString kind = format.kind == InlineFormatKind::Bold ? QStringLiteral("bold")
                        : format.kind == InlineFormatKind::Italic ? QStringLiteral("italic") : QStringLiteral("link");
                    if (format.action == FormatMutationAction::Create) {
                        formatBytes = jsonObject({
                            {QByteArrayLiteral("action"), jsonString(QStringLiteral("create"))},
                            {QByteArrayLiteral("end"), jsonString(QString::fromLatin1(format.endBoundary))},
                            {QByteArrayLiteral("kind"), jsonString(kind)},
                            {QByteArrayLiteral("span_id"), jsonString(format.spanId)},
                            {QByteArrayLiteral("start"), jsonString(QString::fromLatin1(format.startBoundary))},
                            {QByteArrayLiteral("target"), format.target.isNull() ? QByteArrayLiteral("null") : jsonString(format.target)},
                        });
                    } else {
                        formatBytes = jsonObject({
                            {QByteArrayLiteral("action"), jsonString(QStringLiteral("set_deleted"))},
                            {QByteArrayLiteral("deleted"), format.deleted ? QByteArrayLiteral("true") : QByteArrayLiteral("false")},
                            {QByteArrayLiteral("span_id"), jsonString(format.spanId)},
                        });
                    }
                }
                return jsonObject({
                    {QByteArrayLiteral("block_id"), jsonString(payload.block.value)},
                    {QByteArrayLiteral("delta"), payload.update.isEmpty() ? QByteArrayLiteral("null")
                                                                           : jsonString(QString::fromLatin1(payload.update))},
                    {QByteArrayLiteral("document_epoch"), jsonInteger(static_cast<qint64>(payload.documentEpoch))},
                    {QByteArrayLiteral("format"), formatBytes},
                    {QByteArrayLiteral("reply"), replyBytes},
                });
            }
        },
        operation);
}

// ---------------------------------------------------------------------------
// The event envelope
// ---------------------------------------------------------------------------

QByteArray eventBytes(const Event &event)
{
    Q_ASSERT(Canonical::isWellFormed(event.conversation));

    return jsonObject({
        {QByteArrayLiteral("actor"), jsonString(event.actor.address)},
        {QByteArrayLiteral("conversation_id"), jsonString(event.conversation.value)},
        {QByteArrayLiteral("occurred_at"), jsonInteger(event.occurredAt)},
        // Rule 7: derived from the conversation id, never a second stored fact.
        {QByteArrayLiteral("origin_host"), jsonString(event.conversation.hostSuffix())},
        {QByteArrayLiteral("payload"), payloadBytes(event.operation)},
        {QByteArrayLiteral("recorded_at"), jsonInteger(event.recordedAt)},
        {QByteArrayLiteral("seq"), jsonInteger(event.seq.value)},
        {QByteArrayLiteral("type"), jsonString(operationTypeId(event.type()))},
    });
}

EventId eventId(const Event &event)
{
    const QByteArray digest =
        QCryptographicHash::hash(eventBytes(event), QCryptographicHash::Sha256);
    return EventId{QString::fromLatin1(digest.left(16).toHex())};
}

HistoryHash chainHash(const HistoryHash &previous, const QByteArray &canonicalEventBytes)
{
    Q_ASSERT(canonicalEventBytes.size() > 0);
    Q_ASSERT(previous.isValid() || previous.bytes().isEmpty());

    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray seed = previous.bytes();
    if (seed.isEmpty()) {
        seed = genesisHash().bytes();
    }
    hash.addData(seed);
    hash.addData(canonicalEventBytes);
    return HistoryHash{hash.result().left(HistoryHash::ByteLength)};
}

HistoryHash genesisHash()
{
    return HistoryHash{QByteArray(HistoryHash::ByteLength, '\0')};
}

ThreadId threadIdForAnchor(const BlockId &anchor)
{
    // §1.1: "t:" + first 16 hex of sha256(anchor_block_id). Sixteen hex is eight
    // bytes. Derived rather than assigned so that replicas agree without
    // coordinating and so a reply thread outlives deletion of its anchor
    // (§4.5.1) — the test that asserts this is `threadIdIsDerivedAndOutlivesATombstone`.
    const QByteArray digest =
        QCryptographicHash::hash(anchor.value.toUtf8(), QCryptographicHash::Sha256);
    return ThreadId{QStringLiteral("t:") + QString::fromLatin1(digest.left(8).toHex())};
}

QString batchContentHash(const ConversationId &conversation, const QList<Operation> &operations)
{
    // Protect immutable submission intent. Order is significant; this digest
    // detects a reused id with changed contents and never serves as the id itself.
    QList<QByteArray> lines;
    lines.reserve(operations.size());
    for (const auto &operation : operations) {
        QByteArray line = operationTypeId(operationType(operation)).toUtf8();
        line.append('\n');
        line.append(payloadBytes(operation));
        lines.append(line);
    }

    QByteArray out;
    out.append(QByteArrayLiteral("wave-batch-v1\n"));
    out.append(jsonString(conversation.value));
    out.append('\n');
    out.append(jsonInteger(operations.size()));
    out.append('\n');
    for (const auto &line : std::as_const(lines)) {
        out.append(line);
        out.append('\n');
    }
    return QString::fromLatin1(QCryptographicHash::hash(out, QCryptographicHash::Sha256).toHex());
}

// ---------------------------------------------------------------------------
// Decoding. Strict by construction: §4.0 requires an unknown field to be
// rejected rather than ignored, and "silently ignoring a field is how two
// implementations diverge" is the sentence this function implements.
// ---------------------------------------------------------------------------

namespace
{

/// Reads a JSON object that must contain exactly `required`, optionally
/// containing `nullable`, and nothing else.
///
/// Every accessor is type-checked. A tolerant reader is the opposite of what
/// CE-1 needs: `{"title":42}` and `{"deleted":"true"}` would then decode into the
/// same value as `{"title":"42"}` and `{"deleted":true}`, and two implementations
/// would disagree about what the log says while both believed they had read it.
class StrictObject
{
public:
    StrictObject(const QJsonObject &object, QList<QByteArray> required, QList<QByteArray> nullable)
        : m_object(object)
        , m_required(std::move(required))
        , m_nullable(std::move(nullable))
    {
    }

    bool accept() const
    {
        for (const auto &key : m_object.keys()) {
            const QByteArray name = key.toUtf8();
            if (!m_required.contains(name) && !m_nullable.contains(name)) {
                return false;
            }
        }
        for (const auto &key : std::as_const(m_required)) {
            if (!m_object.contains(QString::fromUtf8(key))) {
                return false;
            }
        }
        return true;
    }

    /// A required string member. Empty on any violation, which is indistinguishable
    /// from a legitimately empty string — so every caller's own well-formedness
    /// check is what rejects an empty identifier, and there is one for every
    /// identifier field in §4.
    QString str(QByteArray key) const { return value(key).toString(); }

    /// A required 64-bit integer member. Empty optional unless the value is a
    /// JSON number with no fractional part that survives the trip through Qt's
    /// double-valued JSON reader — which is every value in range here, because
    /// 2^53 is far above a timestamp and a revision.
    std::optional<qint64> integer(QByteArray key) const
    {
        const QJsonValue json = value(key);
        if (!json.isDouble()) {
            return std::nullopt;
        }
        const double asDouble = json.toDouble();
        if (!std::isfinite(asDouble) || std::floor(asDouble) != asDouble) {
            return std::nullopt;
        }
        if (asDouble < -9223372036854775808.0 || asDouble >= 9223372036854775808.0) {
            return std::nullopt;
        }
        return qint64(asDouble);
    }

    bool boolean(QByteArray key) const { return value(key).isBool() && value(key).toBool(); }

    bool isNull(QByteArray key) const { return value(key).isNull(); }

    const QJsonObject &object() const { return m_object; }

private:
    QJsonValue value(QByteArray key) const { return m_object.value(QString::fromUtf8(key)); }

    QJsonObject m_object;
    QList<QByteArray> m_required;
    QList<QByteArray> m_nullable;
};

std::optional<Role> roleFromId(const QString &id)
{
    if (id == QLatin1String("owner")) {
        return Role::Owner;
    }
    if (id == QLatin1String("participant")) {
        return Role::Participant;
    }
    if (id == QLatin1String("reader")) {
        return Role::Reader;
    }
    return std::nullopt;
}

std::optional<BlockAttrs::Kind> kindFromId(const QString &id)
{
    static const std::array<std::pair<const char *, BlockAttrs::Kind>, 6> table{{
        {"paragraph", BlockAttrs::Kind::Paragraph},
        {"heading", BlockAttrs::Kind::Heading},
        {"list_item", BlockAttrs::Kind::ListItem},
        {"quote", BlockAttrs::Kind::Quote},
        {"code", BlockAttrs::Kind::Code},
        {"attachment", BlockAttrs::Kind::Attachment},
    }};
    for (const auto &entry : table) {
        if (id == QLatin1String(entry.first)) {
            return entry.second;
        }
    }
    return std::nullopt;
}

/// A member that §4 declares nullable: `null`, or a string.
///
/// A number or a boolean in a nullable identifier slot is a rejection rather than
/// a coercion. §4.0: unknown fields are rejected, not ignored — and a field read
/// as the wrong type is the same class of divergence.
template<typename Id>
bool nullableString(const StrictObject &object, QByteArray key, std::optional<Id> *out)
{
    out->reset();
    if (object.isNull(key)) {
        return true;
    }
    if (!object.object().value(QString::fromUtf8(key)).isString()) {
        return false;
    }
    *out = Id{object.str(key)};
    return true;
}

/// §4.5.2's structural one-of, decoded.
///
/// Three states, not two. A one-of that decodes to "absent" when it is present
/// but malformed would turn `{"before":"x","after":"y"}` into a block with no
/// position at all — a silently different operation rather than a rejected one,
/// which is the exact failure §4.0 forbids ("unknown fields MUST be rejected, not
/// ignored") and the one CE-1 exists to prevent.
struct DecodedIntent
{
    enum class Kind : std::uint8_t {
        Absent,   // `null`, or the field is not there: §4.5.2, means end of thread
        Present,  // exactly one of `before`, `after`, `end`
        Invalid,  // present, but not a well-formed one-of: rejected
    };

    Kind kind = Kind::Invalid;
    std::optional<InsertIntent> intent;
};

DecodedIntent intentFromJson(const QJsonValue &value)
{
    if (value.isNull()) {
        return DecodedIntent{DecodedIntent::Kind::Absent, std::nullopt};
    }
    if (!value.isObject()) {
        return DecodedIntent{};
    }
    const QJsonObject object = value.toObject();
    if (object.size() != 1) {
        return DecodedIntent{};
    }
    if (object.contains(QStringLiteral("end"))) {
        if (!object.value(QStringLiteral("end")).isBool()
            || !object.value(QStringLiteral("end")).toBool()) {
            return DecodedIntent{};
        }
        return DecodedIntent{DecodedIntent::Kind::Present, InsertIntent::end()};
    }
    for (const QString &field : {QStringLiteral("before"), QStringLiteral("after")}) {
        if (object.contains(field)) {
            if (!object.value(field).isString()) {
                return DecodedIntent{};
            }
            const BlockId neighbour{object.value(field).toString()};
            return DecodedIntent{DecodedIntent::Kind::Present,
                                 field == QLatin1String("before")
                                     ? InsertIntent::before(neighbour)
                                     : InsertIntent::after(neighbour)};
        }
    }
    return DecodedIntent{};
}

std::optional<BodyFormat> formatFromJson(const QJsonValue &value)
{
    const BodyFormat format = BodyFormat::fromId(value.toString());
    return format.isValid() ? std::optional{format} : std::nullopt;
}

std::optional<BlockAttrs> attrsFromJsonValue(const QJsonValue &value)
{
    if (!value.isObject()) {
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    BlockAttrs attrs;
    const auto kind = kindFromId(object.value(QStringLiteral("kind")).toString());
    if (!kind) {
        return std::nullopt;
    }
    attrs.kind = *kind;
    for (const char *field : {"lang", "marker"}) {
        const QString name = QString::fromLatin1(field);
        if (!object.value(name).isString()) {
            return std::nullopt;
        }
    }
    attrs.lang = object.value(QStringLiteral("lang")).toString();
    attrs.marker = object.value(QStringLiteral("marker")).toString();
    const QJsonValue level = object.value(QStringLiteral("level"));
    if (level.isNull()) {
        attrs.level.reset();
    } else if (level.isDouble()) {
        attrs.level = qsizetype(level.toDouble());
    } else {
        return std::nullopt;
    }
    // §12: unknown keys are preserved, not dropped. A non-string unknown value
    // cannot be preserved into a QMap<QString, QString> without changing its
    // type, so it is rejected rather than quietly stringified.
    static const QSet<QString> recognised{
        QStringLiteral("kind"), QStringLiteral("lang"), QStringLiteral("level"), QStringLiteral("marker")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (recognised.contains(it.key())) {
            continue;
        }
        if (!it.value().isString()) {
            return std::nullopt;
        }
        attrs.unrecognised.insert(it.key(), it.value().toString());
    }
    return attrs;
}

} // namespace

std::optional<Operation> decodePayload(OperationType type, const QByteArray &json)
{
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const QJsonObject object = document.object();

    switch (type) {
    case OperationType::CreateConversation: {
        StrictObject strict(object,
                            {QByteArrayLiteral("anchor"), QByteArrayLiteral("conversation_id"),
                             QByteArrayLiteral("host"), QByteArrayLiteral("title")},
                            {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        CreateConversation payload;
        payload.conversation = ConversationId{strict.str(QByteArrayLiteral("conversation_id"))};
        payload.host = Host{strict.str(QByteArrayLiteral("host"))};
        payload.title = strict.str(QByteArrayLiteral("title"));
        if (!strict.isNull(QByteArrayLiteral("anchor"))) {
            const QJsonValue anchorValue = object.value(QStringLiteral("anchor"));
            if (!anchorValue.isObject()) {
                return std::nullopt;
            }
            const QJsonObject anchorObject = anchorValue.toObject();
            StrictObject anchor(anchorObject,
                                {QByteArrayLiteral("block_id"), QByteArrayLiteral("conversation_id"),
                                 QByteArrayLiteral("position")},
                                {});
            if (!anchor.accept()) {
                return std::nullopt;
            }
            ConversationAnchor anchorPayload;
            anchorPayload.conversation = ConversationId{anchor.str(QByteArrayLiteral("conversation_id"))};
            anchorPayload.anchor.block = BlockId{anchor.str(QByteArrayLiteral("block_id"))};
            if (!anchor.isNull(QByteArrayLiteral("position"))) {
                anchorPayload.anchor.position =
                    Position::fromToken(anchor.str(QByteArrayLiteral("position")).toUtf8());
            }
            payload.anchor = anchorPayload;
        }
        return payload;
    }
    case OperationType::RenameConversation: {
        StrictObject strict(object, {QByteArrayLiteral("title")}, {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        return RenameConversation{strict.str(QByteArrayLiteral("title"))};
    }
    case OperationType::AddParticipant: {
        StrictObject strict(object, {QByteArrayLiteral("participant"), QByteArrayLiteral("role")}, {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        const auto role = roleFromId(strict.str(QByteArrayLiteral("role")));
        if (!role) {
            return std::nullopt;
        }
        return AddParticipant{Actor{strict.str(QByteArrayLiteral("participant"))}, *role};
    }
    case OperationType::RemoveParticipant: {
        StrictObject strict(object, {QByteArrayLiteral("participant")}, {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        return RemoveParticipant{Actor{strict.str(QByteArrayLiteral("participant"))}};
    }
    case OperationType::InsertBlock: {
        StrictObject strict(object,
                            {QByteArrayLiteral("anchor_block_id"), QByteArrayLiteral("attrs"),
                             QByteArrayLiteral("block_id"), QByteArrayLiteral("body"),
                             QByteArrayLiteral("body_format"), QByteArrayLiteral("parent_thread_id"),
                             QByteArrayLiteral("position")},
                            {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        InsertBlock payload;
        payload.block = BlockId{strict.str(QByteArrayLiteral("block_id"))};
        if (!nullableString(strict, QByteArrayLiteral("anchor_block_id"), &payload.anchorBlock)) {
            return std::nullopt;
        }
        if (!nullableString(strict, QByteArrayLiteral("parent_thread_id"), &payload.parentThread)) {
            return std::nullopt;
        }
        const DecodedIntent position =
            intentFromJson(object.value(QStringLiteral("position")));
        if (position.kind == DecodedIntent::Kind::Invalid) {
            return std::nullopt;
        }
        payload.positionIntent = position.intent;
        const auto format = formatFromJson(object.value(QStringLiteral("body_format")));
        if (!format) {
            return std::nullopt;
        }
        payload.bodyFormat = *format;
        payload.body = strict.str(QByteArrayLiteral("body"));
        const auto attrs = attrsFromJsonValue(object.value(QStringLiteral("attrs")));
        if (!attrs) {
            return std::nullopt;
        }
        payload.attrs = *attrs;
        return payload;
    }
    case OperationType::ReplaceBody: {
        StrictObject strict(object,
                            {QByteArrayLiteral("block_id"), QByteArrayLiteral("body"),
                             QByteArrayLiteral("body_format"), QByteArrayLiteral("expected_revision")},
                            {QByteArrayLiteral("document_update")});
        if (!strict.accept()) {
            return std::nullopt;
        }
        const auto format = formatFromJson(object.value(QStringLiteral("body_format")));
        if (!format) {
            return std::nullopt;
        }
        const auto expected = strict.integer(QByteArrayLiteral("expected_revision"));
        if (!expected) {
            return std::nullopt;
        }
        ReplaceBody payload{BlockId{strict.str(QByteArrayLiteral("block_id"))},
                            Revision{*expected},
                            strict.str(QByteArrayLiteral("body")),
                            *format};
        if (object.contains(QStringLiteral("document_update"))) {
            const QByteArray wrapped = strict.str(QByteArrayLiteral("document_update")).toLatin1();
            if (!wrapped.startsWith("wdlt1:") || wrapped.size() > 1398108)
                return std::nullopt;
            const QByteArray suffix = wrapped.mid(6);
            const QByteArray decoded = QByteArray::fromBase64(
                suffix, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
            if (decoded.isEmpty() || decoded.size() > 1048576
                || decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != suffix)
                return std::nullopt;
            payload.documentUpdate = wrapped;
        }
        return payload;
    }
    case OperationType::MoveBlock: {
        StrictObject strict(object,
                            {QByteArrayLiteral("anchor_block_id"), QByteArrayLiteral("block_id"),
                             QByteArrayLiteral("parent_thread_id"), QByteArrayLiteral("position")},
                            {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        MoveBlock payload;
        payload.block = BlockId{strict.str(QByteArrayLiteral("block_id"))};
        if (!nullableString(strict, QByteArrayLiteral("anchor_block_id"), &payload.anchorBlock)) {
            return std::nullopt;
        }
        if (!nullableString(strict, QByteArrayLiteral("parent_thread_id"), &payload.parentThread)) {
            return std::nullopt;
        }
        const DecodedIntent position =
            intentFromJson(object.value(QStringLiteral("position")));
        if (position.kind == DecodedIntent::Kind::Invalid) {
            return std::nullopt;
        }
        payload.positionIntent = position.intent;
        return payload;
    }
    case OperationType::ApplyDelta: {
        StrictObject strict(object,
                            {QByteArrayLiteral("block_id"), QByteArrayLiteral("delta"),
                             QByteArrayLiteral("document_epoch"), QByteArrayLiteral("format"),
                             QByteArrayLiteral("reply")}, {});
        if (!strict.accept()) return std::nullopt;
        const qint64 epoch = strict.integer(QByteArrayLiteral("document_epoch")).value_or(0);
        const QByteArray wrapped = strict.str(QByteArrayLiteral("delta")).toLatin1();
        const QJsonValue formatValue = object.value(QStringLiteral("format"));
        const bool hasFormat = !formatValue.isNull();
        QByteArray decoded;
        if (epoch < 1 || (hasFormat && !wrapped.isEmpty())) return std::nullopt;
        if (!wrapped.isEmpty()) {
            if (!wrapped.startsWith("wdlt1:") || wrapped.size() > 1398108) return std::nullopt;
            const QByteArray suffix = wrapped.mid(6);
            decoded = QByteArray::fromBase64(suffix, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
            if (decoded.isEmpty() || decoded.size() > 1048576
                || decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != suffix) return std::nullopt;
        } else if (!hasFormat) return std::nullopt;
        ApplyDelta payload{BlockId{strict.str(QByteArrayLiteral("block_id"))},
                           static_cast<std::uint64_t>(epoch), wrapped};
        const QJsonValue replyValue = object.value(QStringLiteral("reply"));
        if (!replyValue.isNull()) {
            if (!replyValue.isObject()) return std::nullopt;
            const QJsonObject replyObject = replyValue.toObject();
            const QString action = replyObject.value(QStringLiteral("action")).toString();
            ReplyMutation reply;
            reply.block = BlockId{replyObject.value(QStringLiteral("block_id")).toString()};
            const QString position = replyObject.value(QStringLiteral("anchor_position")).toString();
            if (!position.startsWith(QStringLiteral("wpos2:"))) return std::nullopt;
            reply.anchorPosition = Position::fromToken(position.toLatin1());
            if (action == QStringLiteral("create")) {
                StrictObject replyStrict(replyObject,
                    {QByteArrayLiteral("action"), QByteArrayLiteral("anchor_position"),
                     QByteArrayLiteral("attrs"), QByteArrayLiteral("block_id"),
                     QByteArrayLiteral("body"), QByteArrayLiteral("body_format")}, {});
                if (!replyStrict.accept()) return std::nullopt;
                const auto format = formatFromJson(replyObject.value(QStringLiteral("body_format")));
                const auto attrs = attrsFromJsonValue(replyObject.value(QStringLiteral("attrs")));
                if (!format || !attrs || reply.block.isNull()) return std::nullopt;
                reply.action = ReplyMutationAction::Create;
                reply.body = replyStrict.str(QByteArrayLiteral("body"));
                reply.bodyFormat = *format;
                reply.attrs = *attrs;
            } else if (action == QStringLiteral("set_deleted")) {
                StrictObject replyStrict(replyObject,
                    {QByteArrayLiteral("action"), QByteArrayLiteral("anchor_position"),
                     QByteArrayLiteral("block_id"), QByteArrayLiteral("deleted")}, {});
                if (!replyStrict.accept() || reply.block.isNull()) return std::nullopt;
                reply.action = ReplyMutationAction::SetDeleted;
                reply.deleted = replyStrict.boolean(QByteArrayLiteral("deleted"));
            } else {
                return std::nullopt;
            }
            payload.reply = std::move(reply);
        }
        if (hasFormat) {
            if (payload.reply) return std::nullopt;
            if (!formatValue.isObject()) return std::nullopt;
            const QJsonObject formatObject = formatValue.toObject();
            const QString action = formatObject.value(QStringLiteral("action")).toString();
            FormatMutation format;
            format.spanId = formatObject.value(QStringLiteral("span_id")).toString();
            if (!QRegularExpression(QStringLiteral("^[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}$")).match(format.spanId).hasMatch()) return std::nullopt;
            if (action == QStringLiteral("create")) {
                StrictObject fs(formatObject, {QByteArrayLiteral("action"), QByteArrayLiteral("end"),
                    QByteArrayLiteral("kind"), QByteArrayLiteral("span_id"), QByteArrayLiteral("start"),
                    QByteArrayLiteral("target")}, {});
                if (!fs.accept()) return std::nullopt;
                const QString kind = fs.str(QByteArrayLiteral("kind"));
                if (kind == QStringLiteral("bold")) format.kind = InlineFormatKind::Bold;
                else if (kind == QStringLiteral("italic")) format.kind = InlineFormatKind::Italic;
                else if (kind == QStringLiteral("link")) format.kind = InlineFormatKind::Link;
                else return std::nullopt;
                const QJsonValue target = formatObject.value(QStringLiteral("target"));
                if (format.kind == InlineFormatKind::Link) {
                    if (!target.isString()) return std::nullopt;
                    const QString targetText = target.toString();
                    if (targetText.toUtf8().size() > 2048
                        || std::any_of(targetText.cbegin(), targetText.cend(),
                            [](QChar c) { return c.category() == QChar::Other_Control; })) return std::nullopt;
                    const QUrl url(targetText);
                    if (!url.isValid() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("mailto"))) return std::nullopt;
                    format.target = targetText;
                } else if (!target.isNull()) return std::nullopt;
                const QString start = fs.str(QByteArrayLiteral("start"));
                const QString end = fs.str(QByteArrayLiteral("end"));
                const auto validBoundary = [](const QString &token) {
                    const QByteArray bytes = token.toLatin1();
                    if (!token.startsWith(QStringLiteral("wpos1:")) || bytes.size() <= 6
                        || bytes.size() > 87388) return false;
                    const QByteArray suffix = bytes.mid(6);
                    const QByteArray decoded = QByteArray::fromBase64(suffix,
                        QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
                    return !decoded.isEmpty() && decoded.size() <= 65536
                        && decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) == suffix;
                };
                if (!validBoundary(start) || !validBoundary(end)) return std::nullopt;
                format.startBoundary = start.toLatin1(); format.endBoundary = end.toLatin1();
                format.action = FormatMutationAction::Create;
            } else if (action == QStringLiteral("set_deleted")) {
                StrictObject fs(formatObject, {QByteArrayLiteral("action"), QByteArrayLiteral("deleted"),
                    QByteArrayLiteral("span_id")}, {});
                if (!fs.accept()) return std::nullopt;
                format.action = FormatMutationAction::SetDeleted;
                format.deleted = fs.boolean(QByteArrayLiteral("deleted"));
            } else return std::nullopt;
            payload.format = std::move(format);
        }
        return payload;
    }
    case OperationType::SetDeleted: {
        StrictObject strict(object, {QByteArrayLiteral("block_id"), QByteArrayLiteral("deleted")}, {});
        if (!strict.accept()) {
            return std::nullopt;
        }
        return SetDeleted{BlockId{strict.str(QByteArrayLiteral("block_id"))},
                          strict.boolean(QByteArrayLiteral("deleted"))};
    }
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Identifier well-formedness
// ---------------------------------------------------------------------------

std::optional<BlockAttrs> attrsFromJson(const QByteArray &json)
{
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    return attrsFromJsonValue(document.object());
}

namespace
{

bool isLowerHex(QStringView text)
{
    for (const QChar c : text) {
        const char16_t u = c.unicode();
        const bool digit = u >= u'0' && u <= u'9';
        const bool lower = u >= u'a' && u <= u'f';
        if (!digit && !lower) {
            return false;
        }
    }
    return true;
}

bool isHostName(QStringView host)
{
    // The spec never defines this. What is defined is that there is exactly one
    // authoritative host per conversation and that it is fixed at creation
    // (§1, §1.1), so what a validator can honestly enforce is "non-empty, no
    // `@`, no whitespace, and at least one dot". Whether that is the right
    // grammar for a provider domain is a stage-7 question, and a validator that
    // guessed a full RFC 1035 rule would be a compatibility obligation nobody
    // agreed to.
    if (host.isEmpty() || !host.contains(u'.')) {
        return false;
    }
    for (const QChar c : host) {
        if (c == u'@' || c.isSpace()) {
            return false;
        }
    }
    return true;
}

} // namespace

bool isWellFormed(const ConversationId &id)
{
    const qsizetype at = id.value.indexOf(u'@');
    if (at != 32) {
        return false;
    }
    return isLowerHex(QStringView{id.value}.left(32)) && isHostName(QStringView{id.value}.mid(33));
}

bool isWellFormed(const BlockId &id)
{
    // Canonical hyphenated UUIDv4: 8-4-4-4-12, version nibble 4, variant nibble
    // 8/9/a/b. §1.1 makes both the shape and the version an obligation on the
    // generating client, and a block id is public and must leak nothing, so
    // "some other UUID shape" is a rejection rather than something to normalise.
    static const QList<qsizetype> groups{8, 4, 4, 4, 12};
    if (id.value.size() != 36) {
        return false;
    }
    qsizetype at = 0;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        if (i > 0) {
            if (id.value.at(at) != u'-') {
                return false;
            }
            ++at;
        }
        if (!isLowerHex(QStringView{id.value}.mid(at, groups.at(i)))) {
            return false;
        }
        at += groups.at(i);
    }
    if (id.value.at(14) != u'4') {
        return false;
    }
    const QChar variant = id.value.at(19);
    return variant == u'8' || variant == u'9' || variant == u'a' || variant == u'b';
}

bool isWellFormed(const Actor &actor)
{
    const qsizetype at = actor.address.indexOf(u'@');
    if (at <= 0) {
        return false;
    }
    if (actor.address.indexOf(u'@', at + 1) >= 0) {
        return false;
    }
    return isHostName(QStringView{actor.address}.mid(at + 1));
}

bool isWellFormed(const Host &host)
{
    return isHostName(host.domain);
}

} // namespace Canonical
} // namespace Wave
