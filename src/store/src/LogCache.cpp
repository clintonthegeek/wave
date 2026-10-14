// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/LogCache.h"

#include <QLoggingCategory>
#include <QSqlDatabase>

namespace Wave
{

namespace
{
Q_LOGGING_CATEGORY(lcLogCache, "wave.logcache")

bool splitsSurrogatePair(const QString &text, qsizetype boundary)
{
    return boundary > 0 && boundary < text.size()
        && text.at(boundary - 1).isHighSurrogate() && text.at(boundary).isLowSurrogate();
}
}

LogCache::LogCache(EventStore &store, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_connectionName(QStringLiteral("wave.logcache.%1").arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

LogCache::~LogCache()
{
    // Drop the projection cache before closing the connection Qt would otherwise warn about
    // on teardown. Same order `LocalTransport` has always used, for the same reason.
    m_projections.clear();
    if (QSqlDatabase::contains(m_connectionName)) {
        {
            QSqlDatabase db = QSqlDatabase::database(m_connectionName, /*open=*/false);
            if (db.isOpen())
                db.close();
        }
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

void LogCache::setSource(WaveTransport *transport)
{
    if (m_source == transport)
        return;

    if (m_source) {
        disconnect(m_source, nullptr, this, nullptr);
    }
    m_source = transport;
    if (!m_source)
        return;

    // The delivery signal is connected **here** and nowhere else above. See the header on why
    // `cacheAdvanced` exists rather than a source listening to `operationsDelivered` itself.
    connect(m_source, &WaveTransport::operationsDelivered, this, &LogCache::onDelivered);
    connect(m_source, &WaveTransport::historyMismatch, this, &LogCache::onHistoryMismatch);
    connect(m_source, &WaveTransport::membershipAnnounced, this, &LogCache::onMembership);
    // Online is reported and not acted on. The membership frame that arrives with the
    // session is what re-asks, including after a reconnect. Asking here would use the
    // previous list, and a conversation the actor has left refuses the subscribe by
    // taking the session offline.
    connect(m_source, &WaveTransport::connectionStateChanged, this,
            &LogCache::onConnectionStateChanged);
}

QSqlDatabase LogCache::connection() const
{
    // Its own connection to the same file, and the same argument `LocalTransport::connection`
    // makes: §0 rule 1 says the log has one writer, so a cache over it gets a handle of its own
    // rather than borrowing the writer's.
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, /*open=*/false);
    if (!db.isOpen()) {
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
        db.setDatabaseName(m_store.path());
        db.open();
    }
    return db;
}

ConversationProjection &LogCache::projectionFor(const ConversationId &conversation)
{
    auto it = m_projections.find(conversation.value);
    if (it == m_projections.end()) {
        auto projection = std::make_unique<ConversationProjection>(connection(),
                                                                    ProjectionState{},
                                                                    m_store.createDocument(conversation));
        // Materialise from **this cache's own** verified history, never from the host. At stage
        // 2 that history arrived over a socket and was written through `ingestDelivered`; at
        // stage 1 it was committed locally. The rebuild does not care, which is the point: it
        // reads the log and the log is the only thing it is allowed to trust.
        projection->rebuild(m_store, conversation);
        it = m_projections.emplace(conversation.value, std::move(projection)).first;
    } else if (!it->second->lastError().isEmpty()) {
        // A failed cache rebuild is retryable once the underlying SQL failure clears, and
        // retaining an unusable cache forever would be worse than rebuilding: the second copy
        // is derived, so nothing is lost by throwing it away.
        it->second->rebuild(m_store, conversation);
    }
    return *it->second;
}

DocumentUpdateResult LogCache::createTextReplacementUpdate(const ConversationId &conversation,
                                                            const BlockId &block,
                                                            Revision expectedRevision,
                                                            const QString &body)
{
    ConversationProjection trial(connection(), ProjectionState{}, m_store.createDocument(conversation));
    if (!trial.rebuild(m_store, conversation))
        return {DocumentUpdateStatus::Rejected, {}, trial.lastError()};
    const auto it = trial.state().blocks.constFind(block.value);
    if (it == trial.state().blocks.cend())
        return {DocumentUpdateStatus::BlockMissing, {}, QStringLiteral("block is not present")};
    if (it->revision != expectedRevision)
        return {DocumentUpdateStatus::Rejected, {}, QStringLiteral("stale block revision")};
    const QString &before = it->body;
    qsizetype prefix = 0;
    while (prefix < before.size() && prefix < body.size()
           && before.at(prefix) == body.at(prefix))
        ++prefix;
    while (prefix > 0
           && (splitsSurrogatePair(before, prefix) || splitsSurrogatePair(body, prefix)))
        --prefix;

    qsizetype suffix = 0;
    while (prefix + suffix < before.size() && prefix + suffix < body.size()
           && before.at(before.size() - suffix - 1) == body.at(body.size() - suffix - 1))
        ++suffix;
    while (suffix > 0
           && (splitsSurrogatePair(before, before.size() - suffix)
               || splitsSurrogatePair(body, body.size() - suffix)))
        --suffix;

    const QString inserted = body.mid(prefix, body.size() - prefix - suffix);
    return trial.document().createTextUpdate(block, prefix,
                                              before.size() - prefix - suffix, inserted);
}

void LogCache::catchUp()
{
    if (!m_source || m_source->isOffline())
        return;

    for (const ConversationId &conversation : m_watched) {
        // §9.1: quote the hash this cache holds at the point it is asking after, so a host whose
        // past disagrees with ours is told rather than merged with. A cache at `NoSeq` has no
        // past to disagree about, so it asks without an expectation — the server then has
        // nothing to check and simply answers from the start.
        const Seq held = m_store.committedSeq(conversation);
        HistoryExpectation expectation;
        if (held.value > 0) {
            if (const auto hash = m_store.historyHashAt(conversation, held)) {
                expectation = HistoryExpectation::verifyAgainst(*hash);
            }
        }

        m_source->requestOperations(conversation, held, expectation);
        // The same quote on the subscription. A subscribe that named only the id would
        // backfill the whole log, and a forked cache would download it and discard it.
        // A request answers for the past; only a subscription makes the next append arrive.
        m_source->subscribe(conversation, held, expectation);
    }
}

void LogCache::watch(const ConversationId &conversation)
{
    // Idempotent, as the seam requires of `subscribe` and as this cache requires of itself: a
    // second watch must not produce a second delivery stream or a second request.
    if (!m_watched.contains(conversation))
        m_watched.append(conversation);

    if (!m_source || m_source->isOffline()) {
        // Remembered, not attempted. Both asks are no-ops while the transport is offline.
        // The next membership announcement replaces this list and asks; a caller that
        // already named an id and is online asks now.
        return;
    }

    catchUp();
}

QList<ConversationId> LogCache::watched() const
{
    return m_watched;
}

void LogCache::apply(const ConversationId &conversation, const QList<Event> &events)
{
    if (events.isEmpty())
        return;

    ConversationProjection &projection = projectionFor(conversation);
    QList<Event> notYetFolded;
    notYetFolded.reserve(events.size());
    for (const Event &event : events) {
        // A read can lazily materialise this projection after EventStore has
        // already accepted a delivery. `projectionFor` then replays that event
        // from the verified log; folding the same delivery again would attempt
        // to create its blocks twice. Only apply the suffix not covered by the
        // projection frontier. EventStore already verified every byte/hash.
        if (event.seq > projection.appliedSeq())
            notYetFolded.append(event);
    }
    if (notYetFolded.isEmpty()) {
        m_error.clear();
        return;
    }
    projection.applyAll(notYetFolded);
    if (!projection.lastError().isEmpty()) {
        // The diagnosis is copied out **before** the projection is destroyed. Reading
        // `lastError()` after the erase is a read of freed memory — and it did exactly that:
        // `tst_foundation::committedWriteSurvivesProjectionFailure` injected a projection SQL
        // failure, the erase ran, and the next line segfaulted dereferencing a `QString` whose
        // `QArrayData` had already been released. Same shape as ONBOARDING's "never range-for
        // over an accessor that returns by value": a reference that dies before the statement
        // that uses it is finished.
        const QString why = projection.lastError();
        // History is already committed and, from stage 2, already *verified*: what failed is the
        // disposable part. Acknowledge, throw the cache away and let the next read rebuild it
        // from verified history. Never ask the user to undo a durable edit.
        qCWarning(lcLogCache) << "projection update failed for" << conversation.value << why;
        m_projections.erase(conversation.value);
        m_error = why;
        return;
    }
    m_error.clear();
}

StoreResult LogCache::ingest(const ConversationId &conversation, const QList<Event> &events)
{
    if (events.isEmpty()) {
        // Not `Applied` and not a silent success. "Applied at seq 0" would be a claim about a
        // frontier that does not exist, and a caller that handed this an empty delivery has a
        // bug somewhere upstream — so it is reported as one rather than swallowed.
        m_error = QStringLiteral("nothing to ingest for %1: the delivery carried no events")
                      .arg(conversation.value);
        return Failed{m_error, false};
    }

    // The client door first. It verifies `event_id`, contiguity, `prev_hash` and `history_hash`
    // against these bytes, and writes nothing unless all of it holds — so a host that sent an
    // inconsistent log cannot leave half of one in this cache.
    const StoreResult result = m_store.ingestDelivered(events);
    if (const auto *failure = std::get_if<Failed>(&result)) {
        m_error = failure->reason;
        qCWarning(lcLogCache) << "refused delivered events for" << conversation.value << failure->reason;
        Q_EMIT ingestRefused(conversation, failure->reason);
        return result;
    }

    m_error.clear();
    apply(conversation, events);
    Q_EMIT cacheAdvanced(conversation, events.last().seq);
    return result;
}

Seq LogCache::appliedSeq(const ConversationId &conversation) const
{
    const auto it = m_projections.find(conversation.value);
    return it == m_projections.end() ? NoSeq : it->second->appliedSeq();
}

QList<ConversationId> LogCache::conversations() const
{
    QList<ConversationId> ids;
    const QList<ConversationId> held = m_store.conversations();
    ids.reserve(held.size());
    for (const ConversationId &id : held)
        ids.append(id);
    return ids;
}

void LogCache::onDelivered(const ConversationId &conversation, Seq fromSeq, Seq toSeq,
                           const QList<Event> &events, const HistoryHash &historyHashAtToSeq)
{
    Q_UNUSED(fromSeq)
    Q_UNUSED(toSeq)
    Q_UNUSED(historyHashAtToSeq)

    // An empty delivery is the transport saying "nothing new", and §9.2's scrubber polls for
    // exactly that. It is not a change, so it invalidates nothing: a cache that emitted
    // `cacheAdvanced` for an empty range would make every poll rebuild the whole wave list.
    if (events.isEmpty())
        return;

    ingest(conversation, events);
}

void LogCache::onHistoryMismatch(const ConversationId &conversation, Seq requestedAfter,
                                 const HistoryHash &expected, const HistoryHash &served)
{
    // Nothing is written and nothing is patched. The cache's belief and the host's disagree, so
    // whatever this cache holds past `requestedAfter` is not what the host holds — and a
    // document folded from two histories is a fork, not a merge. Resynchronising from zero is
    // legitimate here precisely because this file is a cache.
    m_error = QStringLiteral("history for %1 diverges at seq %2")
                  .arg(conversation.value)
                  .arg(requestedAfter.value);
    Q_EMIT historyMismatch(conversation, requestedAfter, expected, served);
}

void LogCache::onConnectionStateChanged(ConnectionState state)
{
    const bool online = state == ConnectionState::Online;
    Q_EMIT sourceOnlineChanged(online);
}

void LogCache::onMembership(const QList<ConversationId> &conversations)
{
    // The host's list replaces ours. Keeping a conversation it omitted would subscribe
    // to something this actor may not read, and that refusal drops the session.
    m_membershipKnown = true;
    m_authorized.clear();
    for (const ConversationId &conversation : conversations)
        m_authorized.insert(conversation.value);
    m_watched = conversations;
    catchUp();
}

} // namespace Wave
