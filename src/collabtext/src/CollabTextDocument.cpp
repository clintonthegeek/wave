// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/collabtext/LegacyBodyTranslator.h"

#include <collabtext/Anchor.h>
#include <collabtext/CrdtEngine.h>
#include <collabtext/Projection.h>
#include <collabtext/Serialization.h>
#include <collabtext/Operations.h>

#include <QDataStream>
#include <QHash>
#include <QIODevice>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <limits>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace Wave::CollabTextAdapter
{

namespace
{

CollabText::PositionScope scopeFor(const ConversationId &conversation, const BlockId &block, std::uint64_t epoch)
{
    return {conversation.value.toStdString(), block.value.toStdString(), CollabText::Primitive::text, epoch};
}

QByteArray wrapUpdate(const std::string &bytes)
{
    const QByteArray encoded(bytes.data(), static_cast<qsizetype>(bytes.size()));
    return QByteArrayLiteral("wdlt1:") + encoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool unwrapUpdate(const QByteArray &wrapped, std::string &bytes)
{
    static constexpr char prefix[] = "wdlt1:";
    // At most 1 MiB of decoded data (protocol §4.9); reject the corresponding
    // oversized base64url envelope before allocating its decoded buffer.
    if (!wrapped.startsWith(prefix) || wrapped.size() <= 6 || wrapped.size() > 1'398'108)
        return false;
    const QByteArray suffix = wrapped.mid(6);
    if (suffix.contains('=') || suffix.contains('+') || suffix.contains('/'))
        return false;
    const QByteArray decoded = QByteArray::fromBase64(suffix, QByteArray::Base64UrlEncoding);
    if (decoded.isEmpty() || decoded.size() > 1024 * 1024
        || decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != suffix)
        return false;
    bytes.assign(decoded.constData(), static_cast<std::size_t>(decoded.size()));
    return true;
}

bool plainBodyText(const BlockBody &body, QString &text)
{
    if (body.format() != BodyFormat::textPlain())
        return false;
    text.clear();
    for (const auto &node : body.nodes()) {
        if (node.kind != TypedNodeKind::Text || !node.target.isEmpty())
            return false;
        text += node.text;
    }
    return true;
}

bool validUtf16(const QString &text)
{
    for (qsizetype index = 0; index < text.size(); ++index) {
        const QChar unit = text.at(index);
        if (unit.isHighSurrogate()) {
            if (index + 1 >= text.size() || !text.at(index + 1).isLowSurrogate())
                return false;
            ++index;
        } else if (unit.isLowSurrogate()) {
            return false;
        }
    }
    return true;
}

QByteArray unwrapBoundary(const QByteArray &token)
{
    if (!token.startsWith("wpos1:") || token.size() <= 6) return {};
    const QByteArray suffix = token.mid(6);
    const QByteArray bytes = QByteArray::fromBase64(suffix, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (bytes.isEmpty() || bytes.size() > 65536
        || bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != suffix) return {};
    return bytes;
}

QByteArray wrapBoundary(const CollabText::TextBoundary &boundary)
{
    const auto encoded = CollabText::encode_position(CollabText::PositionToken{boundary});
    if (!encoded.ok()) return {};
    const QByteArray bytes(encoded.value().data(), static_cast<qsizetype>(encoded.value().size()));
    return QByteArrayLiteral("wpos1:") + bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

CollabText::ApplyOutcomeKind applyKind(const CollabText::ApplyOutcome &outcome)
{
    return outcome.kind();
}

DocumentUpdateStatus translate(const CollabText::ApplyOutcome &outcome)
{
    switch (applyKind(outcome)) {
    case CollabText::ApplyOutcomeKind::applied: return DocumentUpdateStatus::Applied;
    case CollabText::ApplyOutcomeKind::duplicate: return DocumentUpdateStatus::Duplicate;
    case CollabText::ApplyOutcomeKind::deferred: return DocumentUpdateStatus::Deferred;
    case CollabText::ApplyOutcomeKind::rejected:
        if (const auto error = outcome.error(); error) {
            if (error->code() == CollabText::ErrorCode::limit_exceeded
                || error->code() == CollabText::ErrorCode::deferred_queue_full)
                return DocumentUpdateStatus::ResourceLimited;
        }
        return DocumentUpdateStatus::Rejected;
    }
    return DocumentUpdateStatus::Rejected;
}

void writeIdentity(QDataStream &stream, const CollabText::Crdt::Identity &identity)
{
    const auto bytes = identity.actor.bytes();
    stream.writeRawData(reinterpret_cast<const char *>(bytes.data()), static_cast<int>(bytes.size()));
    stream << quint64(identity.counter);
}

bool readIdentity(QDataStream &stream, CollabText::Crdt::Identity &identity)
{
    std::array<std::uint8_t, CollabText::ActorId::kBytes> bytes{};
    if (stream.readRawData(reinterpret_cast<char *>(bytes.data()), static_cast<int>(bytes.size()))
        != static_cast<int>(bytes.size()))
        return false;
    quint64 counter = 0;
    stream >> counter;
    identity = CollabText::Crdt::Identity{CollabText::ActorId::from_bytes(bytes), counter};
    return stream.status() == QDataStream::Ok;
}

void writeIdentityList(QDataStream &stream, const std::vector<CollabText::Crdt::Identity> &identities)
{
    stream << quint32(identities.size());
    for (const auto &identity : identities)
        writeIdentity(stream, identity);
}

bool readIdentityList(QDataStream &stream, std::vector<CollabText::Crdt::Identity> &identities)
{
    quint32 count = 0;
    stream >> count;
    if (stream.status() != QDataStream::Ok || count > 100'000)
        return false;
    identities.resize(count);
    for (auto &identity : identities) {
        if (!readIdentity(stream, identity))
            return false;
    }
    return true;
}

void writeUndoEntries(QDataStream &stream,
                      const std::vector<CollabText::Crdt::LocalUndoEntrySnapshot> &entries)
{
    stream << quint32(entries.size());
    for (const auto &entry : entries) {
        writeIdentity(stream, entry.group_id);
        writeIdentityList(stream, entry.operation_ids);
        writeIdentityList(stream, entry.inserted_items);
        writeIdentityList(stream, entry.deletion_operations);
        stream << quint64(entry.retained_bytes);
    }
}

bool readUndoEntries(QDataStream &stream,
                     std::vector<CollabText::Crdt::LocalUndoEntrySnapshot> &entries)
{
    quint32 count = 0;
    stream >> count;
    if (stream.status() != QDataStream::Ok || count > 100'000)
        return false;
    entries.resize(count);
    quint64 charged = 0;
    for (auto &entry : entries) {
        quint64 retained = 0;
        if (!readIdentity(stream, entry.group_id) || !readIdentityList(stream, entry.operation_ids)
            || !readIdentityList(stream, entry.inserted_items)
            || !readIdentityList(stream, entry.deletion_operations))
            return false;
        stream >> retained;
        if (stream.status() != QDataStream::Ok || retained > 8u * 1024u * 1024u
            || charged > 8u * 1024u * 1024u - retained)
            return false;
        entry.retained_bytes = static_cast<std::size_t>(retained);
        charged += retained;
    }
    return true;
}

QByteArray encodeLocalHistory(const CollabText::Crdt::LocalHistorySnapshot &snapshot)
{
    if (snapshot.entries.size() > 100'000 || snapshot.retired_entries.size() > 100'000
        || snapshot.cursor > snapshot.entries.size())
        return {};
    std::size_t identityCount = 0;
    std::size_t retainedBytes = 0;
    const auto bounded = [&identityCount, &retainedBytes](
                             const std::vector<CollabText::Crdt::LocalUndoEntrySnapshot> &entries) {
        if (entries.size() > 100'000)
            return false;
        for (const auto &entry : entries) {
            const std::size_t count = 1 + entry.operation_ids.size() + entry.inserted_items.size()
                                      + entry.deletion_operations.size();
            if (entry.operation_ids.size() > 100'000 || entry.inserted_items.size() > 100'000
                || entry.deletion_operations.size() > 100'000 || count > 350'000 - identityCount
                || entry.retained_bytes > 8u * 1024u * 1024u
                || retainedBytes > 8u * 1024u * 1024u - entry.retained_bytes)
                return false;
            identityCount += count;
            retainedBytes += entry.retained_bytes;
        }
        return true;
    };
    if (!bounded(snapshot.entries) || !bounded(snapshot.retired_entries))
        return {};
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << quint32(0x57554e31) << quint16(1);
    writeUndoEntries(stream, snapshot.entries);
    stream << quint64(snapshot.cursor);
    writeUndoEntries(stream, snapshot.retired_entries);
    return stream.status() == QDataStream::Ok && bytes.size() <= 8 * 1024 * 1024 ? bytes : QByteArray{};
}

bool decodeLocalHistory(const QByteArray &bytes, CollabText::Crdt::LocalHistorySnapshot &snapshot)
{
    if (bytes.isEmpty() || bytes.size() > 8 * 1024 * 1024)
        return false;
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    quint16 version = 0;
    quint64 cursor = 0;
    stream >> magic >> version;
    if (stream.status() != QDataStream::Ok || magic != 0x57554e31 || version != 1
        || !readUndoEntries(stream, snapshot.entries))
        return false;
    stream >> cursor;
    if (stream.status() != QDataStream::Ok || cursor > snapshot.entries.size()
        || !readUndoEntries(stream, snapshot.retired_entries) || !stream.atEnd())
        return false;
    snapshot.cursor = static_cast<std::size_t>(cursor);
    return true;
}

} // namespace

struct CollabTextDocument::Entry
{
    std::unique_ptr<CollabText::CrdtEngine> engine;
    std::optional<BlockBody> typedBody;
    // Writer state is actor-local: it carries undo history that cannot be
    // reconstructed by replaying the shared log. Keep it alive for this
    // document session; durable restart persistence is owned by Wave's local
    // store, not by the shared projection.
    std::unique_ptr<CollabText::CrdtEngine> markerWriter;
    bool markerWriterHistoryRestored = false;
    Revision revision = NoRevision;
    std::vector<std::string> history;
    QSet<QByteArray> anchorTokens;
    QHash<QByteArray, std::size_t> markerRemovalAt;
    QHash<QString, FormatMutation> formats;
};

CollabTextDocument::CollabTextDocument(ConversationId conversation,
                                       std::uint64_t epoch,
                                       WriterIdentityFactory writerIdentity,
                                       LocalHistoryLoad loadLocalHistory,
                                       LocalHistorySave saveLocalHistory,
                                       QObject *parent)
    : Document(parent)
    , m_conversation(std::move(conversation))
    , m_epoch(epoch)
    , m_writerIdentity(std::move(writerIdentity))
    , m_loadLocalHistory(std::move(loadLocalHistory))
    , m_saveLocalHistory(std::move(saveLocalHistory))
{
    if (m_conversation.isNull() || m_epoch == 0)
        throw std::invalid_argument("CollabTextDocument requires a conversation and positive epoch");
}

CollabTextDocument::~CollabTextDocument() = default;

std::shared_ptr<CollabTextDocument::Entry> CollabTextDocument::createEntry(const BlockId &block) const
{
    const auto scope = scopeFor(m_conversation, block, m_epoch);
    auto allocator = CollabText::ProjectionAllocator::create(scope, "wave/legacy-body", LegacyBodyTranslator::Version);
    if (!allocator.ok())
        throw std::runtime_error("failed to create deterministic body projection identity");
    auto engine = CollabText::CrdtEngine::create(allocator.value(), scope);
    if (!engine.ok())
        throw std::runtime_error("failed to create scoped CollabText body engine");
    auto entry = std::make_shared<Entry>();
    entry->engine = std::move(engine.value());
    return entry;
}

void CollabTextDocument::createBlock(const BlockId &block, const BlockBody &body, Revision initialRevision)
{
    if (block.isNull() || m_entries.contains(block.value))
        throw std::invalid_argument("Document block must be non-null and created exactly once");
    QString text;
    const bool plain = plainBodyText(body, text);
    if (!plain && body.format() != BodyFormat::waveBlocksJson())
        throw std::invalid_argument("CollabTextDocument does not recognize the block body format");
    auto entry = createEntry(block);
    if (!plain)
        entry->typedBody = body;
    if (!text.isEmpty()) {
        auto operation = entry->engine->try_insert(0, text.toUtf8().toStdString());
        if (!operation.ok())
            throw std::runtime_error("failed to seed deterministic legacy body projection");
        auto encoded = CollabText::Crdt::encode_operation(operation.value());
        if (!encoded.ok())
            throw std::runtime_error("failed to encode deterministic legacy body projection");
        entry->history.push_back(std::move(encoded.value()));
    }
    entry->revision = initialRevision;
    m_entries.insert(block.value, std::move(entry));
}

void CollabTextDocument::clear()
{
    const auto previous = blockIds();
    m_entries.clear();
    for (const auto &block : previous)
        Q_EMIT blockDropped(block);
}

QList<BlockId> CollabTextDocument::blockIds() const
{
    QList<BlockId> result;
    result.reserve(m_entries.size());
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
        result.append(BlockId{it.key()});
    return result;
}

bool CollabTextDocument::contains(const BlockId &block) const
{
    return m_entries.contains(block.value);
}

std::optional<BlockBody> CollabTextDocument::body(const BlockId &block) const
{
    const auto it = m_entries.constFind(block.value);
    if (it == m_entries.cend())
        return std::nullopt;
    if (it.value()->typedBody)
        return it.value()->typedBody;
    const std::string text = it.value()->engine->text();
    const QString plain = QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
    if (it.value()->formats.isEmpty()) return BlockBody::plainText(plain);
    struct Span { QString id; InlineFormatKind kind; QString target; quint32 start; quint32 end; };
    QList<Span> spans;
    QSet<quint32> edges{0, static_cast<quint32>(text.size())};
    const auto scope = scopeFor(m_conversation, block, m_epoch);
    for (const FormatMutation &format : it.value()->formats) {
        if (format.action != FormatMutationAction::Create || format.deleted) continue;
        const QByteArray startBytes = unwrapBoundary(format.startBoundary), endBytes = unwrapBoundary(format.endBoundary);
        auto startBoundary = CollabText::decode_position_as<CollabText::TextBoundary>(
            std::string_view(startBytes.constData(), static_cast<std::size_t>(startBytes.size())));
        auto endBoundary = CollabText::decode_position_as<CollabText::TextBoundary>(
            std::string_view(endBytes.constData(), static_cast<std::size_t>(endBytes.size())));
        if (!startBoundary.ok() || !endBoundary.ok()
            || !CollabText::validate_position_scope(std::string_view(startBytes.constData(), static_cast<std::size_t>(startBytes.size())), scope).ok()
            || !CollabText::validate_position_scope(std::string_view(endBytes.constData(), static_cast<std::size_t>(endBytes.size())), scope).ok()) continue;
        const auto start = it.value()->engine->resolve(startBoundary.value());
        const auto end = it.value()->engine->resolve(endBoundary.value());
        if (!start.ok() || !end.ok() || start.value().collapsed() || end.value().collapsed()
            || start.value().byte_offset >= end.value().byte_offset) continue;
        spans.append({format.spanId, format.kind, format.target, start.value().byte_offset, end.value().byte_offset});
        edges.insert(start.value().byte_offset); edges.insert(end.value().byte_offset);
    }
    QList<quint32> sortedEdges = edges.values();
    std::sort(sortedEdges.begin(), sortedEdges.end());
    QList<TypedNode> nodes;
    for (qsizetype i = 1; i < sortedEdges.size(); ++i) {
        const quint32 left = sortedEdges.at(i - 1), right = sortedEdges.at(i);
        if (left >= right || right > static_cast<quint32>(text.size())) continue;
        bool bold = false, italic = false;
        QString linkId, linkTarget;
        for (const Span &span : spans) {
            if (span.start > left || span.end < right) continue;
            if (span.kind == InlineFormatKind::Bold) bold = true;
            else if (span.kind == InlineFormatKind::Italic) italic = true;
            else if (linkId.isEmpty() || span.id < linkId) { linkId = span.id; linkTarget = span.target; }
        }
        const QString segment = QString::fromUtf8(text.data() + left, static_cast<qsizetype>(right - left));
        if (!nodes.isEmpty() && nodes.last().bold == bold && nodes.last().italic == italic
            && nodes.last().target == linkTarget) nodes.last().text += segment;
        else nodes.append(TypedNode{TypedNodeKind::Text, segment, linkTarget, bold, italic});
    }
    return BlockBody::fromNodes(BodyFormat::waveBlocksJson(), std::move(nodes));
}

std::optional<FormatMutation> CollabTextDocument::createFormatMutation(const BlockId &block,
                                                                       qsizetype start,
                                                                       qsizetype end,
                                                                       InlineFormatKind kind,
                                                                       const QString &target,
                                                                       const QString &spanId)
{
    auto it = m_entries.find(block.value);
    static const QRegularExpression uuid(QStringLiteral("^[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}$"));
    if (it == m_entries.end() || start < 0 || end <= start || !uuid.match(spanId).hasMatch()) return std::nullopt;
    const std::string currentText = it.value()->engine->text();
    const QString text = QString::fromUtf8(currentText.data(), static_cast<qsizetype>(currentText.size()));
    if (end > text.size() || !validUtf16(text)) return std::nullopt;
    const QByteArray utf8 = text.toUtf8();
    const auto byteOffset = [&text, &utf8](qsizetype offset) -> std::optional<uint32_t> {
        if (offset < 0 || offset > text.size()) return std::nullopt;
        if (offset > 0 && offset < text.size() && text.at(offset - 1).isHighSurrogate()
            && text.at(offset).isLowSurrogate()) return std::nullopt;
        const QByteArray prefix = text.left(offset).toUtf8();
        return static_cast<uint32_t>(prefix.size());
    };
    const auto startOffset = byteOffset(start), endOffset = byteOffset(end);
    if (!startOffset || !endOffset || *endOffset > static_cast<uint32_t>(utf8.size())) return std::nullopt;
    const auto startBoundary = it.value()->engine->boundary_at(*startOffset, CollabText::Affinity::left);
    const auto endBoundary = it.value()->engine->boundary_at(*endOffset, CollabText::Affinity::right);
    if (!startBoundary.ok() || !endBoundary.ok()) return std::nullopt;
    FormatMutation mutation;
    mutation.spanId = spanId; mutation.kind = kind; mutation.target = target;
    mutation.startBoundary = wrapBoundary(startBoundary.value());
    mutation.endBoundary = wrapBoundary(endBoundary.value());
    if (mutation.startBoundary.isEmpty() || mutation.endBoundary.isEmpty()) return std::nullopt;
    return mutation;
}

DocumentUpdateResult CollabTextDocument::applyFormatMutation(const BlockId &block,
                                                             const FormatMutation &mutation)
{
    auto it = m_entries.find(block.value);
    if (it == m_entries.end()) return {DocumentUpdateStatus::BlockMissing, {}, QStringLiteral("format block missing")};
    if (it.value()->typedBody)
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("typed non-text body does not accept text formatting")};
    auto &formats = it.value()->formats;
    if (mutation.action != FormatMutationAction::Create
        && mutation.action != FormatMutationAction::SetDeleted)
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("unknown format action")};
    if (mutation.kind != InlineFormatKind::Bold && mutation.kind != InlineFormatKind::Italic
        && mutation.kind != InlineFormatKind::Link)
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("unknown format kind")};
    if (mutation.action == FormatMutationAction::SetDeleted) {
        auto existing = formats.find(mutation.spanId);
        if (existing == formats.end() || existing->deleted == mutation.deleted)
            return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("format toggle is stale")};
        existing->deleted = mutation.deleted;
        return {DocumentUpdateStatus::Applied, {}, {}};
    }
    static const QRegularExpression uuid(QStringLiteral("^[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}$"));
    if (!uuid.match(mutation.spanId).hasMatch())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("invalid format span id")};
    if (formats.contains(mutation.spanId))
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("format span id already exists")};
    if (mutation.kind == InlineFormatKind::Link) {
        if (mutation.target.toUtf8().size() > 2048
            || std::any_of(mutation.target.cbegin(), mutation.target.cend(),
                           [](QChar c) { return c.category() == QChar::Other_Control; }))
            return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("invalid link target")};
        const QUrl target(mutation.target);
        if (!target.isValid() || (target.scheme() != QStringLiteral("http")
            && target.scheme() != QStringLiteral("https") && target.scheme() != QStringLiteral("mailto")))
            return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("unsupported link target scheme")};
    } else if (!mutation.target.isNull() && !mutation.target.isEmpty()) {
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("non-link format cannot have a target")};
    }
    const QByteArray startBytes = unwrapBoundary(mutation.startBoundary), endBytes = unwrapBoundary(mutation.endBoundary);
    const auto scope = scopeFor(m_conversation, block, m_epoch);
    const std::string_view startView(startBytes.constData(), static_cast<std::size_t>(startBytes.size()));
    const std::string_view endView(endBytes.constData(), static_cast<std::size_t>(endBytes.size()));
    if (startBytes.isEmpty() || endBytes.isEmpty()
        || !CollabText::validate_position_scope(startView, scope).ok()
        || !CollabText::validate_position_scope(endView, scope).ok())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("format boundary scope mismatch")};
    auto start = CollabText::decode_position_as<CollabText::TextBoundary>(startView);
    auto end = CollabText::decode_position_as<CollabText::TextBoundary>(endView);
    if (!start.ok() || !end.ok()) return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("invalid format boundary")};
    const auto order = it.value()->engine->compare(start.value(), end.value());
    const auto startOffset = it.value()->engine->resolve(start.value());
    const auto endOffset = it.value()->engine->resolve(end.value());
    if (!order.ok() || order.value() >= 0 || !startOffset.ok() || !endOffset.ok()
        || startOffset.value().collapsed() || endOffset.value().collapsed())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("empty, lost or reversed format range")};
    formats.insert(mutation.spanId, mutation);
    return {DocumentUpdateStatus::Applied, {}, {}};
}

Revision CollabTextDocument::revision(const BlockId &block) const
{
    const auto it = m_entries.constFind(block.value);
    return it == m_entries.cend() ? NoRevision : it.value()->revision;
}

BodyWriteResult CollabTextDocument::setBody(const BlockId &block,
                                            Revision expectedRevision,
                                            const BlockBody &body)
{
    auto it = m_entries.find(block.value);
    if (it == m_entries.end())
        return BodyWriteResult::BlockMissing;
    if (it.value()->revision != expectedRevision)
        return BodyWriteResult::RevisionMismatch;
    QString text;
    const bool plain = plainBodyText(body, text);
    if (!plain && body.format() != BodyFormat::waveBlocksJson())
        return BodyWriteResult::UnsupportedFormat;
    auto &entry = *it.value();
    if (!plain) {
        entry.typedBody = body;
        entry.revision = Revision{entry.revision.value + 1};
        Q_EMIT bodyChanged(block, body, entry.revision);
        return BodyWriteResult::Written;
    }
    const std::string currentText = entry.engine->text();
    const QByteArray replacement = text.toUtf8();
    if (currentText != std::string(replacement.constData(), static_cast<std::size_t>(replacement.size()))) {
        auto operation = entry.engine->try_replace(0, entry.engine->length(),
                                                   std::string(replacement.constData(), static_cast<std::size_t>(replacement.size())));
        if (!operation.ok())
            return BodyWriteResult::UnsupportedFormat;
        auto encoded = CollabText::Crdt::encode_operation(operation.value());
        if (!encoded.ok())
            throw std::runtime_error("failed to encode deterministic legacy replacement");
        entry.history.push_back(std::move(encoded.value()));
    }
    entry.typedBody.reset();
    entry.revision = Revision{entry.revision.value + 1};
    const auto current = this->body(block);
    Q_EMIT bodyChanged(block, *current, entry.revision);
    return BodyWriteResult::Written;
}

DocumentUpdateResult CollabTextDocument::createTextUpdate(const BlockId &block,
                                                           qsizetype start,
                                                           qsizetype removeLength,
                                                           const QString &insertText)
{
    const auto found = m_entries.constFind(block.value);
    if (found == m_entries.cend())
        return {DocumentUpdateStatus::BlockMissing, {}, QStringLiteral("block is not present")};
    if (found.value()->typedBody)
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("typed non-text body does not accept text updates")};
    if (!m_writerIdentity)
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("no durable writer identity is configured"), true};
    if (start < 0 || removeLength < 0 || start > std::numeric_limits<int>::max()
        || removeLength > std::numeric_limits<int>::max())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("text edit range is outside the supported range")};
    if (!validUtf16(insertText))
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("text edit contains invalid UTF-16")};

    auto allocator = m_writerIdentity(m_conversation, block, m_epoch);
    if (!allocator)
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("durable writer identity is unavailable")};
    const auto scope = scopeFor(m_conversation, block, m_epoch);
    auto created = CollabText::CrdtEngine::create(std::move(allocator), scope);
    if (!created.ok())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("could not create local text writer")};
    auto writer = std::move(created.value());
    for (const auto &bytes : found.value()->history) {
        auto decoded = CollabText::Crdt::decode_operation(bytes);
        if (!decoded.ok())
            return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("stored document projection history is invalid")};
        const auto replayed = writer->apply_remote(decoded.value());
        if (replayed.kind() != CollabText::ApplyOutcomeKind::applied
            && replayed.kind() != CollabText::ApplyOutcomeKind::duplicate
            && replayed.kind() != CollabText::ApplyOutcomeKind::deferred)
            return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("local writer could not replay the document prefix")};
    }
    if (writer->deferred_operation_count() != 0)
        return {DocumentUpdateStatus::Deferred, {}, QStringLiteral("document prefix has unresolved causal dependencies")};
    auto operation = writer->try_replace(static_cast<int>(start), static_cast<int>(removeLength),
                                         insertText.toUtf8().toStdString());
    if (!operation.ok())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("CollabText rejected the local UTF-16 edit")};
    auto encoded = CollabText::Crdt::encode_operation(operation.value());
    if (!encoded.ok())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("CollabText could not encode the local edit")};

    const auto applied = found.value()->engine->apply_remote(operation.value());
    if (applied.kind() != CollabText::ApplyOutcomeKind::applied)
        return {translate(applied), {}, QStringLiteral("local update was not applied to the projection")};
    found.value()->history.push_back(encoded.value());
    ++found.value()->revision.value;
    const auto current = body(block);
    Q_EMIT bodyChanged(block, *current, found.value()->revision);
    return {DocumentUpdateStatus::Applied, wrapUpdate(encoded.value()), {}};
}

DocumentMarkerUpdateResult CollabTextDocument::createMarkerUpdate(const BlockId &block,
                                                                   qsizetype offset,
                                                                   AnchorAffinity affinity)
{
    Q_UNUSED(affinity)
    const auto found = m_entries.constFind(block.value);
    if (found == m_entries.cend())
        return {DocumentUpdateStatus::BlockMissing, {}, Position::null(), QStringLiteral("block is not present")};
    if (found.value()->typedBody)
        return {DocumentUpdateStatus::Unsupported, {}, Position::null(), QStringLiteral("typed non-text body has no within-block markers")};
    if (!m_writerIdentity)
        return {DocumentUpdateStatus::Unsupported, {}, Position::null(),
                QStringLiteral("no durable writer identity is configured")};
    const QString text = body(block)->toPlainText();
    if (offset < 0 || offset > text.size()
        || (offset > 0 && offset < text.size() && text.at(offset - 1).isHighSurrogate()
            && text.at(offset).isLowSurrogate()))
        return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                QStringLiteral("marker offset is outside a Unicode scalar boundary")};

    auto allocator = m_writerIdentity(m_conversation, block, m_epoch);
    if (!allocator)
        return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                QStringLiteral("durable writer identity is unavailable")};
    if (!found.value()->markerWriter) {
        auto created = CollabText::CrdtEngine::create(std::move(allocator), scopeFor(m_conversation, block, m_epoch));
        if (!created.ok())
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("could not create local marker writer")};
        found.value()->markerWriter = std::move(created.value());
        for (const auto &bytes : found.value()->history) {
            auto decoded = CollabText::Crdt::decode_operation(bytes);
            if (!decoded.ok())
                return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                        QStringLiteral("stored document projection history is invalid")};
            const auto replayed = found.value()->markerWriter->apply_remote(decoded.value());
            if (replayed.kind() != CollabText::ApplyOutcomeKind::applied
                && replayed.kind() != CollabText::ApplyOutcomeKind::duplicate
                && replayed.kind() != CollabText::ApplyOutcomeKind::deferred)
                return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                        QStringLiteral("local marker writer could not replay the document prefix")};
        }
        if (m_loadLocalHistory) {
            QByteArray snapshotBytes;
            QString error;
            if (!m_loadLocalHistory(m_conversation, block, m_epoch, snapshotBytes, error))
                return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                        error.isEmpty() ? QStringLiteral("could not load actor-local marker undo state") : error};
            if (!snapshotBytes.isEmpty()) {
                CollabText::Crdt::LocalHistorySnapshot snapshot;
                if (!decodeLocalHistory(snapshotBytes, snapshot)
                    || !found.value()->markerWriter->restore_local_history(snapshot).ok())
                    return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                            QStringLiteral("stored actor-local marker undo state does not match accepted history")};
            }
        }
        found.value()->markerWriterHistoryRestored = true;
    }
    if (found.value()->markerWriter->deferred_operation_count() != 0)
        return {DocumentUpdateStatus::Deferred, {}, Position::null(),
                QStringLiteral("document prefix has unresolved causal dependencies")};
    const auto byteOffset = text.left(offset).toUtf8().size();
    auto insertion = found.value()->markerWriter->try_insert_marker(static_cast<std::uint32_t>(byteOffset));
    if (!insertion.ok())
        return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                QStringLiteral("CollabText rejected the marker insertion")};
    auto operation = CollabText::Crdt::encode_operation(insertion.value().operation);
    auto marker = CollabText::encode_position(CollabText::PositionToken{insertion.value().marker});
    if (!operation.ok() || !marker.ok())
        return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                QStringLiteral("CollabText could not encode the marker operation")};
    const QByteArray token = QByteArrayLiteral("wpos2:")
        + QByteArray(marker.value().data(), static_cast<qsizetype>(marker.value().size()))
              .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return {DocumentUpdateStatus::Applied, wrapUpdate(operation.value()), Position::fromToken(token), {}};
}

DocumentMarkerUpdateResult CollabTextDocument::createMarkerCompensationUpdate(const BlockId &block,
                                                                               const Position &position,
                                                                               bool restore)
{
    const auto found = m_entries.constFind(block.value);
    if (found == m_entries.cend())
        return {DocumentUpdateStatus::BlockMissing, {}, Position::null(), QStringLiteral("block is not present")};
    if (found.value()->typedBody)
        return {DocumentUpdateStatus::Unsupported, {}, Position::null(), QStringLiteral("typed non-text body has no within-block markers")};
    if (!m_writerIdentity)
        return {DocumentUpdateStatus::Unsupported, {}, Position::null(),
                QStringLiteral("no durable writer identity is configured")};
    if (!position.token().startsWith("wpos2:"))
        return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("marker token is not wpos2")};
    const QByteArray suffix = position.token().mid(6);
    if (suffix.isEmpty() || suffix.contains('=') || suffix.contains('+') || suffix.contains('/'))
        return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("marker token is noncanonical")};
    const QByteArray encoded = QByteArray::fromBase64(suffix, QByteArray::Base64UrlEncoding
                                                               | QByteArray::AbortOnBase64DecodingErrors);
    if (encoded.isEmpty() || encoded.toBase64(QByteArray::Base64UrlEncoding
                                                   | QByteArray::OmitTrailingEquals) != suffix)
        return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("marker token is malformed")};
    const std::string bytes(encoded.constData(), static_cast<std::size_t>(encoded.size()));
    auto marker = CollabText::decode_position_as<CollabText::TextMarker>(bytes);
    if (!marker.ok())
        return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("token is not a text marker")};
    const auto scope = CollabText::position_scope(CollabText::PositionToken{marker.value()});
    if (!scope.ok() || scope.value() != scopeFor(m_conversation, block, m_epoch))
        return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("marker scope does not match block")};

    auto &writer = found.value()->markerWriter;
    const bool createdWriter = !writer;
    if (createdWriter) {
        auto allocator = m_writerIdentity(m_conversation, block, m_epoch);
        if (!allocator)
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("durable writer identity is unavailable")};
        auto created = CollabText::CrdtEngine::create(std::move(allocator), scopeFor(m_conversation, block, m_epoch));
        if (!created.ok())
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("could not create local marker writer")};
        writer = std::move(created.value());
    }
    const auto removal = found.value()->markerRemovalAt.constFind(position.token());
    if (restore && removal == found.value()->markerRemovalAt.cend())
        return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                QStringLiteral("canonical history has no retained marker removal to restore")};
    for (std::size_t index = 0; createdWriter && index < found.value()->history.size(); ++index) {
        const auto &operationBytes = found.value()->history[index];
        auto decoded = CollabText::Crdt::decode_operation(operationBytes);
        if (!decoded.ok())
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("stored document history is invalid")};
        const auto replayed = writer->apply_remote(decoded.value());
        if (replayed.kind() != CollabText::ApplyOutcomeKind::applied
            && replayed.kind() != CollabText::ApplyOutcomeKind::duplicate
            && replayed.kind() != CollabText::ApplyOutcomeKind::deferred)
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("marker writer could not replay prefix")};
    }
    if (createdWriter && m_loadLocalHistory) {
        QByteArray snapshotBytes;
        QString error;
        if (!m_loadLocalHistory(m_conversation, block, m_epoch, snapshotBytes, error))
            return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                    error.isEmpty() ? QStringLiteral("could not load actor-local marker undo state") : error};
        if (snapshotBytes.isEmpty()) {
            if (restore)
                return {DocumentUpdateStatus::Unsupported, {}, Position::null(),
                        QStringLiteral("actor-local marker undo state is unavailable for restoration")};
        } else {
            CollabText::Crdt::LocalHistorySnapshot snapshot;
            if (!decodeLocalHistory(snapshotBytes, snapshot))
                return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                        QStringLiteral("stored actor-local marker undo state is malformed")};
            const auto restoredHistory = writer->restore_local_history(snapshot);
            if (!restoredHistory.ok())
                return {DocumentUpdateStatus::Rejected, {}, Position::null(),
                        QStringLiteral("stored actor-local marker undo state does not match accepted history: %1")
                            .arg(QString::fromUtf8(restoredHistory.error().message().data(),
                                                   static_cast<qsizetype>(restoredHistory.error().message().size())))};
        }
        found.value()->markerWriterHistoryRestored = true;
    }
    if (createdWriter && !restore)
        found.value()->markerWriterHistoryRestored = true;
    if (writer->deferred_operation_count() != 0)
        return {DocumentUpdateStatus::Deferred, {}, Position::null(), QStringLiteral("document prefix has unresolved dependencies")};
    CollabText::Crdt::Operation operation;
    if (restore) {
        auto compensation = writer->try_undo();
        if (!compensation.ok() || !compensation.value())
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("Core did not provide marker undo compensation")};
        operation = *compensation.value();
    } else {
        // A fresh session writer must first replay the shared prefix above;
        // the removal itself then creates the local undo entry used by a later
        // compensation in this session.
        auto removed = writer->try_remove_marker(marker.value());
        if (!removed.ok())
            return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("CollabText rejected marker removal")};
        operation = removed.value();
    }
    const auto encodedOperation = CollabText::Crdt::encode_operation(operation);
    if (!encodedOperation.ok())
        return {DocumentUpdateStatus::Rejected, {}, Position::null(), QStringLiteral("CollabText could not encode marker compensation")};
    return {DocumentUpdateStatus::Applied, wrapUpdate(encodedOperation.value()), position, {}};
}

void CollabTextDocument::rememberAnchorPosition(const BlockId &block, const Position &position)
{
    const auto it = m_entries.find(block.value);
    if (it != m_entries.end() && !position.isNull()) {
        it.value()->anchorTokens.insert(position.token());
        const AnchorResolution resolution = resolveAnchor(block, position);
        if (std::holds_alternative<AnchorStatus>(resolution)
            && std::get<AnchorStatus>(resolution) == AnchorStatus::Detached
            && !it.value()->history.empty()) {
            it.value()->markerRemovalAt.insert(position.token(), it.value()->history.size() - 1);
        } else {
            it.value()->markerRemovalAt.remove(position.token());
        }
    }
}

DocumentUpdateResult CollabTextDocument::applyAcceptedUpdate(const BlockId &block, const QByteArray &update)
{
    auto it = m_entries.find(block.value);
    if (it == m_entries.end())
        return {DocumentUpdateStatus::BlockMissing, {}, QStringLiteral("block is not present")};
    if (it.value()->typedBody)
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("typed non-text body does not accept text updates")};
    std::string bytes;
    if (!unwrapUpdate(update, bytes))
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("malformed or noncanonical wdlt1 update")};
    auto decoded = CollabText::Crdt::decode_operation(bytes);
    if (!decoded.ok())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("CollabText operation is malformed or unsupported")};
    const auto applied = it.value()->engine->apply_remote(decoded.value());
    const auto status = translate(applied);
    QString localHistoryError;
    if ((status == DocumentUpdateStatus::Applied || status == DocumentUpdateStatus::Duplicate
         || status == DocumentUpdateStatus::Deferred)
        && it.value()->markerWriter) {
        const auto writerOutcome = it.value()->markerWriter->apply_remote(decoded.value());
        const auto writerStatus = translate(writerOutcome);
        if (writerStatus != DocumentUpdateStatus::Applied && writerStatus != DocumentUpdateStatus::Duplicate
            && writerStatus != DocumentUpdateStatus::Deferred) {
            // The actor-local undo engine is disposable metadata. Never let it
            // turn an already accepted canonical update into a projection
            // failure; drop the local writer and report the lost undo state.
            it.value()->markerWriter.reset();
            it.value()->markerWriterHistoryRestored = false;
            localHistoryError = QStringLiteral("local marker writer diverged from accepted document history");
        }
    }
    if (status == DocumentUpdateStatus::Applied) {
        it.value()->history.push_back(std::move(bytes));
        ++it.value()->revision.value;
        if (it.value()->markerWriter && m_saveLocalHistory && it.value()->markerWriterHistoryRestored) {
            QString error;
            const QByteArray snapshot = encodeLocalHistory(it.value()->markerWriter->local_history_snapshot());
            if (snapshot.isEmpty() || !m_saveLocalHistory(m_conversation, block, m_epoch, snapshot, error))
                localHistoryError = error.isEmpty() ? QStringLiteral("could not persist actor-local undo state") : error;
        }
        const auto current = body(block);
        Q_EMIT bodyChanged(block, *current, it.value()->revision);
    } else if (status == DocumentUpdateStatus::Deferred) {
        // Core retains this operation until its prerequisite arrives. Retain the
        // same canonical order for writer reconstruction and advance the event
        // revision now; the later dependency application emits the new body.
        it.value()->history.push_back(std::move(bytes));
        ++it.value()->revision.value;
    }
    return {status, status == DocumentUpdateStatus::Applied || status == DocumentUpdateStatus::Deferred
                        ? update
                        : QByteArray(),
            localHistoryError};
}

std::optional<DocumentUpdateProducer> CollabTextDocument::producerIdentity(const QByteArray &update) const
{
    std::string bytes;
    if (!unwrapUpdate(update, bytes))
        return std::nullopt;
    auto decoded = CollabText::Crdt::decode_operation(bytes);
    if (!decoded.ok())
        return std::nullopt;
    const auto identity = CollabText::Crdt::op_identity(decoded.value());
    const auto actor = identity.actor.bytes();
    if (!identity.actor.valid() || identity.counter == 0
        || identity.counter == std::numeric_limits<std::uint64_t>::max())
        return std::nullopt;
    return DocumentUpdateProducer{
        QByteArray(reinterpret_cast<const char *>(actor.data()), static_cast<qsizetype>(actor.size())),
        identity.counter};
}

Position CollabTextDocument::anchorAt(const BlockId &block, qsizetype offset, AnchorAffinity affinity)
{
    Q_UNUSED(block)
    Q_UNUSED(offset)
    Q_UNUSED(affinity)
    // T-404 callers must submit the paired marker update and position as one
    // reply event; this query-only legacy API cannot safely mint an unlogged id.
    return Position::null();
}

AnchorResolution CollabTextDocument::resolveAnchor(const BlockId &block, const Position &position) const
{
    if (!contains(block))
        return AnchorStatus::Gone;
    if (position.isNull())
        return ResolvedOffset{0};
    if (!position.token().startsWith("wpos2:"))
        return AnchorStatus::Stale;
    const QByteArray suffix = position.token().mid(6);
    if (suffix.contains('=') || suffix.contains('+') || suffix.contains('/'))
        return AnchorStatus::Stale;
    const QByteArray encoded = QByteArray::fromBase64(suffix, QByteArray::Base64UrlEncoding);
    if (encoded.isEmpty()
        || encoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != suffix)
        return AnchorStatus::Stale;
    const std::string bytes(encoded.constData(), static_cast<std::size_t>(encoded.size()));
    const auto expected = scopeFor(m_conversation, block, m_epoch);
    auto scoped = CollabText::validate_position_scope(bytes, expected);
    if (!scoped.ok()) {
        const auto code = scoped.error().code();
        if (code == CollabText::ErrorCode::not_found
            || code == CollabText::ErrorCode::unresolvable_anchor
            || code == CollabText::ErrorCode::detached)
            return AnchorStatus::Detached;
        return AnchorStatus::Stale;
    }
    auto marker = CollabText::decode_position_as<CollabText::TextMarker>(bytes);
    if (!marker.ok())
        return AnchorStatus::Stale;
    const auto it = m_entries.constFind(block.value);
    if (!it.value()->anchorTokens.contains(position.token()))
        return AnchorStatus::Detached;
    auto resolved = it.value()->engine->resolve(marker.value());
    if (!resolved.ok()) {
        if (resolved.error().code() == CollabText::ErrorCode::not_found
            || resolved.error().code() == CollabText::ErrorCode::unresolvable_anchor
            || resolved.error().code() == CollabText::ErrorCode::detached)
            return AnchorStatus::Detached;
        return AnchorStatus::Stale;
    }
    if (resolved.value().collapsed())
        return AnchorStatus::Detached;
    const QByteArray current = it.value()->engine->text().c_str();
    const QString prefix = QString::fromUtf8(current.constData(), static_cast<qsizetype>(resolved.value().byte_offset));
    if (prefix.isNull() && resolved.value().byte_offset != 0)
        return AnchorStatus::Stale;
    return ResolvedOffset{prefix.size()};
}

} // namespace Wave::CollabTextAdapter
