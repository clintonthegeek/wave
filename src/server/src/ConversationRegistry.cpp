// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/ConversationRegistry.h"

namespace Wave::Server
{

ConversationRegistry::ConversationRegistry(const EventStore &store)
    : m_store(store)
{
}

QList<HostedConversation> ConversationRegistry::all() const
{
    QList<HostedConversation> hosted;
    const QList<ConversationId> ids = m_store.conversations();
    hosted.reserve(ids.size());
    for (const ConversationId &id : ids) {
        hosted.append(HostedConversation{id, m_store.lastSeq(id)});
    }
    return hosted;
}

std::optional<HostedConversation> ConversationRegistry::find(const ConversationId &id) const
{
    // Membership tested through `conversations()` rather than by asking whether a
    // `conversation.create` event parses: the list is what the log says it holds, and
    // asking the log a second question risks the two disagreeing — which is the exact
    // fault this class exists to make impossible.
    const QList<ConversationId> ids = m_store.conversations();
    if (!ids.contains(id))
        return std::nullopt;
    return HostedConversation{id, m_store.lastSeq(id)};
}

bool ConversationRegistry::hosts(const ConversationId &id) const
{
    return find(id).has_value();
}

} // namespace Wave::Server