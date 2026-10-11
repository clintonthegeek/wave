// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/LegacyBodyTranslator.h"

#include <collabtext/CrdtEngine.h>
#include <collabtext/Projection.h>
#include <collabtext/Serialization.h>

#include <limits>
#include <string>

namespace Wave::CollabTextAdapter
{

struct LegacyBodyTranslator::Impl
{
    QString error;
    CollabText::PositionScope scope;
    std::shared_ptr<CollabText::ProjectionAllocator> allocator;
    std::unique_ptr<CollabText::CrdtEngine> engine;
    bool hasInsert = false;

    Impl(const ConversationId &conversation, const BlockId &block, std::uint32_t epoch)
    {
        if (epoch == 0) {
            error = QStringLiteral("legacy document epoch must be positive");
            return;
        }
        scope = CollabText::PositionScope{conversation.value.toStdString(),
                                          block.value.toStdString(),
                                          CollabText::Primitive::text,
                                          epoch};
        auto allocated = CollabText::ProjectionAllocator::create(scope, "wave/legacy-body", Version);
        if (!allocated.ok()) {
            error = QStringLiteral("cannot create deterministic legacy projection identity");
            return;
        }
        allocator = std::move(allocated.value());
        auto created = CollabText::CrdtEngine::create(allocator, scope);
        if (!created.ok()) {
            error = QStringLiteral("cannot create legacy body projection");
            return;
        }
        engine = std::move(created.value());
    }
};

LegacyBodyTranslator::LegacyBodyTranslator(const ConversationId &conversation,
                                           const BlockId &block,
                                           std::uint32_t epoch)
    : m_impl(std::make_unique<Impl>(conversation, block, epoch))
{
}

LegacyBodyTranslator::~LegacyBodyTranslator() = default;

bool LegacyBodyTranslator::isValid() const
{
    return m_impl && m_impl->engine != nullptr;
}

QString LegacyBodyTranslator::error() const
{
    return m_impl ? m_impl->error : QStringLiteral("legacy translator is unavailable");
}

bool LegacyBodyTranslator::apply(const Event &event, QByteArray &encoded)
{
    encoded.clear();
    if (!isValid())
        return false;
    if (event.conversation.value != QString::fromStdString(m_impl->scope.document)) {
        m_impl->error = QStringLiteral("legacy event belongs to a different conversation");
        return false;
    }

    std::optional<std::string> body;
    bool insert = false;
    if (const auto *payload = std::get_if<InsertBlock>(&event.operation)) {
        if (payload->block.value != QString::fromStdString(m_impl->scope.stream))
            return true;
        if (payload->bodyFormat != BodyFormat::textPlain()) {
            m_impl->error = QStringLiteral("legacy text translator cannot convert a non-text body format");
            return false;
        }
        body = payload->body.toUtf8().toStdString();
        insert = true;
    } else if (const auto *payload = std::get_if<ReplaceBody>(&event.operation)) {
        if (payload->block.value != QString::fromStdString(m_impl->scope.stream))
            return true;
        if (payload->bodyFormat != BodyFormat::textPlain()) {
            m_impl->error = QStringLiteral("legacy text translator cannot convert a non-text body format");
            return false;
        }
        body = payload->body.toUtf8().toStdString();
    } else {
        return true;
    }

    if (insert && m_impl->hasInsert) {
        m_impl->error = QStringLiteral("legacy block stream contains more than one block.insert");
        return false;
    }
    if (!insert && !m_impl->hasInsert) {
        m_impl->error = QStringLiteral("legacy block.replace_body appears before block.insert");
        return false;
    }

    if (insert && body->empty()) {
        m_impl->hasInsert = true;
        m_impl->error.clear();
        return true;
    }
    if (!insert && m_impl->engine->text() == *body) {
        m_impl->error.clear();
        return true;
    }

    CollabText::Result<CollabText::Crdt::Operation> operation = insert
        ? m_impl->engine->try_insert(0, *body)
        : m_impl->engine->try_replace(0, m_impl->engine->length(), *body);
    if (!operation.ok()) {
        m_impl->error = QStringLiteral("collabtext refused a valid legacy whole-body transition");
        return false;
    }
    auto bytes = CollabText::Crdt::encode_operation(operation.value());
    if (!bytes.ok()) {
        m_impl->error = QStringLiteral("collabtext could not encode the legacy body operation");
        return false;
    }
    encoded = QByteArray::fromStdString(bytes.value());
    m_impl->hasInsert = m_impl->hasInsert || insert;
    m_impl->error.clear();
    return true;
}

QString LegacyBodyTranslator::plainText() const
{
    if (!isValid())
        return {};
    const std::string text = m_impl->engine->text();
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace Wave::CollabTextAdapter
