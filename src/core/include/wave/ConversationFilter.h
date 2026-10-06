// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"
#include "wave/Types.h"

#include <QList>
#include <QString>

#include <optional>

namespace Wave
{

/// What the left pane's list is currently filtering the middle pane by.
///
/// ## Why this is a closed enum and not a string
///
/// The three values are the whole of Wave's navigation model at stage 1, and each
/// one has a definition that is a *fact about conversations*, not a display
/// choice:
///
///   * `AllConversations` — everything the source reports.
///   * `Inbox` — **not archived**, per ADR 0008 and T-116. Not "unread", and the
///     distinction is the task: unread means activity past `last_seen_event_seq`
///     and is *paint* on a digest line, while Inbox membership is the flag Done
///     sets. The filter used to be `unread`, which combined with mark-read-on-open
///     to remove a wave from the Inbox the moment you read it — a filter answering
///     a question nobody asked, so you had to click a wave twice to open it.
///     Both facts come from the source and neither is compared here.
///   * `CreatedByMe` — this client is the creator (§4.1).
///
/// A free-text filter identifier would let the navigation list grow entries whose
/// meaning is decided in a widget, and the inbox is precisely the case where that
/// matters — "unread" as a UI-side comparison of two integers is how T-110 turns
/// into a UI bug. Adding a section is a spec or ADR amendment.
enum class ConversationFilter : std::uint8_t {
    AllConversations,
    Inbox,
    CreatedByMe,
};

/// The stable identifier for a filter, for persistence and for tests. Not
/// user-visible: the pane shows a translated label.
QString conversationFilterId(ConversationFilter filter);

/// The inverse of `conversationFilterId`. Returns `std::nullopt` for an
/// unregistered id, because a persisted filter from a future or corrupted
/// version must not silently become "all conversations" — that would show the
/// user conversations they had chosen to filter out.
std::optional<ConversationFilter> conversationFilterFromId(const QString &id);

/// Applies `filter` to `summaries`.
///
/// A free function rather than a model method so the rule is testable without a
/// widget, and so "which conversations are in my inbox" has exactly one answer.
/// `searchText` narrows further by case-insensitive substring over the title and
/// the participants — the stage-1 scope, deliberately. T-802 replaces this with
/// search over reconstructed state and event history, which is a different and
/// larger question, and it must not be confused with filtering a list we already
/// hold.
QList<ConversationSummary> applyConversationFilter(const QList<ConversationSummary> &summaries,
                                                    ConversationFilter filter,
                                                    const QString &searchText = QString());

} // namespace Wave
