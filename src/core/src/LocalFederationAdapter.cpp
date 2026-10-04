// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/LocalFederationAdapter.h"

namespace Wave
{

LocalFederationAdapter::LocalFederationAdapter(QObject *parent)
    : FederationAdapter(parent)
{
}

LocalFederationAdapter::~LocalFederationAdapter() = default;

bool LocalFederationAdapter::isFederating() const
{
    return false;
}

Host LocalFederationAdapter::homeHost(const ConversationId &conversation) const
{
    Q_UNUSED(conversation)
    // §1: exactly one authoritative host per conversation at every stage. Before
    // stage 7 it is always this process's own provider, and it is already
    // encoded in every conversation id's `@host` suffix.
    return m_localHost;
}

void LocalFederationAdapter::announce(const ReplicaNotice &notice)
{
    Q_UNUSED(notice)
    // No peers, so no notice. Not an error and not a queue: a single-provider
    // installation has nothing to tell anybody.
}

void LocalFederationAdapter::deliverInvalidation(const ReplicaNotice &notice)
{
    Q_UNUSED(notice)
    // Deliberately silent. A local conversation is not an invalidation, so this
    // does not emit `invalidationReceived` — a signal that fired for a replica
    // of itself would teach the conversation model to ignore the real ones.
}

QList<ConversationId> LocalFederationAdapter::knownConversations() const
{
    return {};
}

Seq LocalFederationAdapter::announcedVersion(const ConversationId &conversation) const
{
    Q_UNUSED(conversation)
    return NoSeq;
}

void LocalFederationAdapter::setLocalHost(const Host &host)
{
    m_localHost = host;
}

} // namespace Wave
