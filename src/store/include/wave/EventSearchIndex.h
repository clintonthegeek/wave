// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSearch.h"
#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"

#include <QHash>

#include <memory>
#include <optional>

namespace Wave
{

/// Stage-8 §4 text normalization: NFKC, full Unicode case-fold, and collapsed
/// whitespace. Kept with the Store implementation so Core remains Qt-Core-only.
QString normalizeSearchText(const QString &text);

/// Disposable actor-scoped search projection over the canonical event log.
/// It catches up from newly accepted events and can be discarded/rebuilt at
/// any time without changing conversation state.
class EventSearchIndex final : public ConversationSearch
{
public:
    EventSearchIndex(EventStore &store, Actor actor);
    ~EventSearchIndex() override;

    void search(const SearchRequest &request, Callback callback) override;
    std::optional<Failed> refresh();
    std::optional<Failed> rebuild();
    /// Captures the current readable-object set used to bind a serialized page.
    std::optional<QString> currentReadableSetFingerprint() const;
    /// Rechecks the actor's grants immediately before disclosure. A changed ACL
    /// clears hits and continuation state so neither can survive revocation.
    bool reauthorize(SearchPage &page, const QString &expectedFingerprint) const;

private:
    struct IndexedConversation;
    struct CursorState;

    std::optional<Failed> refreshConversation(const ConversationId &conversation,
                                              bool rebuild, QString *error);
    QList<SearchResult> matchingResults(const QString &normalizedQuery,
                                        SearchScope scope) const;
    QString readableFingerprint(const QList<ConversationId> &readable) const;

    EventStore &m_store;
    Actor m_actor;
    QHash<QString, std::shared_ptr<IndexedConversation>> m_conversations;
    QHash<QString, std::shared_ptr<CursorState>> m_cursors;
};

} // namespace Wave
