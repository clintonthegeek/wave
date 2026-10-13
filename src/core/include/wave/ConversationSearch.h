// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QList>
#include <QString>

#include <functional>
#include <optional>
#include <cstdint>

namespace Wave
{

enum class SearchScope : std::uint8_t { Current, History, Both };
enum class SearchSource : std::uint8_t { Current, History };
enum class SearchField : std::uint8_t { Title, Body, AttachmentName };

qsizetype searchUnicodeScalarCount(const QString &text);

struct SearchRequest
{
    QString query;
    SearchScope scope = SearchScope::Both;
    int limit = 50;
    QString cursor;

    friend bool operator==(const SearchRequest &, const SearchRequest &) = default;
};

struct SearchResult
{
    ConversationId conversation;
    std::optional<BlockId> block;
    Seq seq;
    SearchSource source = SearchSource::Current;
    SearchField field = SearchField::Body;
    QString snippet;

    friend bool operator==(const SearchResult &, const SearchResult &) = default;
};

struct SearchPage
{
    QList<SearchResult> results;
    std::optional<QString> nextCursor;

    friend bool operator==(const SearchPage &, const SearchPage &) = default;
};

/// Cross-conversation content search. Implementations bind an actor at
/// construction/authentication time; a query cannot select another identity.
/// The callback permits both local indexes and authenticated remote services
/// without exposing their storage or transport mechanisms to the shell.
class ConversationSearch
{
public:
    using Callback = std::function<void(std::optional<SearchPage>, QString)>;

    virtual ~ConversationSearch() = default;
    virtual void search(const SearchRequest &request, Callback callback) = 0;
};

} // namespace Wave
