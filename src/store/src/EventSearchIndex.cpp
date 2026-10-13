// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/EventSearchIndex.h"

#include "wave/Document.h"
#include "wave/EventStore.h"

#include <QCryptographicHash>
#include <QRegularExpression>
#include <QStringList>
#include <QVector>

#include <unicode/ustring.h>
#include <unicode/stringoptions.h>
#include <QUuid>

#include <algorithm>

namespace Wave
{

namespace
{

struct SearchDocument
{
    SearchResult result;
    QString text;
};

} // namespace

QString normalizeSearchText(const QString &text)
{
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    const QString compatibilityNormalized = text.normalized(QString::NormalizationForm_KC);
    if (compatibilityNormalized.isEmpty())
        return {};

    UErrorCode status = U_ZERO_ERROR;
    const auto *source = reinterpret_cast<const UChar *>(compatibilityNormalized.utf16());
    const int32_t sourceLength = static_cast<int32_t>(compatibilityNormalized.size());
    const int32_t required = u_strFoldCase(nullptr, 0, source, sourceLength,
                                           U_FOLD_CASE_DEFAULT, &status);
    if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(status))
        return {};
    status = U_ZERO_ERROR;
    QVector<UChar> folded(static_cast<qsizetype>(required) + 1);
    const int32_t written = u_strFoldCase(folded.data(), required + 1, source, sourceLength,
                                          U_FOLD_CASE_DEFAULT, &status);
    if (U_FAILURE(status))
        return {};
    QString foldedText = QString::fromUtf16(
        reinterpret_cast<const char16_t *>(folded.constData()), written);
    return foldedText.replace(whitespace, QStringLiteral(" ")).trimmed();
}

namespace
{

QString boundedSnippet(const QString &text, qsizetype matchAt)
{
    qsizetype start = matchAt > 48 ? matchAt - 48 : 0;
    if (start > 0 && text.at(start).isLowSurrogate())
        --start;
    qsizetype end = start;
    qsizetype count = 0;
    while (end < text.size() && count < 160) {
        if (text.at(end).isHighSurrogate() && end + 1 < text.size()
            && text.at(end + 1).isLowSurrogate())
            end += 2;
        else
            ++end;
        ++count;
    }
    return text.mid(start, end - start);
}

bool bodyChanged(const Event &event)
{
    return std::holds_alternative<InsertBlock>(event.operation)
        || std::holds_alternative<ReplaceBody>(event.operation)
        || std::holds_alternative<ApplyDelta>(event.operation);
}

int sourceOrder(SearchSource source)
{
    return source == SearchSource::Current ? 0 : 1;
}

int fieldOrder(SearchField field)
{
    switch (field) {
    case SearchField::Title: return 0;
    case SearchField::Body: return 1;
    case SearchField::AttachmentName: return 2;
    }
    return 3;
}

bool lessResult(const SearchResult &a, const SearchResult &b)
{
    if (a.conversation.value != b.conversation.value)
        return a.conversation.value < b.conversation.value;
    if (a.block.has_value() != b.block.has_value())
        return !a.block.has_value();
    if (a.block && a.block->value != b.block->value)
        return a.block->value < b.block->value;
    if (a.seq.value != b.seq.value)
        return a.seq.value < b.seq.value;
    if (sourceOrder(a.source) != sourceOrder(b.source))
        return sourceOrder(a.source) < sourceOrder(b.source);
    return fieldOrder(a.field) < fieldOrder(b.field);
}

void appendBodyDocuments(QList<SearchDocument> &documents,
                         const ConversationId &conversation,
                         const BlockId &block,
                         Seq seq,
                         SearchSource source,
                         const BlockBody &body)
{
    const QString plain = body.toPlainText();
    if (!plain.isEmpty()) {
        documents.append(SearchDocument{
            SearchResult{conversation, block, seq, source, SearchField::Body, {}}, plain});
    }
    QStringList attachmentNames;
    for (const TypedNode &node : body.nodes()) {
        if (node.kind == TypedNodeKind::Attachment && node.attachment
            && !node.attachment->name().isEmpty()) {
            attachmentNames.append(node.attachment->name());
        }
    }
    if (!attachmentNames.isEmpty()) {
        documents.append(SearchDocument{
            SearchResult{conversation, block, seq, source, SearchField::AttachmentName, {}},
            attachmentNames.join(QLatin1Char(' '))});
    }
}

} // namespace

struct EventSearchIndex::IndexedConversation
{
    std::unique_ptr<ConversationProjection> projection;
    QList<SearchDocument> history;
};

struct EventSearchIndex::CursorState
{
    QString actor;
    QString query;
    QString readableSet;
    SearchScope scope = SearchScope::Both;
    int limit = 50;
    SearchResult after;
};

EventSearchIndex::EventSearchIndex(EventStore &store, Actor actor)
    : m_store(store), m_actor(std::move(actor))
{
}

EventSearchIndex::~EventSearchIndex() = default;

std::optional<Failed> EventSearchIndex::refreshConversation(const ConversationId &conversation,
                                                            bool rebuildIndex,
                                                            QString *error)
{
    auto &index = m_conversations[conversation.value];
    if (rebuildIndex || !index) {
        index = std::make_shared<IndexedConversation>();
        index->projection = std::make_unique<ConversationProjection>(
            QSqlDatabase{}, ProjectionState{}, m_store.createDocument(conversation));
    }
    if (!index->projection) {
        if (error)
            *error = QStringLiteral("search projection is unavailable");
        return Failed{QStringLiteral("search projection is unavailable"), false};
    }

    const Seq before = index->projection->appliedSeq();
    const QList<Event> events = m_store.eventsAfter(conversation, before);
    for (const Event &event : events) {
        index->projection->apply(event);
        if (!bodyChanged(event))
            continue;
        const BlockId *blockId = nullptr;
        if (const auto *insert = std::get_if<InsertBlock>(&event.operation))
            blockId = &insert->block;
        else if (const auto *replace = std::get_if<ReplaceBody>(&event.operation))
            blockId = &replace->block;
        else if (const auto *delta = std::get_if<ApplyDelta>(&event.operation))
            blockId = &delta->block;
        if (!blockId)
            continue;
        const auto body = index->projection->document().body(*blockId);
        if (body)
            appendBodyDocuments(index->history, conversation, *blockId, event.seq,
                                SearchSource::History, *body);
    }

    const Seq stored = m_store.committedSeq(conversation);
    if (index->projection->appliedSeq() != stored) {
        if (error)
            *error = QStringLiteral("search index could not reach the committed event frontier");
        return Failed{QStringLiteral("search index could not reach the committed event frontier"), true};
    }
    return std::nullopt;
}

std::optional<Failed> EventSearchIndex::refresh()
{
    if (!m_store.isOpen() || m_actor.isNull())
        return Failed{QStringLiteral("search index is not ready"), false};
    QString error;
    for (const ConversationId &conversation : m_store.conversations()) {
        if (const auto failure = refreshConversation(conversation, false, &error))
            return failure;
    }
    return std::nullopt;
}

std::optional<Failed> EventSearchIndex::rebuild()
{
    if (!m_store.isOpen() || m_actor.isNull())
        return Failed{QStringLiteral("search index is not ready"), false};
    m_conversations.clear();
    m_cursors.clear();
    QString error;
    for (const ConversationId &conversation : m_store.conversations()) {
        if (const auto failure = refreshConversation(conversation, true, &error))
            return failure;
    }
    return std::nullopt;
}

QString EventSearchIndex::readableFingerprint(const QList<ConversationId> &readable) const
{
    QStringList ids;
    ids.reserve(readable.size());
    for (const ConversationId &conversation : readable)
        ids.append(conversation.value);
    std::sort(ids.begin(), ids.end());
    QByteArray canonical;
    for (const QString &id : ids) {
        canonical.append(id.toUtf8());
        canonical.append('\0');
    }
    return QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex());
}

std::optional<QString> EventSearchIndex::currentReadableSetFingerprint() const
{
    const auto readable = m_store.conversationsFor(m_actor);
    if (!readable)
        return std::nullopt;
    return readableFingerprint(*readable);
}

bool EventSearchIndex::reauthorize(SearchPage &page, const QString &expectedFingerprint) const
{
    const auto fingerprint = currentReadableSetFingerprint();
    if (!fingerprint || *fingerprint != expectedFingerprint) {
        page = {};
        return false;
    }
    for (const SearchResult &result : page.results) {
        if (!m_store.actorMayRead(result.conversation, m_actor)) {
            page = {};
            return false;
        }
    }
    return true;
}

QList<SearchResult> EventSearchIndex::matchingResults(const QString &query,
                                                      SearchScope scope) const
{
    QList<SearchResult> results;
    const auto matches = [&query](const SearchDocument &document) -> std::optional<SearchResult> {
        const QString normalized = normalizeSearchText(document.text);
        const qsizetype at = normalized.indexOf(query, 0, Qt::CaseSensitive);
        if (at < 0)
            return std::nullopt;
        SearchResult result = document.result;
        result.snippet = boundedSnippet(normalized, at);
        return result;
    };

    for (auto it = m_conversations.cbegin(); it != m_conversations.cend(); ++it) {
        const IndexedConversation &indexed = *it.value();
        if (scope != SearchScope::History) {
            const ProjectionState &state = indexed.projection->state();
            if (!state.title.isEmpty()) {
                const SearchDocument title{
                    SearchResult{state.conversation, std::nullopt, state.seqHighWater,
                                 SearchSource::Current, SearchField::Title, {}},
                    state.title};
                if (const auto result = matches(title))
                    results.append(*result);
            }
            for (auto block = state.blocks.cbegin(); block != state.blocks.cend(); ++block) {
                if (block->deleted)
                    continue;
                const auto body = indexed.projection->document().body(block->id);
                if (!body)
                    continue;
                QList<SearchDocument> documents;
                appendBodyDocuments(documents, state.conversation, block->id,
                                    block->lastChangedSeq, SearchSource::Current, *body);
                for (const SearchDocument &document : documents) {
                    if (const auto result = matches(document))
                        results.append(*result);
                }
            }
        }
        if (scope != SearchScope::Current) {
            for (const SearchDocument &document : indexed.history) {
                if (const auto result = matches(document))
                    results.append(*result);
            }
        }
    }
    return results;
}

void EventSearchIndex::search(const SearchRequest &request, Callback callback)
{
    if (!callback)
        return;
    const QString query = normalizeSearchText(request.query);
    if (m_actor.isNull() || searchUnicodeScalarCount(request.query) > 256 || query.isEmpty()
        || request.limit < 1 || request.limit > 100) {
        callback(std::nullopt, QStringLiteral("search request is invalid"));
        return;
    }
    if (const auto failure = refresh()) {
        callback(std::nullopt, failure->reason);
        return;
    }
    const auto readable = m_store.conversationsFor(m_actor);
    if (!readable) {
        callback(std::nullopt, QStringLiteral("search is unavailable"));
        return;
    }
    const QString fingerprint = readableFingerprint(*readable);
    QSet<QString> allowed;
    for (const ConversationId &conversation : *readable)
        allowed.insert(conversation.value);

    std::optional<SearchResult> after;
    if (!request.cursor.isEmpty()) {
        const auto cursor = m_cursors.take(request.cursor);
        if (!cursor || cursor->actor != m_actor.address || cursor->query != query
            || cursor->scope != request.scope || cursor->limit != request.limit
            || cursor->readableSet != fingerprint) {
            callback(std::nullopt, QStringLiteral("search cursor is invalid or stale"));
            return;
        }
        after = cursor->after;
    }

    QList<SearchResult> results = matchingResults(query, request.scope);
    results.erase(std::remove_if(results.begin(), results.end(),
        [&allowed](const SearchResult &result) {
            return !allowed.contains(result.conversation.value);
        }), results.end());
    std::sort(results.begin(), results.end(), lessResult);
    if (after) {
        results.erase(std::remove_if(results.begin(), results.end(),
            [&after](const SearchResult &result) { return !lessResult(*after, result); }),
            results.end());
    }

    const auto latestReadable = m_store.conversationsFor(m_actor);
    if (!latestReadable || readableFingerprint(*latestReadable) != fingerprint) {
        callback(std::nullopt, QStringLiteral("search visibility changed during the query"));
        return;
    }
    SearchPage page;
    const qsizetype count = std::min<qsizetype>(request.limit, results.size());
    for (qsizetype i = 0; i < count; ++i) {
        const SearchResult &result = results.at(i);
        if (!m_store.actorMayRead(result.conversation, m_actor))
            continue;
        page.results.append(result);
    }
    if (results.size() > count && !page.results.isEmpty()) {
        auto cursor = std::make_shared<CursorState>();
        cursor->actor = m_actor.address;
        cursor->query = query;
        cursor->readableSet = fingerprint;
        cursor->scope = request.scope;
        cursor->limit = request.limit;
        cursor->after = page.results.last();
        const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_cursors.insert(token, std::move(cursor));
        page.nextCursor = token;
    }
    callback(page, {});
}

} // namespace Wave
