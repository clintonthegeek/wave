// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/EventStore.h"

#include "wave/Schema.h"
#include "wave/ConversationProjection.h"
#include "wave/Document.h"
#include <QDataStream>
#include <QIODevice>

#include <QDateTime>
#include <QSqlError>
#include <QSqlQuery>
#include <QtEndian>

#include <atomic>
#include <stdexcept>
#include <algorithm>
#include <limits>

namespace Wave
{

namespace
{

QByteArray counterBytes(std::uint64_t value)
{
    QByteArray bytes(8, '\0');
    qToBigEndian<quint64>(value, reinterpret_cast<uchar *>(bytes.data()));
    return bytes;
}

std::uint64_t counterValue(const QByteArray &bytes)
{
    return bytes.size() == 8
        ? qFromBigEndian<quint64>(reinterpret_cast<const uchar *>(bytes.constData()))
        : std::numeric_limits<std::uint64_t>::max();
}

QByteArray encodeOutcomes(const QList<OperationOutcome> &outcomes)
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << quint32(1) << quint32(outcomes.size());
    for (const auto &outcome : outcomes) {
        stream << quint8(outcome.index());
        if (const auto *applied = std::get_if<Applied>(&outcome)) {
            stream << qint64(applied->seq.value);
        } else if (const auto *rejected = std::get_if<Rejected>(&outcome)) {
            stream << quint8(rejected->reason) << rejected->detail;
        } else if (const auto *failed = std::get_if<Failed>(&outcome)) {
            stream << failed->reason << failed->retryMeaningful;
        }
    }
    return bytes;
}

QList<OperationOutcome> decodeOutcomes(const QByteArray &bytes)
{
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_0);
    quint32 version = 0, count = 0;
    stream >> version >> count;
    QList<OperationOutcome> outcomes;
    if (version != 1 || count > quint32(bytes.size())) {
        return {Failed{QStringLiteral("invalid retained batch results"), false}};
    }
    for (quint32 i = 0; i < count; ++i) {
        quint8 kind = 255;
        stream >> kind;
        if (kind == 0) {
            qint64 seq = 0;
            stream >> seq;
            outcomes.append(Applied{Seq{seq}});
        } else if (kind == 1) {
            quint8 reason = 255;
            QString detail;
            stream >> reason >> detail;
            if (reason > quint8(Rejected::Reason::NotAMember)) {
                return {Failed{QStringLiteral("invalid retained rejection"), false}};
            }
            outcomes.append(Rejected{Rejected::Reason(reason), detail});
        } else if (kind == 2) {
            outcomes.append(Refusal::instance());
        } else if (kind == 3) {
            QString reason;
            bool retry = false;
            stream >> reason >> retry;
            outcomes.append(Failed{reason, retry});
        } else {
            return {Failed{QStringLiteral("invalid retained outcome tag"), false}};
        }
    }
    if (stream.status() != QDataStream::Ok || !stream.atEnd()) {
        return {Failed{QStringLiteral("truncated or trailing retained results"), false}};
    }
    return outcomes;
}

QString uniqueConnectionName()
{
    // SQLite connections are a process-global namespace in Qt, and a test suite
    // opens several stores at once. A name collision here would silently point
    // two stores at one database, which is precisely the "two event logs" bug the
    // design exists to prevent.
    static std::atomic_uint counter{0};
    return QStringLiteral("wave-store-%1").arg(counter.fetch_add(1));
}

} // namespace

EventStore::EventStore(QString databasePath)
    : m_path(std::move(databasePath))
    , m_connectionName(uniqueConnectionName())
{
}

void EventStore::setDocumentFactory(DocumentFactory factory)
{
    if (m_open)
        throw std::logic_error("Document factory must be set before EventStore::open");
    m_documentFactory = std::move(factory);
}

void EventStore::setHostDocumentFactory(DocumentFactory factory)
{
    if (m_open)
        throw std::logic_error("Host Document factory must be set before EventStore::open");
    m_hostDocumentFactory = std::move(factory);
}

std::unique_ptr<Document> EventStore::createDocument(const ConversationId &conversation) const
{
    if (!m_documentFactory)
        return {};
    auto document = m_documentFactory(conversation);
    if (!document)
        throw std::logic_error("configured Document factory returned no implementation");
    return document;
}

std::unique_ptr<Document> EventStore::createHostDocument(const ConversationId &conversation) const
{
    return m_hostDocumentFactory ? m_hostDocumentFactory(conversation) : createDocument(conversation);
}

bool EventStore::documentProducerClaimAllowed(const ConversationId &conversation,
                                             const BlockId &block,
                                             std::uint64_t epoch,
                                             const Actor &principal,
                                             const QByteArray &update) const
{
    if (!m_open || conversation.isNull() || block.isNull() || epoch == 0 || principal.isNull())
        return false;
    if (update.isEmpty()) return true; // typed format mutations carry no CRDT producer claim
    auto document = createDocument(conversation);
    const auto identity = document->producerIdentity(update);
    if (!identity || identity->actorId.size() != 16 || identity->counter == 0
        || identity->counter == std::numeric_limits<std::uint64_t>::max())
        return false;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("SELECT source, principal, conversation_id, block_id, document_epoch, last_counter "
                                 "FROM document_producer WHERE actor_id = ?"));
    query.addBindValue(identity->actorId);
    if (!query.exec())
        return false;
    if (!query.next())
        return true;
    return query.value(0).toString() == QStringLiteral("device")
        && query.value(1).toString() == principal.address
        && query.value(2).toString() == conversation.value
        && query.value(3).toString() == block.value
        && query.value(4).toULongLong() == epoch
        && identity->counter > counterValue(query.value(5).toByteArray());
}

bool EventStore::hasRetainedAnchorPin(const ConversationId &conversation, const ThreadId &thread) const
{
    if (!m_open || conversation.isNull() || thread.isNull())
        return false;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("SELECT 1 FROM anchor_pin WHERE conversation_id = ? AND thread_id = ?"));
    query.addBindValue(conversation.value);
    query.addBindValue(thread.value);
    return query.exec() && query.next();
}

bool EventStore::recordAnchorPin(QSqlDatabase &db, const Event &event, QString *failure) const
{
    const auto *delta = std::get_if<ApplyDelta>(&event.operation);
    if (!delta || !delta->reply || delta->reply->action != ReplyMutationAction::Create)
        return true;
    const ThreadId thread = ProjectionState::threadIdFor(std::nullopt, delta->block);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT INTO anchor_pin "
        "(conversation_id, thread_id, block_id, document_epoch, position, created_seq, event_id) "
        "VALUES (?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(event.conversation.value);
    query.addBindValue(thread.value);
    query.addBindValue(delta->block.value);
    query.addBindValue(static_cast<qulonglong>(delta->documentEpoch));
    query.addBindValue(QString::fromLatin1(delta->reply->anchorPosition.token()));
    query.addBindValue(static_cast<qlonglong>(event.seq.value));
    query.addBindValue(event.id.value);
    if (!query.exec()) {
        if (failure) *failure = query.lastError().text();
        return false;
    }
    return true;
}

bool EventStore::rebuildAnchorPins()
{
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction()) return false;
    QSqlQuery clear(db);
    if (!clear.exec(QStringLiteral("DELETE FROM anchor_pin"))) {
        db.rollback();
        return false;
    }
    for (const ConversationId &conversation : conversations()) {
        for (const Event &event : eventsAfter(conversation, NoSeq)) {
            QString failure;
            if (!recordAnchorPin(db, event, &failure)) {
                db.rollback();
                return false;
            }
        }
    }
    return db.commit();
}

bool EventStore::recordDocumentProducerClaim(QSqlDatabase &db, const Event &event, QString *failure) const
{
    const QByteArray *update = nullptr;
    BlockId block;
    std::uint64_t epoch = 1;
    QString source;
    QString principal;
    if (const auto *delta = std::get_if<ApplyDelta>(&event.operation)) {
        if (delta->update.isEmpty()) return true;
        update = &delta->update;
        block = delta->block;
        epoch = delta->documentEpoch;
        source = QStringLiteral("device");
        principal = event.actor.address;
    } else if (const auto *replacement = std::get_if<ReplaceBody>(&event.operation);
               replacement && replacement->documentUpdate) {
        update = &*replacement->documentUpdate;
        block = replacement->block;
        source = QStringLiteral("server");
        principal = QStringLiteral("@server");
    } else {
        return true;
    }
    auto document = createDocument(event.conversation);
    const auto identity = document->producerIdentity(*update);
    if (!identity || identity->actorId.size() != 16 || identity->counter == 0
        || identity->counter == std::numeric_limits<std::uint64_t>::max()) {
        if (failure) *failure = QStringLiteral("delta has no valid producer identity");
        return false;
    }

    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT source, principal, conversation_id, block_id, document_epoch, last_counter "
                                 "FROM document_producer WHERE actor_id = ?"));
    query.addBindValue(identity->actorId);
    if (!query.exec()) {
        if (failure) *failure = query.lastError().text();
        return false;
    }
    const bool exists = query.next();
    if (exists) {
        const bool bindingMatches = query.value(0).toString() == source
            && query.value(1).toString() == principal
            && query.value(2).toString() == event.conversation.value
            && query.value(3).toString() == block.value
            && query.value(4).toULongLong() == epoch;
        if (!bindingMatches || identity->counter <= counterValue(query.value(5).toByteArray())) {
            if (failure) *failure = QStringLiteral("document producer binding conflict");
            return false;
        }
        query.prepare(QStringLiteral("UPDATE document_producer SET last_counter = ? WHERE actor_id = ?"));
        query.addBindValue(counterBytes(identity->counter));
        query.addBindValue(identity->actorId);
    } else {
        query.prepare(QStringLiteral("INSERT INTO document_producer "
                                     "(actor_id, source, principal, conversation_id, block_id, document_epoch, last_counter) "
                                     "VALUES (?, ?, ?, ?, ?, ?, ?)"));
        query.addBindValue(identity->actorId);
        query.addBindValue(source);
        query.addBindValue(principal);
        query.addBindValue(event.conversation.value);
        query.addBindValue(block.value);
        query.addBindValue(static_cast<qulonglong>(epoch));
        query.addBindValue(counterBytes(identity->counter));
    }
    if (!query.exec()) {
        if (failure) *failure = query.lastError().text();
        return false;
    }
    return true;
}

bool EventStore::rebuildDocumentProducerClaims()
{
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction())
        return false;
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("DELETE FROM document_producer"))) {
        db.rollback();
        return false;
    }
    for (const ConversationId &conversation : conversations()) {
        for (const Event &event : eventsAfter(conversation, NoSeq)) {
            QString failure;
            if (!recordDocumentProducerClaim(db, event, &failure)) {
                db.rollback();
                return false;
            }
        }
    }
    return db.commit();
}

EventStore::~EventStore()
{
    if (m_open) {
        QSqlDatabase::database(m_connectionName, false).close();
        m_open = false;
    }
    QSqlDatabase::removeDatabase(m_connectionName);
}

bool EventStore::exec(QSqlQuery &query, const QByteArray &sql)
{
    // The splitter lives with the DDL it exists for, so there is one implementation
    // rather than two that can drift.
    return Schema::applyDdl(query, sql);
}

std::optional<Failed> EventStore::open()
{
    if (m_open) {
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setDatabaseName(m_path);
    if (!db.open()) {
        return Failed{QStringLiteral("cannot open %1: %2").arg(m_path, db.lastError().text()), true};
    }

    QSqlQuery query(db);
    // Foreign keys are off by default in SQLite, and the schema's foreign keys —
    // including the deferred one from `event` onto `conversation`, which only
    // means anything if something enforces it — would otherwise be decoration.
    if (!query.exec(QStringLiteral("PRAGMA foreign_keys = ON"))
        || !query.exec(QStringLiteral("PRAGMA busy_timeout = 5000"))) {
        return Failed{QStringLiteral("cannot configure SQLite: %1").arg(query.lastError().text()), true};
    }

    // Version 1 had globally keyed threads and no final batch results. Only
    // disposable projections change; canonical event bytes and receipts survive.
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
        return Failed{QStringLiteral("cannot read schema version: %1").arg(query.lastError().text()), false};
    }
    const int version = query.value(0).toInt();
    if (version > Schema::kWaveDbVersion) {
        query.finish();
        db.close();
        return Failed{QStringLiteral("database schema is newer than this build"), false};
    }
    // Journal mode is persistent database state. Defer it until the schema gate
    // passes so refusal cannot rewrite a database produced by a future reader.
    if (!query.exec(QStringLiteral("PRAGMA journal_mode = WAL"))
        || !query.exec(QStringLiteral("PRAGMA synchronous = FULL"))) {
        return Failed{QStringLiteral("cannot configure SQLite: %1").arg(query.lastError().text()), true};
    }
    if (!db.transaction()) {
        return Failed{db.lastError().text(), true};
    }
    if (version < 2) {
        if (!query.exec(QStringLiteral("DROP VIEW IF EXISTS thread_order"))) {
            db.rollback();
            return Failed{query.lastError().text(), false};
        }
        for (const auto &table : ConversationProjection::projectionTables()) {
            if (!query.exec(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QString::fromUtf8(table)))) {
                db.rollback();
                return Failed{query.lastError().text(), false};
            }
        }
        if (!query.exec(QStringLiteral("PRAGMA table_info(applied_batch)"))) {
            db.rollback();
            return Failed{query.lastError().text(), false};
        }
        bool existingBatchTable = false;
        bool hasResults = false;
        while (query.next()) {
            existingBatchTable = true;
            hasResults |= query.value(1).toString() == QStringLiteral("results");
        }
        if (existingBatchTable && !hasResults) {
            if (!query.exec(QStringLiteral("ALTER TABLE applied_batch ADD COLUMN conversation_id TEXT"))
                || !query.exec(QStringLiteral("ALTER TABLE applied_batch ADD COLUMN content_hash TEXT"))
                || !query.exec(QStringLiteral("ALTER TABLE applied_batch ADD COLUMN results BLOB"))) {
                db.rollback();
                return Failed{query.lastError().text(), false};
            }
        }
    }
    const QByteArray ddl =
        Schema::waveDbDdl() + QByteArrayLiteral("\n") + Schema::threadOrderViewDdl();
    // Not `query.exec(ddl)`: a query object refuses more than one statement at a
    // time, and the schema is a script. `EventStore::exec` splits it.
    if (!exec(query, ddl)) {
        const QString detail = query.lastError().text();
        db.rollback();
        db.close();
        return Failed{QStringLiteral("cannot apply schema to %1: %2").arg(m_path, detail), false};
    }

    if (!query.exec(QStringLiteral("PRAGMA user_version = %1").arg(Schema::kWaveDbVersion))
        || !db.commit()) {
        db.rollback();
        return Failed{QStringLiteral("cannot commit schema upgrade: %1").arg(db.lastError().text()), true};
    }
    m_open = true;
    if (!rebuildDocumentProducerClaims()) {
        m_open = false;
        return Failed{QStringLiteral("cannot rebuild document producer registry"), false};
    }
    if (!rebuildAnchorPins()) {
        m_open = false;
        return Failed{QStringLiteral("cannot rebuild retained anchor pins"), false};
    }
    // Startup recovery is independent of whatever caches survived a crash.
    for (const auto &conversation : conversations()) {
        ConversationProjection projection(db, {}, createDocument(conversation));
        if (!projection.rebuild(*this, conversation)) {
            m_open = false;
            return Failed{QStringLiteral("cannot recover projection: %1").arg(projection.lastError()), false};
        }
    }
    return std::nullopt;
}

bool EventStore::isOpen() const
{
    return m_open;
}

// ---------------------------------------------------------------------------
// Writes
// ---------------------------------------------------------------------------

StoreResult EventStore::ingestDelivered(const QList<Event> &events)
{
    if (!m_open)
        return Failed{QStringLiteral("store is not open"), true};
    // Nothing to ingest is not a failure and is not an `Applied` for some conversation either:
    // there is no frontier to report without one, so the caller gets an empty `Applied` — seq 0,
    // which is `NoSeq`.
    if (events.isEmpty())
        return Applied{NoSeq};

    const ConversationId &conversation = events.first().conversation;
    for (const Event &event : events) {
        if (event.conversation != conversation)
            return Failed{QStringLiteral("ingest batch spans two conversations (%1 and %2), so "
                                         "there is no single frontier to advance")
                              .arg(conversation.value, event.conversation.value),
                          false};
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction())
        return Failed{QStringLiteral("cannot begin: %1").arg(db.lastError().text()), true};

    QSqlQuery query(db);

    // **Every refusal goes through here.** The first version returned `Failed` from six places
    // and rolled back from one, so five of them left the transaction open — and Qt commits an
    // open transaction when the connection goes away, so a *refused* ingest wrote its rows
    // anyway. `ingestRefusesAGapAndWritesNothing` was written before this fix on purpose, and it
    // is the reason this comment exists.
    const auto refuse = [&db](const QString &reason) {
        db.rollback();
        return Failed{reason, false};
    };

    HistoryHash previous = historyHashAt(conversation, lastSeq(conversation))
                               .value_or(Canonical::genesisHash());
    Seq frontier = lastSeq(conversation);

    for (const Event &event : events) {
        // **Already here is success, not failure.** §7.1 makes a repeated delivery the same
        // delivery, and a client that reconnects mid-stream will be sent events it already has.
        // Returning an error here would make a resumed connection look like a corrupt host.
        if (event.seq.value <= frontier.value) {
            const auto stored = eventAt(conversation, event.seq);
            if (stored.has_value() && stored->id == event.id)
                continue;
            return refuse(QStringLiteral("seq %1 is held but holds a different event, so this is "
                                         "a divergent history rather than a repeat")
                              .arg(QString::number(event.seq.value)));
        }

        if (event.seq.value != frontier.value + 1) {
            return refuse(QStringLiteral("event %1 arrives with a gap: the log holds %2")
                              .arg(QString::number(event.seq.value), QString::number(frontier.value)));
        }
        if (!Canonical::isWellFormed(event.conversation)) {
            return refuse(QStringLiteral("conversation_id is not <32 lowercase hex>@<host>"));
        }
        // §1.4's identity row, created here exactly as `append` creates it. Without this the
        // insert trips the foreign key and the whole transaction rolls back — which is the right
        // outcome for the wrong reason, and reads as "ingest is broken" rather than "the cache has
        // no conversation row". The client is not authoring an identity; it is mirroring the one
        // the host already committed.
        if (std::holds_alternative<CreateConversation>(event.operation)
            && !ensureIdentity(query, event)) {
            const QString detail = query.lastError().text();
            db.rollback();
            return refuse(QStringLiteral("cannot record conversation identity for %1: %2")
                              .arg(event.conversation.value, detail));
        }
        // The event's own identity. This is what makes the cache trustworthy: a host cannot hand
        // a client a body it did not commit under the id it claims, and the codec's check on
        // receipt is not the only place that can be enforced.
        if (Canonical::eventId(event) != event.id) {
            return refuse(QStringLiteral("event %1 does not match its own canonical bytes")
                              .arg(QString::number(event.seq.value)));
        }
        if (event.prevHash.bytes() != previous.bytes()) {
            return refuse(QStringLiteral("event %1 does not chain onto the log this store holds")
                              .arg(QString::number(event.seq.value)));
        }
        const HistoryHash chain = Canonical::chainHash(previous, Canonical::eventBytes(event));
        if (chain.bytes() != event.historyHash.bytes()) {
            return refuse(QStringLiteral("event %1 carries a history hash this store cannot "
                                         "reproduce from its own bytes")
                              .arg(QString::number(event.seq.value)));
        }

        // §6: provably immutable after insert. There is no UPDATE anywhere in this path, so a
        // delivered event that disagrees with a stored one is caught by the comparison above
        // rather than overwritten here.
        query.prepare(QStringLiteral(
            "INSERT INTO event (conversation_id, seq, event_id, type, actor, occurred_at,"
            " recorded_at, payload, prev_hash, history_hash, origin_host)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
        query.addBindValue(event.conversation.value);
        query.addBindValue(static_cast<qlonglong>(event.seq.value));
        query.addBindValue(event.id.value);
        query.addBindValue(Canonical::operationTypeId(event.type()));
        query.addBindValue(event.actor.address);
        query.addBindValue(event.occurredAt);
        query.addBindValue(event.recordedAt);
        query.addBindValue(QString::fromUtf8(Canonical::payloadBytes(event.operation)));
        query.addBindValue(event.prevHash.bytes());
        query.addBindValue(event.historyHash.bytes());
        query.addBindValue(event.conversation.hostSuffix());
        if (!query.exec()) {
            const QString detail = query.lastError().text();
            db.rollback();
            return Failed{QStringLiteral("cannot store delivered event %1: %2")
                              .arg(QString::number(event.seq.value), detail),
                          false};
        }

        QString derivedFailure;
        if (!recordDocumentProducerClaim(db, event, &derivedFailure))
            return refuse(QStringLiteral("cannot record delivered document producer claim: %1")
                              .arg(derivedFailure));
        if (!recordAnchorPin(db, event, &derivedFailure))
            return refuse(QStringLiteral("cannot record delivered anchor pin: %1")
                              .arg(derivedFailure));

        previous = event.historyHash;
        frontier = event.seq;
    }

    // A replica is not servable merely because its event bytes landed. Membership,
    // private-object ACLs and rendered state are derived from that same prefix, so
    // rebuild those projections inside the page transaction before publishing its
    // frontier. A failed fold rolls the entire page back.
    ConversationProjection projection(db, {}, createDocument(conversation));
    if (!projection.rebuildInTransaction(*this, conversation))
        return refuse(QStringLiteral("cannot materialise delivered history: %1")
                          .arg(projection.lastError()));

    if (!db.commit()) {
        const QString detail = db.lastError().text();
        db.rollback();
        return Failed{QStringLiteral("cannot commit ingested events: %1").arg(detail), true};
    }

    return Applied{frontier};
}

StoreResult EventStore::append(Event event)
{
    if (!m_open) {
        return Failed{QStringLiteral("store is not open"), true};
    }
    // §7.1 splits malformed from unauthorised: a malformed identifier is a
    // rejection (the actor was entitled, the operation was simply wrong) and the
    // actor is *not* checked for entitlement here — that is HostValidator's job
    // and misreporting it as a rejection here would disclose that the conversation
    // exists to someone who is not in it.
    if (!Canonical::isWellFormed(event.conversation)) {
        return Rejected{Rejected::Reason::MalformedIdentifier,
                        QStringLiteral("conversation_id is not <32 lowercase hex>@<host>")};
    }
    if (!event.actor.isNull() && !Canonical::isWellFormed(event.actor)) {
        return Rejected{Rejected::Reason::MalformedIdentifier,
                        QStringLiteral("actor is not <username>@<host>")};
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction()) {
        return Failed{QStringLiteral("cannot begin: %1").arg(db.lastError().text()), true};
    }

    QSqlQuery query(db);
    const Seq seq = Seq{lastSeq(event.conversation).value + 1};
    event.seq = seq;
    if (event.recordedAt == 0) {
        event.recordedAt = QDateTime::currentMSecsSinceEpoch();
    }
    event.id = Canonical::eventId(event);

    if (std::holds_alternative<CreateConversation>(event.operation)) {
        if (!ensureIdentity(query, event)) {
            const QString detail = query.lastError().text();
            db.rollback();
            return Failed{QStringLiteral("cannot record conversation identity: %1").arg(detail), false};
        }
    }

    // The chain is computed from the row's own canonical bytes rather than from a
    // second rendering of the event, so the hash and the stored bytes cannot
    // disagree even in principle.
    const HistoryHash previous =
        seq.value == 1 ? Canonical::genesisHash()
                       : historyHashAt(event.conversation, Seq{seq.value - 1})
                             .value_or(Canonical::genesisHash());
    const HistoryHash chain = Canonical::chainHash(previous, Canonical::eventBytes(event));

    query.prepare(QStringLiteral(
        "INSERT INTO event (conversation_id, seq, event_id, type, actor, occurred_at, recorded_at,"
        " payload, prev_hash, history_hash, origin_host)"
        " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(event.conversation.value);
    query.addBindValue(static_cast<qlonglong>(seq.value));
    query.addBindValue(event.id.value);
    query.addBindValue(Canonical::operationTypeId(event.type()));
    query.addBindValue(event.actor.address);
    query.addBindValue(event.occurredAt);
    query.addBindValue(event.recordedAt);
    query.addBindValue(QString::fromUtf8(Canonical::payloadBytes(event.operation)));
    query.addBindValue(previous.bytes());
    query.addBindValue(chain.bytes());
    query.addBindValue(event.conversation.hostSuffix());
    if (!query.exec()) {
        const QString detail = query.lastError().text();
        db.rollback();
        // A unique-index violation on event_by_id is not a host error and retrying
        // it will not help: the log already holds these exact bytes. §7.1 makes it
        // a rejection, and it is the constraint that makes idempotency a database
        // decision rather than a check-then-act one.
        if (detail.contains(QStringLiteral("event_by_id"), Qt::CaseInsensitive)
            || detail.contains(QStringLiteral("event_id"), Qt::CaseInsensitive)
            || detail.contains(QStringLiteral("UNIQUE"), Qt::CaseInsensitive)) {
            return Rejected{Rejected::Reason::DuplicateEvent,
                            QStringLiteral("an event with this event_id is already in the log")};
        }
        return Failed{QStringLiteral("cannot append event: %1").arg(detail), true};
    }

    QString pinFailure;
    if (!recordAnchorPin(db, event, &pinFailure)) {
        db.rollback();
        return Failed{QStringLiteral("cannot retain reply marker pin: %1").arg(pinFailure), true};
    }

    QSqlQuery frontier(db);
    // `conversation_state` is a projection table, but `committed_seq` is the one
    // column in it that describes durability rather than derived state, and the
    // schema puts it there. The reducer writes this table's other columns; the two
    // writers touch disjoint columns of one row, which is the same arrangement the
    // schema's own §1.4 note implies.
    frontier.prepare(QStringLiteral(
        "INSERT INTO conversation_state (conversation_id, committed_seq) VALUES (?, ?)"
        " ON CONFLICT(conversation_id) DO UPDATE SET"
        " committed_seq = MAX(committed_seq, excluded.committed_seq)"));
    frontier.addBindValue(event.conversation.value);
    frontier.addBindValue(static_cast<qlonglong>(seq.value));
    if (!frontier.exec()) {
        const QString detail = frontier.lastError().text();
        db.rollback();
        return Failed{QStringLiteral("cannot advance committed_seq: %1").arg(detail), false};
    }

    if (!db.commit()) {
        const QString detail = db.lastError().text();
        db.rollback();
        return Failed{QStringLiteral("cannot commit: %1").arg(detail), true};
    }
    return Applied{seq};
}

BatchAppend EventStore::appendBatch(const QString &batchId,
                                    const Actor &actor,
                                    const QList<Event> &events,
                                    qint64 receivedAt)
{
    BatchAppend result;
    if (!m_open || events.isEmpty()) {
        result.failure = QStringLiteral("store is not open, or the batch is empty");
        return result;
    }
    const ConversationId conversation = events.first().conversation;
    for (const auto &event : events) {
        if (event.conversation != conversation) {
            result.failure = QStringLiteral("a batch may not span conversations (§7.1)");
            return result;
        }
    }

    // §7.1 first, before anything else: a repeated batch_id is success, returns
    // the original result and applies nothing. The store's own uniqueness
    // constraint on applied_batch makes this a database decision rather than a
    // check-then-act one in application logic.
    if (const auto existing = batchRecord(batchId, actor)) {
        // §7.1: a repeated batch_id is SUCCESS. It applies nothing and returns the
        // original answer, which is the whole point of a content-derived batch id.
        result.outcome = BatchOutcome::Repeated;
        if (existing->committed()) {
            for (qsizetype seq = existing->firstSeq.value; seq <= existing->lastSeq.value; ++seq) {
                result.assignments.append(Applied{Seq{seq}});
                if (const auto original = eventAt(conversation, Seq{seq})) {
                    result.committed.append(*original);
                }
            }
            result.firstSeq = existing->firstSeq;
            result.lastSeq = existing->lastSeq;
        } else {
            result.failure = QStringLiteral("batch was recorded as %1, not applied").arg(existing->outcome);
        }
        return result;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction()) {
        result.failure = QStringLiteral("cannot begin a transaction: %1").arg(db.lastError().text());
        return result;
    }

    QSqlQuery query(db);
    const Seq firstSeq = Seq{lastSeq(conversation).value + 1};
    Seq seq = firstSeq;
    for (auto event : events) {
        event.seq = seq;
        if (event.recordedAt == 0) {
            event.recordedAt = receivedAt != 0 ? receivedAt : QDateTime::currentMSecsSinceEpoch();
        }
        event.id = Canonical::eventId(event);

        QString producerFailure;
        if (!recordDocumentProducerClaim(db, event, &producerFailure)) {
            db.rollback();
            result.failure = QStringLiteral("cannot claim document producer: %1").arg(producerFailure);
            return result;
        }

        if (std::holds_alternative<CreateConversation>(event.operation)) {
            if (!ensureIdentity(query, event)) {
                const QString why = query.lastError().text();
                db.rollback();
                result.failure = QStringLiteral("cannot materialise conversation identity: %1").arg(why);
                return result;
            }
        }

        const HistoryHash previous =
            seq.value == 1 ? Canonical::genesisHash()
                           : historyHashAt(conversation, Seq{seq.value - 1})
                                 .value_or(Canonical::genesisHash());
        const HistoryHash chain = Canonical::chainHash(previous, Canonical::eventBytes(event));

        query.prepare(QStringLiteral(
            "INSERT INTO event (conversation_id, seq, event_id, type, actor, occurred_at,"
            " recorded_at, payload, prev_hash, history_hash, origin_host)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
        query.addBindValue(conversation.value);
        query.addBindValue(static_cast<qlonglong>(seq.value));
        query.addBindValue(event.id.value);
        query.addBindValue(Canonical::operationTypeId(event.type()));
        query.addBindValue(event.actor.address);
        query.addBindValue(event.occurredAt);
        query.addBindValue(event.recordedAt);
        query.addBindValue(QString::fromUtf8(Canonical::payloadBytes(event.operation)));
        query.addBindValue(previous.bytes());
        query.addBindValue(chain.bytes());
        query.addBindValue(conversation.hostSuffix());
        if (!query.exec()) {
            const QString why = query.lastError().text();
            db.rollback();
            result.assignments.clear();
            result.committed.clear();
            result.failure =
                QStringLiteral("event insert failed at seq %1 (event_id %2): %3")
                    .arg(seq.value)
                    .arg(event.id.value, why);
            return result;
        }
        QString pinFailure;
        if (!recordAnchorPin(db, event, &pinFailure)) {
            db.rollback();
            result.assignments.clear();
            result.committed.clear();
            result.failure = QStringLiteral("cannot retain reply marker pin: %1").arg(pinFailure);
            return result;
        }
        result.assignments.append(Applied{seq});
        result.committed.append(event);
        seq = Seq{seq.value + 1};
    }

    const Seq lastSeq = Seq{seq.value - 1};
    query.prepare(QStringLiteral(
        "INSERT INTO applied_batch (actor, batch_id, received_at, first_seq, last_seq, outcome, conversation_id, content_hash, results)"
        " VALUES (?, ?, ?, ?, ?, 'applied', ?, ?, ?)"));
    query.addBindValue(actor.address);
    query.addBindValue(batchId);
    query.addBindValue(receivedAt);
    query.addBindValue(static_cast<qlonglong>(firstSeq.value));
    query.addBindValue(static_cast<qlonglong>(lastSeq.value));
    query.addBindValue(conversation.value);
    QList<Operation> operations;
    for (const auto &event : events) {
        operations.append(event.operation);
    }
    query.addBindValue(Canonical::batchContentHash(conversation, operations));
    QList<OperationOutcome> finalOutcomes;
    for (const auto &assignment : result.assignments) {
        finalOutcomes.append(assignment);
    }
    query.addBindValue(encodeOutcomes(finalOutcomes));
    if (!query.exec()) {
        const QString why = query.lastError().text();
        db.rollback();
        result.assignments.clear();
        result.committed.clear();
        result.failure = QStringLiteral("applied_batch insert failed: %1").arg(why);
        return result;
    }

    QSqlQuery frontier(db);
    frontier.prepare(QStringLiteral(
        "INSERT INTO conversation_state (conversation_id, committed_seq) VALUES (?, ?)"
        " ON CONFLICT(conversation_id) DO UPDATE SET"
        " committed_seq = MAX(committed_seq, excluded.committed_seq)"));
    frontier.addBindValue(conversation.value);
    frontier.addBindValue(static_cast<qlonglong>(lastSeq.value));
    const bool frontierWritten = frontier.exec();
    if (!frontierWritten || !db.commit()) {
        const QString why = frontierWritten ? db.lastError().text() : frontier.lastError().text();
        db.rollback();
        result.assignments.clear();
        result.committed.clear();
        result.failure = QStringLiteral("cannot advance the committed frontier: %1").arg(why);
        return result;
    }

    result.outcome = BatchOutcome::Appended;
    result.firstSeq = firstSeq;
    result.lastSeq = lastSeq;
    return result;
}

std::optional<Failed> EventStore::recordBatchOutcome(const OperationBatch &batch,
                                                    const Actor &actor,
                                                    qint64 receivedAt,
                                                    const QList<OperationOutcome> &outcomes)
{
    if (!m_open) {
        return Failed{QStringLiteral("store is not open"), true};
    }
    const bool refused = std::any_of(outcomes.cbegin(), outcomes.cend(), [](const auto &outcome) {
        return std::holds_alternative<Refusal>(outcome);
    });
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "INSERT INTO applied_batch (actor, batch_id, received_at, first_seq, last_seq, outcome, conversation_id, content_hash, results)"
        " VALUES (?, ?, ?, 0, 0, ?, ?, ?, ?) ON CONFLICT(actor, batch_id) DO NOTHING"));
    query.addBindValue(actor.address);
    query.addBindValue(batch.batchId);
    query.addBindValue(receivedAt);
    query.addBindValue(refused ? QStringLiteral("refused") : QStringLiteral("rejected"));
    query.addBindValue(batch.conversation.value);
    query.addBindValue(Canonical::batchContentHash(batch.conversation, batch.operations));
    query.addBindValue(encodeOutcomes(outcomes));
    if (!query.exec()) {
        return Failed{QStringLiteral("cannot retain batch result: %1").arg(query.lastError().text()), true};
    }
    return std::nullopt;
}

std::optional<BatchRecord> EventStore::batchRecord(const QString &batchId, const Actor &actor) const
{
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT batch_id, actor, received_at, first_seq, last_seq, outcome, conversation_id, results, content_hash"
        " FROM applied_batch WHERE actor = ? AND batch_id = ?"));
    query.addBindValue(actor.address);
    query.addBindValue(batchId);
    if (!query.exec() || !query.next()) {
        return std::nullopt;
    }
    BatchRecord record;
    record.batchId = query.value(0).toString();
    record.actor = Actor{query.value(1).toString()};
    record.receivedAt = query.value(2).toLongLong();
    record.firstSeq = Seq{query.value(3).toLongLong()};
    record.lastSeq = Seq{query.value(4).toLongLong()};
    record.outcome = query.value(5).toString();
    record.conversation = ConversationId{query.value(6).toString()};
    record.contentHash = query.value(8).toString();
    if (!query.isNull(7)) {
        record.outcomes = decodeOutcomes(query.value(7).toByteArray());
    } else if (record.committed()) {
        // Version-1 receipts recorded only committed ranges, sufficient to
        // reconstruct the original Applied results without revalidation.
        for (qint64 seq = record.firstSeq.value; seq <= record.lastSeq.value; ++seq) {
            record.outcomes.append(Applied{Seq{seq}});
        }
    } else {
        record.outcomes = {Failed{QStringLiteral("legacy receipt lacks final results; resynchronise"), false}};
    }
    return record;
}

// ---------------------------------------------------------------------------
// Reads
// ---------------------------------------------------------------------------

QList<Event> EventStore::readRange(const ConversationId &conversation, Seq afterSeq, bool inclusive,
                                   std::optional<Seq> throughSeq,
                                   std::optional<int> limit) const
{
    if (limit.has_value() && *limit <= 0)
        return {};
    QList<Event> events;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    // The upper bound goes in the WHERE clause rather than into a loop that drops rows: both
    // comparisons are against `seq` in a query already keyed on `(conversation_id, seq)`, so
    // SQLite can use the index for both ends and the rows it never returns are never
    // materialised. Building the string rather than varying the placeholder keeps the
    // parameter count — and therefore the bind order — a function of the bounds alone.
    QString sql = QStringLiteral(
        "SELECT seq, event_id, type, actor, occurred_at, recorded_at, payload,"
        " prev_hash, history_hash FROM event"
        " WHERE conversation_id = ? AND seq %1 ?")
        .arg(inclusive ? QStringLiteral(">=") : QStringLiteral(">"));
    if (throughSeq.has_value())
        sql += QStringLiteral(" AND seq <= ?");
    sql += QStringLiteral(" ORDER BY seq");
    if (limit.has_value())
        sql += QStringLiteral(" LIMIT ?");
    query.prepare(sql);
    query.addBindValue(conversation.value);
    query.addBindValue(static_cast<qlonglong>(afterSeq.value));
    if (throughSeq.has_value())
        query.addBindValue(static_cast<qlonglong>(throughSeq->value));
    if (limit.has_value())
        query.addBindValue(*limit);
    if (!query.exec()) {
        return events;
    }
    while (query.next()) {
        Event event;
        event.seq = Seq{query.value(0).toLongLong()};
        event.conversation = conversation;
        event.id = EventId{query.value(1).toString()};
        OperationType type = OperationType::CreateConversation;
        if (!Canonical::operationTypeFromId(query.value(2).toString(), &type)) {
            continue;
        }
        const auto payload = Canonical::decodePayload(type, query.value(6).toString().toUtf8());
        if (!payload) {
            // Deliberately dropped rather than replaced with a placeholder. A
            // payload this build cannot decode is one the canonical encoding does
            // not admit, so the event is not part of a log it can reason about —
            // and returning a `block.insert` with an empty body instead would put
            // content in the conversation that nobody ever wrote. `historyBreakpoint`
            // is where this shows up as a failure, which is the honest place.
            continue;
        }
        event.operation = *payload;
        event.actor = Actor{query.value(3).toString()};
        event.occurredAt = query.value(4).toLongLong();
        event.recordedAt = query.value(5).toLongLong();
        const QByteArray prev = query.value(7).toByteArray();
        if (!prev.isEmpty()) {
            event.prevHash = HistoryHash{prev};
        }
        event.historyHash = HistoryHash{query.value(8).toByteArray()};
        events.append(event);
    }
    return events;
}

QList<Event> EventStore::eventsAfter(const ConversationId &conversation, Seq afterSeq) const
{
    return readRange(conversation, afterSeq, false);
}

QList<Event> EventStore::eventsAfterPage(const ConversationId &conversation, Seq afterSeq,
                                         int limit) const
{
    return readRange(conversation, afterSeq, false, std::nullopt, limit);
}

bool EventStore::actorMayRead(const ConversationId &conversation, const Actor &actor) const
{
    // Fail closed on every way this can be unanswered. A query error, a missing row and
    // a member who has left are the same answer on purpose: the socket's refusal must
    // not be able to say which of them happened.
    if (!isOpen() || actor.isNull() || conversation.isNull())
        return false;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT 1 FROM participant\n"
        "WHERE conversation_id = ?1 AND actor = ?2 AND left_seq IS NULL"));
    query.addBindValue(conversation.value);
    query.addBindValue(actor.address);
    if (!query.exec())
        return false;
    return query.next();
}

bool EventStore::actorMayWrite(const ConversationId &conversation, const Actor &actor) const
{
    if (!isOpen() || actor.isNull() || conversation.isNull())
        return false;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT 1 FROM participant\n"
        "WHERE conversation_id = ?1 AND actor = ?2 AND left_seq IS NULL\n"
        "AND role IN ('owner', 'participant')"));
    query.addBindValue(conversation.value);
    query.addBindValue(actor.address);
    return query.exec() && query.next();
}

bool EventStore::conversationReferencesAttachment(const ConversationId &conversation,
                                                 const QString &digest) const
{
    return conversationAttachmentReference(conversation, digest).has_value();
}

std::optional<AttachmentReference> EventStore::conversationAttachmentReference(
    const ConversationId &conversation, const QString &digest) const
{
    if (!isOpen() || conversation.isNull() || digest.isEmpty())
        return std::nullopt;
    const QList<Event> events = eventsAfter(conversation, NoSeq);
    if (events.isEmpty())
        return std::nullopt;

    const auto find = [&digest](const QString &body, BodyFormat format)
        -> std::optional<AttachmentReference> {
        const auto parsed = BlockBody::fromCanonicalBody(format, body);
        if (!parsed)
            return std::nullopt;
        for (const TypedNode &node : parsed->nodes()) {
            if (node.kind == TypedNodeKind::Attachment && node.attachment
                && node.attachment->digest() == digest)
                return node.attachment;
        }
        return std::nullopt;
    };
    for (const Event &event : events) {
        if (const auto *insert = std::get_if<InsertBlock>(&event.operation)) {
            if (const auto reference = find(insert->body, insert->bodyFormat))
                return reference;
        } else if (const auto *replace = std::get_if<ReplaceBody>(&event.operation)) {
            if (const auto reference = find(replace->body, replace->bodyFormat))
                return reference;
        }
    }
    return std::nullopt;
}

std::optional<QSet<QString>> EventStore::referencedAttachmentDigests() const
{
    if (!isOpen())
        return std::nullopt;
    QSet<QString> digests;
    for (const ConversationId &conversation : conversations()) {
        const QList<Event> events = eventsAfter(conversation, NoSeq);
        if (lastSeq(conversation).value > 0 && events.isEmpty())
            return std::nullopt;
        for (const Event &event : events) {
            const QString *body = nullptr;
            BodyFormat format = BodyFormat::textPlain();
            if (const auto *insert = std::get_if<InsertBlock>(&event.operation)) {
                body = &insert->body;
                format = insert->bodyFormat;
            } else if (const auto *replace = std::get_if<ReplaceBody>(&event.operation)) {
                body = &replace->body;
                format = replace->bodyFormat;
            }
            if (body == nullptr)
                continue;
            const auto parsed = BlockBody::fromCanonicalBody(format, *body);
            if (!parsed)
                return std::nullopt;
            for (const TypedNode &node : parsed->nodes()) {
                if (node.kind == TypedNodeKind::Attachment && node.attachment)
                    digests.insert(node.attachment->digest());
            }
        }
    }
    return digests;
}

std::optional<bool> EventStore::conversationExists(const ConversationId &conversation) const
{
    if (!isOpen() || conversation.isNull())
        return std::nullopt;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("SELECT 1 FROM conversation WHERE id = ?"));
    query.addBindValue(conversation.value);
    if (!query.exec())
        return std::nullopt;
    return query.next();
}

std::optional<QList<ConversationId>> EventStore::conversationsFor(const Actor &actor) const
{
    if (!isOpen() || actor.isNull())
        return std::nullopt;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT conversation_id FROM participant\n"
        "WHERE actor = ?1 AND left_seq IS NULL\n"
        "ORDER BY joined_seq, conversation_id"));
    query.addBindValue(actor.address);
    if (!query.exec())
        return std::nullopt;

    QList<ConversationId> ids;
    while (query.next())
        ids.append(ConversationId{query.value(0).toString()});
    return ids;
}

std::optional<QList<ConversationId>> EventStore::conversationsForProvider(
    const Host &provider) const
{
    const auto canonical = canonicalProviderDomain(provider.domain);
    if (!isOpen() || !canonical || *canonical != provider.domain)
        return std::nullopt;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT conversation_id FROM participant\n"
        "WHERE left_seq IS NULL AND substr(actor, instr(actor, '@') + 1) = ?1\n"
        "GROUP BY conversation_id ORDER BY MIN(joined_seq), conversation_id"));
    query.addBindValue(provider.domain);
    if (!query.exec())
        return std::nullopt;

    QList<ConversationId> ids;
    while (query.next())
        ids.append(ConversationId{query.value(0).toString()});
    return ids;
}

bool EventStore::providerMayRead(const ConversationId &conversation,
                                 const Host &provider) const
{
    const auto canonical = canonicalProviderDomain(provider.domain);
    if (!isOpen() || conversation.isNull() || !canonical || *canonical != provider.domain)
        return false;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT 1 FROM participant\n"
        "WHERE conversation_id = ?1 AND left_seq IS NULL\n"
        "AND substr(actor, instr(actor, '@') + 1) = ?2 LIMIT 1"));
    query.addBindValue(conversation.value);
    query.addBindValue(provider.domain);
    if (!query.exec())
        return false;
    return query.next();
}

bool EventStore::providerMayWrite(const ConversationId &conversation,
                                  const Host &provider) const
{
    const auto canonical = canonicalProviderDomain(provider.domain);
    if (!isOpen() || conversation.isNull() || !canonical || *canonical != provider.domain)
        return false;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT 1 FROM participant\n"
        "WHERE conversation_id = ?1 AND left_seq IS NULL\n"
        "AND substr(actor, instr(actor, '@') + 1) = ?2\n"
        "AND role IN ('owner', 'participant') LIMIT 1"));
    query.addBindValue(conversation.value);
    query.addBindValue(provider.domain);
    return query.exec() && query.next();
}

std::optional<QStringList> EventStore::currentProviderDomains(
    const ConversationId &conversation) const
{
    if (!isOpen() || conversation.isNull())
        return std::nullopt;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT DISTINCT substr(actor, instr(actor, '@') + 1) FROM participant\n"
        "WHERE conversation_id = ?1 AND left_seq IS NULL\n"
        "ORDER BY substr(actor, instr(actor, '@') + 1)"));
    query.addBindValue(conversation.value);
    if (!query.exec())
        return std::nullopt;
    QStringList domains;
    while (query.next())
        domains.append(query.value(0).toString());
    return domains;
}

QList<Event> EventStore::eventsUpTo(const ConversationId &conversation, Seq throughSeq) const
{
    // Deliberately not `eventsAfter(NoSeq)` plus a loop-and-drop. The bounded read is the
    // primitive: it lets SQLite use the `(conversation_id, seq)` primary key for both ends, and
    // a scrub asks for a prefix on every tick of the play timer, so the cost is the thing being
    // designed rather than an accident of how the prefix is obtained.
    //
    // It really is bounded at both ends now. The first version read the whole conversation and
    // filtered in C++, which returned identical events and was slower on exactly the operation
    // that repeats: correct output, and the comment above it claiming otherwise.
    return readRange(conversation, Seq{0}, true, throughSeq);
}

QList<Event> EventStore::eventsBetween(const ConversationId &conversation, Seq fromSeq,
                                       Seq throughSeq) const
{
    if (fromSeq.value <= 0 || throughSeq < fromSeq)
        return {};
    return readRange(conversation, Seq{fromSeq.value - 1}, false, throughSeq);
}

std::optional<Event> EventStore::eventAt(const ConversationId &conversation, Seq seq) const
{
    const auto events = readRange(conversation, seq, true);
    if (events.isEmpty() || events.first().seq != seq) {
        return std::nullopt;
    }
    return events.first();
}

std::optional<HistoryHash> EventStore::historyHashAt(const ConversationId &conversation, Seq seq) const
{
    if (seq.value == 0) {
        return Canonical::genesisHash();
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("SELECT history_hash FROM event WHERE conversation_id = ? AND seq = ?"));
    query.addBindValue(conversation.value);
    query.addBindValue(static_cast<qlonglong>(seq.value));
    if (!query.exec() || !query.next()) {
        return std::nullopt;
    }
    return HistoryHash{query.value(0).toByteArray()};
}

Seq EventStore::lastSeq(const ConversationId &conversation) const
{
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("SELECT MAX(seq) FROM event WHERE conversation_id = ?"));
    query.addBindValue(conversation.value);
    if (!query.exec() || !query.next() || query.value(0).isNull()) {
        return NoSeq;
    }
    return Seq{query.value(0).toLongLong()};
}

Seq EventStore::committedSeq(const ConversationId &conversation) const
{
    // The SQLite transaction has committed before a row is visible here. The
    // projection frontier is disposable and may lag or disappear after a crash.
    return lastSeq(conversation);
}

QList<ConversationId> EventStore::conversations() const
{
    QList<ConversationId> ids;
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    if (!query.exec(QStringLiteral("SELECT id FROM conversation ORDER BY id"))) {
        return ids;
    }
    while (query.next()) {
        ids.append(ConversationId{query.value(0).toString()});
    }
    return ids;
}

std::optional<Seq> EventStore::historyBreakpoint(const ConversationId &conversation) const
{
    // Raw rows, not decoded events. `readRange` DROPS an event whose payload this
    // build cannot decode, which is right for reading a conversation and wrong for
    // verifying a log: a row that has become undecodable is precisely the thing
    // §9.1 exists to notice, and reading through it made the tampering invisible.
    // A corrupted payload reported the log as intact.
    //
    // So this walks the rows itself and treats three things as a breakpoint: a
    // broken `prev_hash` link, a recomputed `history_hash` that disagrees, and a
    // payload it cannot decode at all. An unknown `type` counts as the last of those.
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT seq, event_id, type, actor, occurred_at, recorded_at, payload, prev_hash, history_hash"
        " FROM event WHERE conversation_id = ? ORDER BY seq"));
    query.addBindValue(conversation.value);
    if (!query.exec()) {
        return std::nullopt;
    }

    HistoryHash running = Canonical::genesisHash();
    Seq previousSeq = NoSeq;
    while (query.next()) {
        const Seq seq{query.value(0).toLongLong()};

        OperationType type = OperationType::CreateConversation;
        if (!Canonical::operationTypeFromId(query.value(2).toString(), &type)) {
            return seq;
        }
        const auto payload = Canonical::decodePayload(type, query.value(6).toString().toUtf8());
        if (!payload) {
            return seq;
        }

        Event event;
        event.conversation = conversation;
        event.seq = seq;
        event.operation = *payload;
        event.actor = Actor{query.value(3).toString()};
        event.occurredAt = query.value(4).toLongLong();
        event.recordedAt = query.value(5).toLongLong();

        const QByteArray prev = query.value(7).toByteArray();
        if (!prev.isEmpty()) {
            event.prevHash = HistoryHash{prev};
        }
        event.historyHash = HistoryHash{query.value(8).toByteArray()};

        // A gap is legal (§2: it is what an ACL-filtered event looks like from
        // outside), so a gap means "re-anchor the chain here" rather than "fail".
        // A gap that is *not* contiguous still has to verify from its own prev_hash.
        const bool contiguous = previousSeq.value != 0 && seq.value == previousSeq.value + 1;
        if (contiguous && event.prevHash.isValid() && event.prevHash != running) {
            return seq;
        }
        const HistoryHash seed = event.prevHash.isValid() && !contiguous ? event.prevHash : running;
        const HistoryHash computed = Canonical::chainHash(seed, Canonical::eventBytes(event));
        if (computed != event.historyHash) {
            return seq;
        }
        running = computed;
        previousSeq = seq;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Identity
// ---------------------------------------------------------------------------

bool EventStore::ensureIdentity(QSqlQuery &query, const Event &createEvent)
{
    const auto *create = std::get_if<CreateConversation>(&createEvent.operation);
    if (!create) {
        return true;
    }
    if (!Canonical::isWellFormed(create->conversation)) {
        return false;
    }
    query.prepare(QStringLiteral(
        "INSERT INTO conversation (id, host, creator, created_at) VALUES (?, ?, ?, ?)"
        " ON CONFLICT(id) DO NOTHING"));
    query.addBindValue(create->conversation.value);
    query.addBindValue(create->host.domain);
    query.addBindValue(createEvent.actor.address);
    query.addBindValue(createEvent.recordedAt != 0 ? createEvent.recordedAt : createEvent.occurredAt);
    return query.exec();
}

} // namespace Wave
