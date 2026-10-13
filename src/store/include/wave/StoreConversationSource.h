// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"
#include "wave/LocalStore.h"

#include <QObject>
#include <QSqlDatabase>
#include <QHash>
#include <QString>

namespace Wave
{

class EventStore;
class LogCache;
class WaveTransport;

/// The stage-1 `ConversationSource`: reads the read model out of the event log.
///
/// ## Where this lives and why
///
/// In `wavestore`, not in `waveshell`. That is the whole point of ADR 0007: the
/// shell cannot name a `QSqlDatabase`, and this class is the code that is allowed
/// to. `waveshell` links `Wave::Core` and not `Wave::Store`, so if a pane ever
/// needed this class it would not compile — which is a better diagnostic than a
/// code review catching it.
///
/// ## What it reads and what it believes
///
/// Projections, never raw event decoding. `EventStore::open()` has already
/// recovered them from verified history, and schema §3 says so outright: "UI
/// queries use projections after startup recovery." Reading the log directly would
/// be a second implementation of the reducer, and it would be the one that skips
/// the recovery rules T-008 fixed.
///
/// `unread` is `visible_seq > last_seen_event_seq` (§6) and is computed here, once.
/// The GUI asks; it does not work it out. `visible_seq` is the conversation's
/// high-water mark *for an actor who participates*, and at stage 1 participation
/// is the only filter there is, so it is the mark itself — stage 2's T-206 is where
/// a narrower answer becomes required, and it will narrow *this* method rather than
/// the widget that called it.
///
/// ## The identity is not optional
///
/// `setActor` must be called before `conversations()` means anything, and
/// `actorIsNull()` says so. There is deliberately no default address: a default
/// would be a *lie*, because read state is keyed by actor and a fabricated address
/// would silently produce an empty inbox rather than an obvious failure. This is
/// the same reasoning as `SortKey` having no public constructor.
///
/// ## It reads a `LogCache` and listens to a `WaveTransport`, and T-204 is why
///
/// It used to take a `LocalTransport *` and use it for both: where the projection tables
/// live, and which signals invalidate the list. Naming a transport here was already the
/// leak `WaveTransport.h` warns about — "no `LocalTransport` in a header that a widget
/// includes" was patched at the *seam* while this read side went on naming one — and from
/// stage 2 it is not merely a leak but a defect: the client's read model is a `LogCache`
/// filled by whatever the host delivered, and there is no `LocalTransport` in a stage-2 client
/// at all.
///
/// So the two jobs are separated into the two types that can honestly do them. `cache` is
/// where the read model is; `transport` is the seam whose signals say something changed. They
/// are separate arguments because they are genuinely different, and a client that can read but
/// not write is a real configuration.
///
/// **The invalidation comes from `LogCache::cacheAdvanced`, not from `operationsDelivered`.**
/// That is not a preference. Both are listeners on one signal, and two listeners run in
/// connection order — so a source that re-read on `operationsDelivered` would sometimes be
/// handed the read model *before* the fold that invalidated it, intermittently, and the
/// symptom would look like a rendering fault. `cacheAdvanced` cannot be emitted early because
/// the only thing that emits it has already folded.
class StoreConversationSource : public ConversationSource
{
    Q_OBJECT

public:
    /// Takes what it does not own; all three must outlive this source.
    ///
    /// `cache` may be null, in which case the source reads committed history only and reports
    /// `describe()` accordingly — a read-only shell is a legitimate configuration. `transport`
    /// may also be null, and then no delivery signal reaches the source at all: a source that
    /// never hears about a change must not pretend it did.
    StoreConversationSource(EventStore &store,
                            LogCache *cache,
                            WaveTransport *transport,
                            LocalStore &local,
                            QObject *parent = nullptr);
    ~StoreConversationSource() override;

    /// Who this source reads as. Must be set; see the header.
    void setActor(const Actor &actor);
    const Actor &actor() const { return m_actor; }

    /// True when no actor has been set, i.e. every `conversations()` call would
    /// return nothing for want of a key. Named because "why is my wave list empty"
    /// is the first question T-102 raises and it deserves an answer the caller can
    /// read.
    bool actorIsNull() const { return m_actor.isNull(); }

    /// §6: records that this actor has seen `conversation` up to its current
    /// high-water mark, and emits the change so the list re-reads.
    ///
    /// Advancing to the high-water mark rather than taking a `seq` is deliberate:
    /// the caller's intent is "I have read this conversation", and how far it has
    /// got is `visible_seq`'s business. A caller that passed a cursor instead would
    /// be able to mark a conversation read without having read it.
    ///
    /// Returns false with `lastError()` set on a SQL failure. The read state is
    /// local and disposable, so a failure here is reported and not fatal.
    bool markConversationRead(const ConversationId &conversation);

    QList<ConversationSummary> conversations() const override;
    std::optional<ConversationView> conversation(const ConversationId &id) const override;
    std::optional<int> pendingOperationCount() const override;

    /// §9.2: the view folded from the events this actor may see with `seq <= upTo`.
    ///
    /// The cut happens here, in `wavestore`, because that is where the events are — and handing
    /// the shell a store pointer to do it is ADR 0007's exact failure, which is how T-109 was
    /// cancelled in the first place.
    ///
    /// Folded with a **throwaway** `ConversationProjection`: one that holds no connection and
    /// materialises nothing, so "playback MUST NOT mutate the live projection" (§9.2) is a
    /// property of construction rather than a flag somebody has to remember to set. The live
    /// projection is untouched and the head is still served from it.
    ///
    /// `upTo` past `visible_seq` yields the head, not a disclosure.
    std::optional<ConversationView> conversation(const ConversationId &id, Seq upTo) const override;
    std::optional<SemanticEventResult> nextSemanticEvent(
        const ConversationId &id, Seq after, SemanticEventKind kind) const override;

    /// `ConversationSource::markRead`, advancing §6's cursor to the conversation's
    /// current high-water mark. A SQL failure returns false and leaves the stored
    /// cursor untouched.
    bool markRead(const ConversationId &conversation) override;

    /// `ConversationSource::markDone`: §2's `archived` flag set **and** the cursor advanced to
    /// the conversation's visible high-water mark, in one transaction.
    ///
    /// The same guard as `markConversationRead` — §3.1 first, and "not visible" is `true` rather
    /// than a failure so this stays the one answer everywhere on the interface. The difference
    /// is that this writes a *statement the user made*, so manufacturing one for a conversation
    /// this client was never sent would be worse than the missing cursor would have been.
    ///
    /// A SQL failure returns false and leaves both stored values untouched.
    bool markDone(const ConversationId &conversation) override;

    QString describe() const override;

    /// The last SQL or diagnostic failure, or empty. Empty is not a diagnosis, so
    /// this is only ever set with text.
    QString lastError() const { return m_error; }

Q_SIGNALS:
    /// `markConversationRead` or `markDone` changed read state, so the list's unread
    /// column and its Inbox membership changed. Emitted in addition to
    /// `conversationsChanged`, never instead of it: both are visible in the wave list,
    /// and the list has to re-read them.
    void readStateChanged(const Wave::ConversationId &conversation);

private:
    /// §6's high-water mark for `actor` in `conversation`, or nothing when the
    /// actor is not a current member. Nothing is the answer §3.1 requires for a
    /// non-participant, and it is what keeps a conversation out of the list entirely
    /// rather than present and greyed.
    std::optional<Seq> visibleSeqFor(const ConversationId &conversation) const;

    /// Fills each row's digest: the newest event in each conversation, bounded by what this
    /// actor may see in *that* conversation.
    ///
    /// Out of line and named because it is the one piece of `conversations()` that has a rule
    /// rather than a query: the bound is per conversation, it comes from `visibleSeqFor`, and
    /// a version that applied one conversation's ceiling to another would describe events this
    /// actor has no right to read. §7.3 is why it is here rather than in the list model.
    void fillDigests(const QSqlDatabase &db, QList<ConversationSummary> &rows) const;

    EventStore &m_store;
    LogCache *m_cache;
    WaveTransport *m_transport;
    LocalStore &m_local;
    Actor m_actor;
    mutable QString m_error;
    mutable QHash<QString, QPair<Seq, QList<QPair<Seq, SemanticEventKind>>>> m_semanticIndex;
};

} // namespace Wave
