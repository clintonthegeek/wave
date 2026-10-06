// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/ConversationFilter.h"
#include "wave/ConversationSource.h"

namespace Wave
{

namespace
{

QString idOf(ConversationFilter filter)
{
    switch (filter) {
    case ConversationFilter::AllConversations:
        return QStringLiteral("all");
    case ConversationFilter::Inbox:
        return QStringLiteral("inbox");
    case ConversationFilter::CreatedByMe:
        return QStringLiteral("created-by-me");
    }
    // Unreachable: the enum is closed and every value is handled above. A new
    // member without a case here is a compile error at the switch, not a silent
    // wrong answer at runtime.
    Q_UNREACHABLE_RETURN(QString());
}

} // namespace

QString conversationFilterId(ConversationFilter filter)
{
    return idOf(filter);
}

std::optional<ConversationFilter> conversationFilterFromId(const QString &id)
{
    // Round-tripping through `idOf` rather than a hand-written second table: one
    // list of ids, so a new filter cannot be registered with an id that cannot be
    // read back. The loop is over three values; clarity beats a clever table.
    for (const auto candidate : {ConversationFilter::AllConversations,
                                 ConversationFilter::Inbox,
                                 ConversationFilter::CreatedByMe}) {
        if (idOf(candidate) == id)
            return candidate;
    }
    return std::nullopt;
}

QList<ConversationSummary> applyConversationFilter(const QList<ConversationSummary> &summaries,
                                                    ConversationFilter filter,
                                                    const QString &searchText)
{
    QList<ConversationSummary> kept;
    kept.reserve(summaries.size());

    for (const ConversationSummary &summary : summaries) {
        switch (filter) {
        case ConversationFilter::AllConversations:
            break;
        case ConversationFilter::Inbox:
            // **Not `unread`.** ADR 0008 and T-116: Inbox membership is Done, and unread is
            // paint on the digest line. The old rule was `if (!summary.unread) continue;`, and
            // because opening a wave marked it read, that meant *looking at* a wave took it out
            // of the Inbox — the list you were scanning changed under you as you read it.
            //
            // The two are independent, and the difference is visible rather than academic: a wave
            // filed away and then edited by somebody else is archived *and* unread, and it
            // belongs in All with a bold digest; a wave that is read and never filed is
            // unarchived and not unread, and it belongs in the Inbox because the user has not
            // filed it. Filtering on `unread` got both wrong.
            if (summary.archived)
                continue;
            break;
        case ConversationFilter::CreatedByMe:
            // The creator is not on the summary. §4.1 makes `conversation.create`
            // the event that sets it, so "created by me" needs the source's
            // verdict the same way `unread` does — and this build has exactly one
            // local user, for whom every conversation is created by them. Rather
            // than ship a filter that is true for everything and looks like it
            // discriminates, it is not registered in the pane until the summary
            // carries a creator. See ConversationFilter.h.
            continue;
        }

        if (!searchText.isEmpty()) {
            const bool inTitle = summary.title.contains(searchText, Qt::CaseInsensitive);
            bool inParticipant = false;
            for (const QString &participant : summary.participants) {
                if (participant.contains(searchText, Qt::CaseInsensitive)) {
                    inParticipant = true;
                    break;
                }
            }
            if (!inTitle && !inParticipant)
                continue;
        }

        kept.append(summary);
    }

    return kept;
}

} // namespace Wave
