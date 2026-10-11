// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/collabtext/LegacyBodyTranslator.h"

#include <collabtext/Anchor.h>
#include <collabtext/CrdtEngine.h>
#include <collabtext/Projection.h>
#include <collabtext/Serialization.h>

#include <QHash>

#include <limits>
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

} // namespace

struct CollabTextDocument::Entry
{
    std::unique_ptr<CollabText::CrdtEngine> engine;
    Revision revision = NoRevision;
    std::vector<std::string> history;
};

CollabTextDocument::CollabTextDocument(ConversationId conversation,
                                       std::uint64_t epoch,
                                       WriterIdentityFactory writerIdentity,
                                       QObject *parent)
    : Document(parent)
    , m_conversation(std::move(conversation))
    , m_epoch(epoch)
    , m_writerIdentity(std::move(writerIdentity))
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
    if (!plainBodyText(body, text))
        throw std::invalid_argument("CollabTextDocument currently accepts only text/plain bodies");
    auto entry = createEntry(block);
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
    const std::string text = it.value()->engine->text();
    return BlockBody::plainText(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())));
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
    if (!plainBodyText(body, text))
        return BodyWriteResult::UnsupportedFormat;
    auto &entry = *it.value();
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
    if (!m_writerIdentity)
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("no durable writer identity is configured")};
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

DocumentUpdateResult CollabTextDocument::applyAcceptedUpdate(const BlockId &block, const QByteArray &update)
{
    auto it = m_entries.find(block.value);
    if (it == m_entries.end())
        return {DocumentUpdateStatus::BlockMissing, {}, QStringLiteral("block is not present")};
    std::string bytes;
    if (!unwrapUpdate(update, bytes))
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("malformed or noncanonical wdlt1 update")};
    auto decoded = CollabText::Crdt::decode_operation(bytes);
    if (!decoded.ok())
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("CollabText operation is malformed or unsupported")};
    const auto applied = it.value()->engine->apply_remote(decoded.value());
    const auto status = translate(applied);
    if (status == DocumentUpdateStatus::Applied) {
        it.value()->history.push_back(std::move(bytes));
        ++it.value()->revision.value;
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
            {}};
}

Position CollabTextDocument::anchorAt(const BlockId &block, qsizetype offset, AnchorAffinity affinity)
{
    Q_UNUSED(block)
    Q_UNUSED(offset)
    Q_UNUSED(affinity)
    // T-404 binds marker creation atomically with the reply event. Creating a
    // marker here would mutate projection without an event, so inline pins stay
    // unavailable until that event path is implemented.
    return Position::null();
}

AnchorResolution CollabTextDocument::resolveAnchor(const BlockId &block, const Position &position) const
{
    if (!contains(block))
        return AnchorStatus::Gone;
    return position.isNull() ? AnchorResolution{ResolvedOffset{0}} : AnchorResolution{AnchorStatus::Stale};
}

} // namespace Wave::CollabTextAdapter
