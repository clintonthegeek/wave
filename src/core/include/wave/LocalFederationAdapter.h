// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/FederationAdapter.h"
#include "wave/Types.h"

#include <QHash>
#include <QList>

namespace Wave
{

/// The stages 0–6 `FederationAdapter`: correctly does nothing.
///
/// It exists so the conversation model can hold a `FederationAdapter *` from the
/// first commit and never grow an `#ifdef`, a "remote" flag or a second code
/// path. A conversation has exactly one host and does not leave this process
/// until stage 7 (§1.1, ADR 0002), so there is nothing to federate.
///
/// Every method is a no-op rather than an error: "no peers" is the normal state,
/// not a failure. `deliverInvalidation` deliberately does *not* emit
/// `invalidationReceived` — a local conversation is not an invalidation, and a
/// signal that fires for a replica of itself would teach the model to ignore it.
class LocalFederationAdapter : public FederationAdapter
{
    Q_OBJECT

public:
    explicit LocalFederationAdapter(QObject *parent = nullptr);
    ~LocalFederationAdapter() override;

    bool isFederating() const override;
    Host homeHost(const ConversationId &conversation) const override;
    void announce(const ReplicaNotice &notice) override;
    void deliverInvalidation(const ReplicaNotice &notice) override;
    QList<ConversationId> knownConversations() const override;
    Seq announcedVersion(const ConversationId &conversation) const override;

    /// The provider this process is. Set once at startup from configuration; it
    /// is the `@host` half of every conversation id this client creates (§1.1).
    void setLocalHost(const Host &host);
    Host localHost() const { return m_localHost; }

private:
    Host m_localHost;
};

} // namespace Wave
