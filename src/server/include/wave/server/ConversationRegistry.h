// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/EventStore.h"
#include "wave/Refusal.h"
#include "wave/Types.h"

#include <QList>
#include <QString>

#include <optional>

namespace Wave::Server
{

/// What the server needs to know about a conversation it hosts.
///
/// Deliberately *not* a record with a title and a participant list: every one of those
/// facts is in the log, and a copy here is a second thing that can disagree with it.
struct HostedConversation
{
    ConversationId id;
    /// The last `seq` this server has committed for it. `NoSeq` when the create event
    /// is somehow absent, which the log's own consistency checks should prevent.
    Seq committed = NoSeq;
};

/// The conversations this server holds.
///
/// ## Why there is no table behind this
///
/// `EventStore::conversations()` already answers "which conversations exist", by reading the
/// log. A registry table would be a second source of truth for that question, and the failure
/// mode is not a stale row — it is a conversation that *exists for the server and not for
/// anyone else*, which is the shape of an authorisation bug. The registry can only be added
/// to by an event in the log.
///
/// The one thing that genuinely is server-side and is **not** here is `visible_seq`: it is
/// per-actor and belongs to the ACL, which is T-206's task, not this one's. Adding it to a
/// table called "registry" would be the beginning of the thing this class refuses to be.
class ConversationRegistry
{
public:
    explicit ConversationRegistry(const EventStore &store);

    /// Every conversation in the log, in `conversation_id` order — the order
    /// `EventStore::conversations()` returns, which is `ORDER BY` rather than hash order.
    /// Qt randomises `qHash`'s seed per process, so anything else reshuffles per launch.
    QList<HostedConversation> all() const;

    /// One conversation, or nothing when the log has no `conversation.create` for it.
    ///
    /// The negative is the interesting answer and it is answered the same way for a wave
    /// that never existed and one this server cannot see: nothing. A caller must not be
    /// able to tell those apart, and §3.1 is not implemented yet (T-206), so pretending
    /// otherwise here would be a claim the class cannot keep.
    std::optional<HostedConversation> find(const ConversationId &id) const;

    bool hosts(const ConversationId &id) const;

private:
    const EventStore &m_store;
};

} // namespace Wave::Server