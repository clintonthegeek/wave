// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QList>
#include <QObject>

namespace Wave
{

/// The one thing a federated peer is allowed to learn from this seam in the
/// first distributed release: a conversation id and a version.
///
/// ADR 0002, sub-decision 1. The payload is a *hint*; the receiver then asks its
/// wave service for the events after the version it holds. No content, no
/// titles, no participant lists, no operations, and no persistence or
/// concurrency protocol squeezed into the notice.
///
/// Note what is absent: no "does this conversation exist" flag, no ACL, no
/// permission to read. A notice is not authorisation and must never be treated
/// as a grant — §0 rule 3 is the server's job and only the server's.
class ReplicaNotice
{
public:
    ConversationId conversation;
    /// The sender's high-water mark. Meaningless on its own: it tells the
    /// receiver it is behind, not what it is missing.
    Seq version;

    friend bool operator==(const ReplicaNotice &, const ReplicaNotice &) = default;
};

/// The seam between a conversation and the substrate that carries invalidation
/// notices between providers. ADR 0002.
///
/// It exists from stage 0 with one trivial implementation
/// (`LocalFederationAdapter`), and that is the point: retrofitting the boundary
/// after the transport has leaked into the model is the failure mode ADR 0002
/// exists to prevent.
///
/// ## What may appear behind this interface
///
/// An XMPP stream, a PubSub node, JID resolution, presence, TLS, reconnect and
/// stream management, a Matrix transport if the philosophy ever shifts (T-706
/// requires a new ADR). XMPP supplies identity, discovery, presence,
/// invitations and routing; our own layer supplies everything with meaning
/// (§7.3 above all). No wave is an XMPP MUC, not even internally — that is
/// ADR 0002's third sub-decision and it is not negotiable at this seam either.
///
/// ## What must not
///
///   * **Content, ever.** If a notice needs to carry something to be useful, the
///     receiver is asking the wrong question: it should fetch events. A
///     `FederationAdapter` that can carry content is a transport leak with extra
///     steps, and it will get the authorisation rule wrong at some point.
///   * **Conversation-model code naming a substrate.** Same rule as
///     `WaveTransport`, and the reason both seams exist.
///   * **Membership.** Authorisation is the home provider's job and is enforced
///     by `WaveTransport`'s host side, not here. An adapter that can grant
///     anything is a second, unaudited authorisation path.
///
/// ## The security property this seam must make it hard to break
///
/// The server must never transmit content merely because a client promises not
/// to display it (§0 rule 3, §4.1.1). "Private" implemented as a client-side
/// flag is not an implementation, it is a wish. The object boundary is what
/// enforces it, so this interface is part of that enforcement: what a remote
/// provider can be *told* is bounded by what it can be *sent*, and this is all
/// it can be told.
class FederationAdapter : public QObject
{
    Q_OBJECT

public:
    explicit FederationAdapter(QObject *parent = nullptr);
    ~FederationAdapter() override;

    FederationAdapter(const FederationAdapter &) = delete;
    FederationAdapter &operator=(const FederationAdapter &) = delete;

    /// Whether anything is federated at all. False for a single-provider
    /// installation, which is every stage before 7. Code above this seam is
    /// expected to work without ever asking; this exists for diagnostics and for
    /// stage 7's own tests, not as a feature switch.
    virtual bool isFederating() const = 0;

    /// The authoritative host for a conversation, per §1: exactly one per
    /// conversation at every stage, and never re-hosted. Before stage 7 this is
    /// always the local provider.
    virtual Host homeHost(const ConversationId &conversation) const = 0;

    /// Announces that a conversation has advanced, so a peer can decide whether
    /// it needs to fetch. The adapter may drop, coalesce or rate-limit a notice;
    /// the receiver's recovery is to resynchronise, so a lost notice costs
    /// latency and nothing else.
    ///
    /// Never blocks. Never retries the caller's operation, never authorises it,
    /// and never carries anything but the notice.
    virtual void announce(const ReplicaNotice &notice) = 0;

    /// Hands a notice in from the substrate. The conversation model's only
    /// obligation afterwards is to fetch events past `version` through its
    /// `WaveTransport`; there is no obligation to trust the version, and none to
    /// apply anything.
    virtual void deliverInvalidation(const ReplicaNotice &notice) = 0;

    /// Every conversation this adapter has announced or been told about. For
    /// diagnostics and for stage 5's reconnect sweep; ordering and membership
    /// are not implied.
    virtual QList<ConversationId> knownConversations() const = 0;

    /// The highest version this side has announced or accepted, per conversation.
    /// A hint about what a peer last heard, not an authority on anything (§2.1
    /// keeps committed and applied frontiers apart for exactly this reason).
    virtual Seq announcedVersion(const ConversationId &conversation) const = 0;

Q_SIGNALS:
    /// Emitted by `deliverInvalidation` implementations, so a subscriber can
    /// react without the substrate calling into the conversation model directly.
    /// Carries the notice and nothing else.
    void invalidationReceived(const ReplicaNotice &notice);

    /// The substrate could not deliver a notice. Informational: the receiver's
    /// next reconciliation will notice anyway, so this exists for logs and for
    /// the stage-7 gate, not for recovery logic.
    void announcementFailed(const ReplicaNotice &notice, const QString &reason);
};

} // namespace Wave
