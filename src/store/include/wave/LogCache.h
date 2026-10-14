// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"
#include "wave/WaveTransport.h"

#include <QObject>
#include <QSet>
#include <QSqlDatabase>
#include <QString>

#include <map>
#include <memory>

namespace Wave
{

/// **This client's copy of the host's log, and the read model folded over it.** T-204.
///
/// ## What changed underneath this class
///
/// At stage 1 the client *was* the host: one process, one `EventStore`, one writer, and the
/// projection was maintained by whoever committed. From stage 2 the server owns the canonical
/// log and this client is a reader of it, which means three things have to be true that were
/// previously true by accident:
///
///   * **The client never appends.** `EventStore::append` assigns `seq`, `recorded_at`,
///     `event_id` and both chain hashes — it is a *host* operation wearing a client's
///     interface. A stage-2 client that kept calling it would be authoring a second history
///     beside the one the server owns. The client door is `EventStore::ingestDelivered`, and
///     this class is the only thing that opens it.
///   * **The read model moves when the host says so.** A projection is a cache over replay, so
///     something has to fold delivered events into it. That something is this class, and it is
///     deliberately *not* a transport: it takes `operationsDelivered` from whichever
///     `WaveTransport` is configured and does not know or care which.
///   * **The client store is a cache, and a cache may be discarded.** `EventStore::open()`
///     recovers from verified history, so a client whose `wave.db` is deleted starts empty and
///     refills. That is only true because the log it refills from is somebody else's.
///
/// ## Why it owns the projections, rather than the transport owning them
///
/// They used to live in `LocalTransport`, and that was true then: the host committed and the
/// host folded, and one object did both. From stage 2 those are different processes, and a
/// transport is a client-shaped interface — it is the thing the model submits through, not the
/// thing the model reads back. A read model reachable only through `WaveTransport` is a read
/// model that no client without a `LocalTransport` can have, which is every client from stage 2
/// on. `LocalTransport` keeps `projectionFor()` and `connection()` as forwards so that a
/// stage-1 caller is unchanged, and it folds through this class rather than around it — which is
/// what makes "one read model per process" a property instead of a hope.
///
/// ## Why it is not a `ConversationSource`
///
/// It answers nothing the GUI asks. There is no wave list here, no digest, no read state and no
/// `§3.1` ceiling: `StoreConversationSource` is above this, and the shell is above that. This
/// class is underneath the read seam and inside the store, which is exactly where a cache that
/// the GUI must not know about belongs (ADR 0007).
///
/// ## What it refuses to do
///
///   * **It will not write conversation state without an event.** Every write here is
///     `ingestDelivered` or `applyAll` over events that already exist. There is no path that
///     updates a projection from user intent, because that would be a second log.
///   * **It will not invent a frontier.** `cacheAdvanced` reports the sequence the *host*
///     committed, and `appliedSeq()` reports what the fold has reached. A cache that reported
///     what it hoped for would let the scrubber reach a state nobody committed.
///   * **It will not hide a refusal.** `ingestRefused` carries the reason `ingestDelivered`
///     gave, and the cache stops being folded for that range. A cache that quietly dropped a
///     range it could not verify would then serve a document whose chain breaks in the middle
///     with nothing on screen to say so.
class LogCache : public QObject
{
    Q_OBJECT

public:
    /// Takes a store it does not own; `store` must outlive this cache.
    explicit LogCache(EventStore &store, QObject *parent = nullptr);
    ~LogCache() override;

    LogCache(const LogCache &) = delete;
    LogCache &operator=(const LogCache &) = delete;

    /// Where this cache reads from, and the only place a transport is named. Nullable, and
    /// null is a real configuration: a stage-1 client's host is in the same process and is fed
    /// through `apply()` by `LocalTransport`, so it has nothing to catch up from.
    ///
    /// Attaching connects `operationsDelivered` to `ingest`, `historyMismatch` to
    /// `historyMismatch`, `membershipAnnounced` to the watch list, and
    /// `connectionStateChanged` to `sourceOnlineChanged`. Coming `Online` does not
    /// itself re-ask: the host sends §9.3's list with the session, including on a
    /// reconnect, and that list is what gets asked. Asking the previous list first
    /// would subscribe to a conversation the actor has since left, and that refusal
    /// takes the whole session offline.
    ///
    /// Replaces any previous transport rather than adding a second subscription.
    void setSource(WaveTransport *transport);

    WaveTransport *source() const { return m_source; }

    /// Asks `source` for everything after what this cache holds, for every conversation it is
    /// watching, and subscribes to them so later appends arrive without being asked for.
    ///
    /// **Idempotent**, and safe to call before the transport is `Online` — in which case it does
    /// nothing. The host's membership announcement is what fills the list for a client that was
    /// not handed an id, and it calls this once the transport can answer.
    ///
    /// §9.1: each request and each subscription quotes the history hash this cache holds at the
    /// point it is asking after, so a divergence is a `historyMismatch` rather than a silent
    /// merge. A cache at `NoSeq` quotes no expectation — it has no past to disagree about.
    void catchUp();

    /// Watches `conversation`: subscribes to it and asks for what this cache is missing.
    ///
    /// An explicit id, for a caller that already has one. A client that does not is told by
    /// `membershipAnnounced` (§9.3), which replaces this list with the conversations the host
    /// says this actor may read. The host's list wins over a guess from the local cache: the
    /// cache can only name conversations it already holds, and subscribing to one the actor
    /// has left is a refusal that drops the session.
    ///
    /// A no-op while offline, and **remembered** until the next membership announcement.
    void watch(const ConversationId &conversation);

    /// The conversations this cache is watching. `catchUp()` walks exactly this, so it is also
    /// the honest answer to "what does this client believe it is in".
    QList<ConversationId> watched() const;

    /// Whether the latest server membership set is known and includes this conversation.
    /// This is the client-side disclosure boundary after revocation; cached log rows alone may
    /// still describe an old membership until the server sends the removal event.
    bool membershipKnown() const { return m_membershipKnown; }
    bool isAuthorized(const ConversationId &conversation) const
    {
        return m_authorized.contains(conversation.value);
    }

    /// The projection for `conversation`, materialising from this cache's own verified history
    /// on first use. Created on demand and owned here.
    ConversationProjection &projectionFor(const ConversationId &conversation);

    /// Creates the smallest UTF-16-safe replacement span on a disposable replay
    /// of the verified cache prefix. Preserved text keeps concurrent edits from
    /// being converted into overlapping whole-body deletes. The live read
    /// projection is never speculatively mutated by a local editor operation.
    DocumentUpdateResult createTextReplacementUpdate(const ConversationId &conversation,
                                                       const BlockId &block,
                                                       Revision expectedRevision,
                                                       const QString &body);

    /// This cache's own connection to the store's file.
    ///
    /// Its own, like the one `LocalTransport` kept: the store does not expose its handle, and a
    /// projection is a cache over the log rather than a second writer to it.
    QSqlDatabase connection() const;

    /// Folds events that are **already in this store** into the read model. The host's own
    /// door's other side: `LocalTransport` commits and then calls this, so a stage-1 client
    /// folds exactly what it committed.
    ///
    /// A SQL failure erases the affected projection so the next read rebuilds it from verified
    /// history rather than serving a state that is half-applied. Durable history is never at
    /// risk here — that is what `ingestDelivered` protects.
    void apply(const ConversationId &conversation, const QList<Event> &events);

    /// The client door: verify what the host sent, store it, and fold it. This is what makes
    /// the local `wave.db` a cache of the host's log rather than a second history.
    ///
    /// Nothing is written unless `EventStore::ingestDelivered` accepts the whole range, and a
    /// range it refuses leaves the read model where it was. Returns the store's own answer, so
    /// a caller can say why rather than guess; `ingestRefused` carries the same reason to
    /// anything listening.
    StoreResult ingest(const ConversationId &conversation, const QList<Event> &events);

    /// The highest sequence this cache has folded, for `conversation`. `NoSeq` for one it has
    /// not seen — which is not an error, it is a cache that has not been caught up.
    Seq appliedSeq(const ConversationId &conversation) const;

    /// The conversations this cache holds any event for.
    QList<ConversationId> conversations() const;

    /// The last thing `ingestDelivered` or a projection write refused, or empty. Empty is not a
    /// diagnosis, so this is only ever set with text.
    QString lastError() const { return m_error; }

Q_SIGNALS:
    /// The read model has moved and anything above it must re-read. Emitted **after** the fold,
    /// not from the transport's signal.
    ///
    /// The ordering is the whole point, and it is why this class exists rather than a source
    /// connecting to `operationsDelivered` itself. Two listeners on one signal run in
    /// connection order, which is not a guarantee anybody can read: a source that re-read on the
    /// transport's signal would sometimes be handed the state *before* the fold it was
    /// invalidated by, and the bug would be intermittent and would look like a rendering
    /// problem. `cacheAdvanced` cannot be delivered early, because the only thing that emits it
    /// has already folded.
    void cacheAdvanced(const Wave::ConversationId &conversation, Wave::Seq toSeq);

    /// The host sent something this cache could not verify, and it wrote nothing. Reported
    /// rather than swallowed: a client that cannot verify its own history has to say so out
    /// loud, or a playback scrub will trust a chain that was never checked.
    void ingestRefused(const Wave::ConversationId &conversation, const QString &reason);

    /// §9.1: this cache's belief about the past and the host's disagree, and the host delivered
    /// nothing. The cache does **not** patch over it. Resynchronising from zero is the caller's
    /// decision — it means discarding a local cache, which is legitimate precisely because a
    /// local `wave.db` is a cache and not the log.
    void historyMismatch(const Wave::ConversationId &conversation,
                         Wave::Seq requestedAfter,
                         const Wave::HistoryHash &expected,
                         const Wave::HistoryHash &served);

    /// The source transport came `Online` (or went away). Not on the seam, because `LogCache`
    /// is not a transport and must not be mistaken for one — but it is the fact a caller wiring
    /// a status line needs.
    void sourceOnlineChanged(bool online);

private:
    void onDelivered(const ConversationId &conversation, Seq fromSeq, Seq toSeq,
                     const QList<Event> &events, const HistoryHash &historyHashAtToSeq);
    void onHistoryMismatch(const ConversationId &conversation, Seq requestedAfter,
                           const HistoryHash &expected, const HistoryHash &served);
    void onConnectionStateChanged(ConnectionState state);
    void onMembership(const QList<ConversationId> &conversations);

    EventStore &m_store;
    QString m_connectionName;
    WaveTransport *m_source = nullptr;
    mutable QString m_error;

    /// One projection per conversation, on this cache's own connection. `std::map` rather than
    /// `QHash` because `QHash` cannot hold `unique_ptr` values — it requires them to be
    /// copyable — and the same reason is written down in `LocalTransport`.
    std::map<QString, std::unique_ptr<ConversationProjection>> m_projections;
    /// The conversations this cache is watching. Replaced by the host's membership
    /// announcement, and grown by `watch()` until the next one. Join order when the
    /// host sent it. A `QList` rather than a set so that order stays the order asked.
    QList<ConversationId> m_watched;
    QSet<QString> m_authorized;
    bool m_membershipKnown = false;
};

} // namespace Wave
