// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/LocalStore.h"

#include "wave/Bind.h"
#include "wave/Canonical.h"
#include "wave/Schema.h"

#include <QDir>
#include <QDataStream>
#include <QBuffer>
#include <QDateTime>
#include <QRandomGenerator>
#include <QSqlError>
#include <QSqlQuery>

#include <atomic>
#include <algorithm>
#include <functional>
#include <limits>

namespace Wave
{

namespace
{

constexpr qsizetype kMaxOutgoingBytes = 16 * 1024 * 1024;
constexpr qint64 kMaxQueueBytes = 64LL * 1024 * 1024;
constexpr qint64 kMaxPendingBatches = 10'000;

void configureQueueStream(QDataStream &stream)
{
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setByteOrder(QDataStream::BigEndian);
}

QString outgoingStateId(OutgoingBatchState state)
{
    switch (state) {
    case OutgoingBatchState::Pending: return QStringLiteral("pending");
    case OutgoingBatchState::InFlight: return QStringLiteral("in_flight");
    case OutgoingBatchState::Applied: return QStringLiteral("applied");
    case OutgoingBatchState::Rejected: return QStringLiteral("rejected");
    case OutgoingBatchState::Refused: return QStringLiteral("refused");
    }
    return {};
}

std::optional<OutgoingBatchState> outgoingStateFromId(const QString &id)
{
    if (id == QLatin1String("pending")) return OutgoingBatchState::Pending;
    if (id == QLatin1String("in_flight")) return OutgoingBatchState::InFlight;
    if (id == QLatin1String("applied")) return OutgoingBatchState::Applied;
    if (id == QLatin1String("rejected")) return OutgoingBatchState::Rejected;
    if (id == QLatin1String("refused")) return OutgoingBatchState::Refused;
    return std::nullopt;
}

QByteArray encodeOperationList(const QList<Operation> &operations)
{
    if (operations.isEmpty() || operations.size() > 10'000)
        return {};
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    configureQueueStream(stream);
    stream.writeRawData("WOB1", 4);
    stream << quint16(1) << quint32(operations.size());
    for (const Operation &operation : operations) {
        stream << Canonical::operationTypeId(operationType(operation))
               << Canonical::payloadBytes(operation);
    }
    if (stream.status() != QDataStream::Ok || bytes.size() > kMaxOutgoingBytes)
        return {};
    return bytes;
}

std::optional<QList<Operation>> decodeOperationList(const QByteArray &bytes)
{
    if (bytes.isEmpty() || bytes.size() > kMaxOutgoingBytes)
        return std::nullopt;
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly))
        return std::nullopt;
    QDataStream stream(&buffer);
    configureQueueStream(stream);
    char magic[4]{};
    quint16 version = 0;
    quint32 count = 0;
    if (stream.readRawData(magic, 4) != 4 || QByteArray(magic, 4) != QByteArrayLiteral("WOB1"))
        return std::nullopt;
    stream >> version >> count;
    if (stream.status() != QDataStream::Ok || version != 1 || count == 0 || count > 10'000)
        return std::nullopt;
    QList<Operation> operations;
    operations.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        QString typeName;
        QByteArray payload;
        stream >> typeName >> payload;
        OperationType type{};
        if (stream.status() != QDataStream::Ok || payload.size() > kMaxOutgoingBytes
            || !Canonical::operationTypeFromId(typeName, &type))
            return std::nullopt;
        const auto operation = Canonical::decodePayload(type, payload);
        if (!operation)
            return std::nullopt;
        operations.append(*operation);
    }
    if (stream.status() != QDataStream::Ok || !buffer.atEnd())
        return std::nullopt;
    return operations;
}

QByteArray encodeOutcomes(const QList<OperationOutcome> &outcomes)
{
    if (outcomes.isEmpty() || outcomes.size() > 10'000)
        return {};
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    configureQueueStream(stream);
    stream.writeRawData("WOR1", 4);
    stream << quint16(1) << quint32(outcomes.size());
    for (const auto &outcome : outcomes) {
        if (const auto *applied = std::get_if<Applied>(&outcome))
            stream << quint8(0) << qint64(applied->seq.value);
        else if (const auto *rejected = std::get_if<Rejected>(&outcome))
            stream << quint8(1) << quint8(rejected->reason) << rejected->detail;
        else if (std::holds_alternative<Refusal>(outcome))
            stream << quint8(2);
        else
            stream << quint8(3) << std::get<Failed>(outcome).reason
                   << std::get<Failed>(outcome).retryMeaningful;
    }
    if (stream.status() != QDataStream::Ok || bytes.size() > kMaxOutgoingBytes)
        return {};
    return bytes;
}

std::optional<QList<OperationOutcome>> decodeOutcomes(const QByteArray &bytes)
{
    if (bytes.isEmpty() || bytes.size() > kMaxOutgoingBytes)
        return std::nullopt;
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly))
        return std::nullopt;
    QDataStream stream(&buffer);
    configureQueueStream(stream);
    char magic[4]{};
    quint16 version = 0;
    quint32 count = 0;
    if (stream.readRawData(magic, 4) != 4 || QByteArray(magic, 4) != QByteArrayLiteral("WOR1"))
        return std::nullopt;
    stream >> version >> count;
    if (stream.status() != QDataStream::Ok || version != 1 || count == 0 || count > 10'000)
        return std::nullopt;
    QList<OperationOutcome> outcomes;
    outcomes.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        quint8 tag = 0;
        stream >> tag;
        if (tag == 0) {
            qint64 seq = 0;
            stream >> seq;
            if (seq <= 0) return std::nullopt;
            outcomes.append(Applied{Seq{seq}});
        } else if (tag == 1) {
            quint8 reason = 0;
            QString detail;
            stream >> reason >> detail;
            if (reason > static_cast<quint8>(Rejected::Reason::NotAMember)) return std::nullopt;
            outcomes.append(Rejected{static_cast<Rejected::Reason>(reason), detail});
        } else if (tag == 2) {
            outcomes.append(Refusal::instance());
        } else if (tag == 3) {
            QString reason;
            bool retry = false;
            stream >> reason >> retry;
            outcomes.append(Failed{reason, retry});
        } else {
            return std::nullopt;
        }
        if (stream.status() != QDataStream::Ok)
            return std::nullopt;
    }
    if (!buffer.atEnd())
        return std::nullopt;
    return outcomes;
}

/// A connection name nothing else can collide with.
///
/// This is the lesson from the scratch-connection bug recorded in
/// `PROJECT-STATE.md`: a fixed name meant each test read the *previous* test's
/// file, which looked exactly like a product bug and nearly caused correct store
/// code to be rewritten. A counter cannot collide, so a test cannot accidentally
/// read another's rows.
std::atomic<int> connectionCounter{0};

/// This file's `PRAGMA user_version`, or -1 when it cannot be read.
int userVersion(QSqlQuery &query)
{
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next())
        return -1;
    return query.value(0).toInt();
}

/// Whether `read_state` already has `column`.
///
/// Asked rather than inferred from `user_version`, because the two can disagree
/// and only one of them is the truth about the file: a database created by this
/// build is already at the v2 shape while still stamped 1 until `open` finishes,
/// and a file stamped 2 whose table was never migrated would be the opposite.
/// Inferring from the version is how a migration runs `ALTER TABLE ADD COLUMN` on a
/// column that exists and fails.
bool hasColumn(QSqlQuery &query, const QString &table, const QString &column)
{
    if (!query.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table)))
        return false;
    while (query.next()) {
        if (query.value(1).toString() == column)
            return true;
    }
    return false;
}

QString primitiveId(DocumentPrimitive primitive)
{
    switch (primitive) {
    case DocumentPrimitive::Text:
        return QStringLiteral("text");
    case DocumentPrimitive::Format:
        return QStringLiteral("format");
    }
    return {};
}

QByteArray counterBytes(std::uint64_t value)
{
    QByteArray bytes(8, '\0');
    for (int index = 7; index >= 0; --index) {
        bytes[index] = static_cast<char>(value & 0xffU);
        value >>= 8U;
    }
    return bytes;
}

std::optional<std::uint64_t> counterValue(const QByteArray &bytes)
{
    if (bytes.size() != 8)
        return std::nullopt;
    std::uint64_t value = 0;
    for (const char byte : bytes)
        value = (value << 8U) | static_cast<unsigned char>(byte);
    return value;
}

QByteArray randomActorId()
{
    QByteArray actor;
    do {
        actor = QByteArray(16, '\0');
        for (int offset = 0; offset < actor.size(); offset += 4) {
            const quint32 word = QRandomGenerator::system()->generate();
            actor[offset] = static_cast<char>((word >> 24U) & 0xffU);
            actor[offset + 1] = static_cast<char>((word >> 16U) & 0xffU);
            actor[offset + 2] = static_cast<char>((word >> 8U) & 0xffU);
            actor[offset + 3] = static_cast<char>(word & 0xffU);
        }
    } while (actor == QByteArray(16, '\0'));
    return actor;
}

void bindStream(QSqlQuery &query, const DocumentStream &stream)
{
    query.addBindValue(stream.conversation.value);
    query.addBindValue(stream.block.value);
    query.addBindValue(primitiveId(stream.primitive));
    query.addBindValue(stream.epoch);
}

} // namespace

LocalStore::LocalStore(QString directory)
    : m_directory(std::move(directory))
    , m_connectionName(QStringLiteral("wave-local-%1").arg(connectionCounter.fetch_add(1)))
{
}

LocalStore::~LocalStore()
{
    if (m_open) {
        QSqlDatabase::database(m_connectionName, false).close();
        m_open = false;
    }
    QSqlDatabase::removeDatabase(m_connectionName);
}

std::optional<Failed> LocalStore::open()
{
    if (m_open)
        return std::nullopt;

    m_path = QDir(m_directory).filePath(QStringLiteral("local.db"));

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setDatabaseName(m_path);
    if (!db.open()) {
        // Named on purpose. "cannot open local.db" without the path and the
        // driver's reason is the exact sentence that wastes an hour.
        return Failed{QStringLiteral("cannot open %1: %2").arg(m_path, db.lastError().text()), true};
    }

    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("PRAGMA busy_timeout = 5000"))
        || !query.exec(QStringLiteral("PRAGMA foreign_keys = ON"))) {
        return Failed{QStringLiteral("cannot configure local.db: %1").arg(query.lastError().text()), true};
    }

    // Read the stamp before creating anything, so an unsupported newer file is
    // refused without this build adding tables to it.
    //
    // The old code wrote `PRAGMA user_version = 1` unconditionally and said read state was
    // disposable so it needed no migration. Both halves of that sentence have now stopped
    // being true: `read_state` has a column T-116 needs, and while the *table* is disposable
    // the cursor inside it is the only record of what an actor has read — recreating the table
    // to add a column would silently mark every conversation unread for everyone.
    //
    // The migration is `ALTER TABLE ... ADD COLUMN`, not a recreate, and the column is added
    // **only if it is absent**, which is verified against real SQLite rather than reasoned
    // about: `CREATE TABLE IF NOT EXISTS` does not add a column to a table that already
    // exists, so a store that only shipped the amended DDL would leave every pre-existing
    // `local.db` with a three-column `read_state` and every query naming `archived` failing
    // with "no such column".
    const int version = userVersion(query);
    if (version < 0) {
        return Failed{QStringLiteral("cannot read local.db version from %1: %2")
                          .arg(m_path, query.lastError().text()),
                      false};
    }
    if (version > Schema::kLocalDbVersion) {
        // Refused, never downgraded. Schema §7's rule for `wave.db`, applied here because the
        // same reasoning holds and harder: misreading a newer read state would move a cursor
        // this build does not understand, and a cursor cannot be un-moved.
        return Failed{QStringLiteral("local.db at %1 is version %2; this build understands at "
                                     "most %3, and will not downgrade it")
                          .arg(m_path)
                          .arg(version)
                          .arg(Schema::kLocalDbVersion),
                      false};
    }

    // Journal mode is persistent database state. Change it only after refusing
    // no future schema; this refusal path must leave the file untouched.
    if (!query.exec(QStringLiteral("PRAGMA journal_mode = WAL"))
        || !query.exec(QStringLiteral("PRAGMA synchronous = FULL"))) {
        return Failed{QStringLiteral("cannot configure local.db: %1").arg(query.lastError().text()), true};
    }

    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        return Failed{QStringLiteral("cannot begin local.db schema transaction for %1: %2")
                          .arg(m_path, query.lastError().text()),
                      true};
    }
    const auto failMigration = [this, &query](const QString &reason) {
        query.exec(QStringLiteral("ROLLBACK"));
        return std::optional<Failed>{Failed{reason, false}};
    };

    // `local_snapshot` is disposable and the pre-T-501 alpha table has no actor
    // scope or verifiable history hash. Drop it before applying the current DDL
    // so that DDL creates the replacement table in this same transaction.
    if (version < 5 && !query.exec(QStringLiteral("DROP TABLE IF EXISTS local_snapshot"))) {
        return failMigration(QStringLiteral("cannot replace alpha local_snapshot in %1: %2")
                                 .arg(m_path, query.lastError().text()));
    }
    if (version < 6) {
        if (!query.exec(QStringLiteral("DROP TABLE IF EXISTS outgoing"))
            || !query.exec(QStringLiteral("DROP TABLE IF EXISTS outgoing_batch"))) {
            return failMigration(QStringLiteral("cannot replace alpha outgoing queue in %1: %2")
                                     .arg(m_path, query.lastError().text()));
        }
    }

    // The connection already enabled WAL and FULL synchronous mode above.
    // Remove the journal pragma from canonical DDL so table creation and schema
    // stamping share this immediate transaction.
    QByteArray ddl = Schema::localDbDdl();
    ddl.replace(QByteArrayLiteral("PRAGMA journal_mode = WAL;"), QByteArray());
    if (!Schema::applyDdl(query, ddl)) {
        return failMigration(QStringLiteral("cannot apply local.db schema to %1: %2")
                                 .arg(m_path, query.lastError().text()));
    }

    if (!hasColumn(query, QStringLiteral("read_state"), QStringLiteral("archived"))) {
        // A `NOT NULL` added column is legal in SQLite when it carries a `DEFAULT`, so the
        // constraint is kept rather than relaxed to a nullable flag nobody would remember to
        // check. `DEFAULT 0` is also what makes every existing row *not archived*, which is
        // the correct answer for a device that has never had a Done button.
        if (!query.exec(QStringLiteral(
                "ALTER TABLE read_state ADD COLUMN archived INTEGER NOT NULL DEFAULT 0"))) {
            return failMigration(QStringLiteral("cannot add read_state.archived to %1: %2")
                                      .arg(m_path, query.lastError().text()));
        }
    }

    if (version != Schema::kLocalDbVersion
        && !query.exec(QStringLiteral("PRAGMA user_version = %1").arg(Schema::kLocalDbVersion))) {
        return failMigration(QStringLiteral("cannot stamp local.db version: %1").arg(query.lastError().text()));
    }
    if (!query.exec(QStringLiteral("COMMIT"))) {
        const QString reason = query.lastError().text();
        query.exec(QStringLiteral("ROLLBACK"));
        return Failed{QStringLiteral("cannot commit local.db schema transaction: %1").arg(reason), true};
    }

    m_open = true;
    m_error.clear();
    return std::nullopt;
}

bool LocalStore::isOpen() const
{
    return m_open;
}

DocumentProducerIdentityResult LocalStore::documentProducerIdentity(const DocumentStream &stream)
{
    const QString primitive = primitiveId(stream.primitive);
    if (!m_open || stream.conversation.value.isEmpty() || stream.block.value.isEmpty()
        || primitive.isEmpty() || stream.epoch <= 0) {
        m_error = QStringLiteral("invalid local document producer identity request");
        return Failed{m_error, false};
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot initialize local document producer: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason, bool retry = false) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return DocumentProducerIdentityResult{Failed{reason, retry}};
    };

    query.prepare(QStringLiteral(
        "SELECT actor_id, next_counter FROM document_producer "
        "WHERE conversation_id = ? AND block_id = ? AND primitive = ? AND document_epoch = ?"));
    bindStream(query, stream);
    if (!query.exec())
        return fail(QStringLiteral("cannot read local document producer: %1").arg(query.lastError().text()), true);

    QByteArray actorId;
    std::uint64_t nextCounter = 1;
    if (query.next()) {
        actorId = query.value(0).toByteArray();
        const auto decoded = counterValue(query.value(1).toByteArray());
        if (actorId.size() != 16 || !decoded.has_value() || *decoded == 0)
            return fail(QStringLiteral("document producer row has invalid identity or counter bytes"));
        nextCounter = *decoded;
    } else {
        actorId = randomActorId();
        query.prepare(QStringLiteral(
            "INSERT INTO document_producer "
            "(conversation_id, block_id, primitive, document_epoch, actor_id, next_counter) "
            "VALUES (?, ?, ?, ?, ?, ?)"));
        bindStream(query, stream);
        query.addBindValue(actorId);
        query.addBindValue(counterBytes(nextCounter));
        if (!query.exec())
            return fail(QStringLiteral("cannot create local document producer: %1").arg(query.lastError().text()), true);
    }

    if (!query.exec(QStringLiteral("COMMIT"))) {
        const QString reason = query.lastError().text();
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = QStringLiteral("document producer identity commit is uncertain: %1").arg(reason);
        return Failed{m_error, true};
    }
    m_error.clear();
    return DocumentProducerIdentity{actorId, nextCounter};
}

ProducerReservationResult LocalStore::reserveDocumentProducer(const DocumentStream &stream,
                                                               std::uint64_t count)
{
    const QString primitive = primitiveId(stream.primitive);
    if (!m_open || stream.conversation.value.isEmpty() || stream.block.value.isEmpty()
        || primitive.isEmpty() || stream.epoch <= 0 || count == 0) {
        m_error = QStringLiteral("invalid local document producer reservation request");
        return Failed{m_error, false};
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot reserve local document producer: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason, bool retry = false) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return ProducerReservationResult{Failed{reason, retry}};
    };

    query.prepare(QStringLiteral(
        "SELECT actor_id, next_counter FROM document_producer "
        "WHERE conversation_id = ? AND block_id = ? AND primitive = ? AND document_epoch = ?"));
    bindStream(query, stream);
    if (!query.exec())
        return fail(QStringLiteral("cannot read document producer: %1").arg(query.lastError().text()), true);

    QByteArray actorId;
    std::uint64_t next = 1;
    if (query.next()) {
        actorId = query.value(0).toByteArray();
        const auto decoded = counterValue(query.value(1).toByteArray());
        if (actorId.size() != 16 || !decoded.has_value())
            return fail(QStringLiteral("document producer row has invalid identity or counter bytes"));
        next = *decoded;
    } else {
        actorId = randomActorId();
        query.prepare(QStringLiteral(
            "INSERT INTO document_producer "
            "(conversation_id, block_id, primitive, document_epoch, actor_id, next_counter) "
            "VALUES (?, ?, ?, ?, ?, ?)"));
        bindStream(query, stream);
        query.addBindValue(actorId);
        query.addBindValue(counterBytes(next));
        if (!query.exec())
            return fail(QStringLiteral("cannot create document producer: %1").arg(query.lastError().text()), true);
    }

    const std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
    if (next == 0)
        return fail(QStringLiteral("document producer counter row contains reserved zero"));
    if (next == maximum)
        return fail(QStringLiteral("document producer counter is exhausted"));
    if (count > maximum - next)
        return fail(QStringLiteral("document producer counter range is exhausted"));
    const std::uint64_t following = next + count;

    query.prepare(QStringLiteral(
        "UPDATE document_producer SET next_counter = ? "
        "WHERE conversation_id = ? AND block_id = ? AND primitive = ? AND document_epoch = ?"));
    query.addBindValue(counterBytes(following));
    bindStream(query, stream);
    if (!query.exec() || query.numRowsAffected() != 1)
        return fail(QStringLiteral("cannot persist document producer counter: %1").arg(query.lastError().text()), true);
    if (!query.exec(QStringLiteral("COMMIT"))) {
        const QString reason = query.lastError().text();
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = QStringLiteral("document producer reservation commit is uncertain: %1").arg(reason);
        return Failed{m_error, true};
    }

    m_error.clear();
    return ProducerReservation{actorId, next, count};
}

std::optional<Failed> LocalStore::observeDocumentProducerCounter(const DocumentStream &stream,
                                                                  const QByteArray &actorId,
                                                                  std::uint64_t observedCounter)
{
    if (!m_open || actorId.size() != 16 || observedCounter == 0
        || observedCounter == std::numeric_limits<std::uint64_t>::max()
        || primitiveId(stream.primitive).isEmpty() || stream.epoch <= 0) {
        m_error = QStringLiteral("invalid observed document producer identity or counter");
        return Failed{m_error, false};
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot observe document producer counter: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return std::optional<Failed>{Failed{reason, true}};
    };

    query.prepare(QStringLiteral(
        "SELECT next_counter FROM document_producer "
        "WHERE conversation_id = ? AND block_id = ? AND primitive = ? AND document_epoch = ? AND actor_id = ?"));
    bindStream(query, stream);
    query.addBindValue(actorId);
    if (!query.exec())
        return fail(QStringLiteral("cannot read observed document producer: %1").arg(query.lastError().text()));
    if (!query.next()) {
        if (!query.exec(QStringLiteral("COMMIT"))) {
            const QString reason = query.lastError().text();
            query.exec(QStringLiteral("ROLLBACK"));
            m_error = QStringLiteral("document producer observation commit is uncertain: %1").arg(reason);
            return Failed{m_error, true};
        }
        m_error.clear();
        return std::nullopt;
    }
    const auto storedNext = counterValue(query.value(0).toByteArray());
    if (!storedNext.has_value())
        return fail(QStringLiteral("document producer row has invalid counter bytes"));
    if (*storedNext == 0)
        return fail(QStringLiteral("document producer row contains reserved zero counter bytes"));

    const std::uint64_t observedNext = observedCounter + 1;
    const bool advance = *storedNext != 0 && *storedNext < observedNext;
    if (advance) {
        query.prepare(QStringLiteral(
            "UPDATE document_producer SET next_counter = ? "
            "WHERE conversation_id = ? AND block_id = ? AND primitive = ? AND document_epoch = ? AND actor_id = ?"));
        query.addBindValue(counterBytes(observedNext));
        bindStream(query, stream);
        query.addBindValue(actorId);
        if (!query.exec() || query.numRowsAffected() != 1)
            return fail(QStringLiteral("cannot advance observed document producer: %1").arg(query.lastError().text()));
    }
    if (!query.exec(QStringLiteral("COMMIT"))) {
        const QString reason = query.lastError().text();
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = QStringLiteral("document producer observation commit is uncertain: %1").arg(reason);
        return Failed{m_error, true};
    }

    m_error.clear();
    return std::nullopt;
}

DocumentLocalHistoryResult LocalStore::documentLocalHistory(const DocumentStream &stream)
{
    const QString primitive = primitiveId(stream.primitive);
    if (!m_open || stream.conversation.value.isEmpty() || stream.block.value.isEmpty()
        || primitive.isEmpty() || stream.epoch <= 0) {
        m_error = QStringLiteral("invalid local document history request");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT snapshot FROM document_local_history "
        "WHERE conversation_id = ? AND block_id = ? AND primitive = ? AND document_epoch = ?"));
    bindStream(query, stream);
    if (!query.exec()) {
        m_error = QStringLiteral("cannot read local document history: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const QByteArray snapshot = query.next() ? query.value(0).toByteArray() : QByteArray{};
    m_error.clear();
    return snapshot;
}

std::optional<Failed> LocalStore::saveDocumentLocalHistory(const DocumentStream &stream,
                                                           const QByteArray &snapshot)
{
    const QString primitive = primitiveId(stream.primitive);
    if (!m_open || stream.conversation.value.isEmpty() || stream.block.value.isEmpty()
        || primitive.isEmpty() || stream.epoch <= 0 || snapshot.isEmpty()
        || snapshot.size() > 8 * 1024 * 1024) {
        m_error = QStringLiteral("invalid local document history snapshot");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "INSERT INTO document_local_history "
        "(conversation_id, block_id, primitive, document_epoch, snapshot) VALUES (?, ?, ?, ?, ?) "
        "ON CONFLICT(conversation_id, block_id, primitive, document_epoch) "
        "DO UPDATE SET snapshot = excluded.snapshot"));
    bindStream(query, stream);
    query.addBindValue(snapshot);
    if (!query.exec()) {
        m_error = QStringLiteral("cannot save local document history: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    m_error.clear();
    return std::nullopt;
}

ConversationSnapshotRead LocalStore::conversationSnapshot(const Actor &actor,
                                                           const ConversationId &conversation,
                                                           Seq &seq,
                                                           QByteArray &historyHash) const
{
    if (!m_open || actor.isNull() || conversation.value.isEmpty()) {
        m_error = QStringLiteral("invalid conversation snapshot request");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT seq, history_hash, serialised FROM local_snapshot "
        "WHERE actor = ? AND conversation_id = ?"));
    query.addBindValue(actor.address);
    query.addBindValue(conversation.value);
    if (!query.exec()) {
        m_error = QStringLiteral("cannot read conversation snapshot: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    if (!query.next()) {
        m_error.clear();
        return std::optional<QByteArray>{};
    }
    const qint64 rawSeq = query.value(0).toLongLong();
    const QByteArray rawHash = query.value(1).toByteArray();
    const QByteArray payload = query.value(2).toByteArray();
    if (rawSeq < 0 || rawHash.size() != 21 || payload.isEmpty() || payload.size() > 16 * 1024 * 1024) {
        m_error = QStringLiteral("conversation snapshot row has invalid metadata or size");
        return Failed{m_error, false};
    }
    seq = Seq{rawSeq};
    historyHash = rawHash;
    m_error.clear();
    return std::optional<QByteArray>{payload};
}

std::optional<Failed> LocalStore::saveConversationSnapshot(const Actor &actor,
                                                            const ConversationId &conversation,
                                                            Seq seq,
                                                            const QByteArray &historyHash,
                                                            const QByteArray &snapshot)
{
    if (!m_open || actor.isNull() || conversation.value.isEmpty() || seq.value < 0
        || historyHash.size() != 21 || snapshot.isEmpty() || snapshot.size() > 16 * 1024 * 1024) {
        m_error = QStringLiteral("invalid conversation snapshot metadata or size");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "INSERT INTO local_snapshot (actor, conversation_id, seq, history_hash, serialised) "
        "VALUES (?, ?, ?, ?, ?) ON CONFLICT(actor, conversation_id) DO UPDATE SET "
        "seq = excluded.seq, history_hash = excluded.history_hash, serialised = excluded.serialised"));
    query.addBindValue(actor.address);
    query.addBindValue(conversation.value);
    query.addBindValue(static_cast<qlonglong>(seq.value));
    query.addBindValue(historyHash);
    query.addBindValue(snapshot);
    if (!query.exec()) {
        m_error = QStringLiteral("cannot save conversation snapshot: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    m_error.clear();
    return std::nullopt;
}

std::optional<Failed> LocalStore::enqueueOutgoingBatch(const Actor &actor, const OperationBatch &batch)
{
    if (!m_open || actor.isNull() || batch.conversation.value.isEmpty() || batch.batchId.isEmpty()
        || batch.operations.isEmpty()) {
        m_error = QStringLiteral("invalid outgoing batch");
        return Failed{m_error, false};
    }
    const QByteArray operations = encodeOperationList(batch.operations);
    if (operations.isEmpty()) {
        m_error = QStringLiteral("outgoing batch cannot be encoded or exceeds its size limit");
        return Failed{m_error, false};
    }
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot begin outgoing batch transaction: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason, bool retry) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return std::optional<Failed>{Failed{reason, retry}};
    };
    query.prepare(QStringLiteral("SELECT conversation_id, operations FROM outgoing_batch "
                                 "WHERE actor = ? AND batch_id = ?"));
    query.addBindValue(actor.address);
    query.addBindValue(batch.batchId);
    if (!query.exec())
        return fail(QStringLiteral("cannot check outgoing batch id: %1").arg(query.lastError().text()), true);
    if (query.next()) {
        const bool identical = query.value(0).toString() == batch.conversation.value
                               && query.value(1).toByteArray() == operations;
        if (!identical)
            return fail(QStringLiteral("outgoing batch id was reused with different contents"), false);
        if (!query.exec(QStringLiteral("COMMIT")))
            return fail(QStringLiteral("cannot commit repeated outgoing batch lookup: %1")
                            .arg(query.lastError().text()), true);
        m_error.clear();
        return std::nullopt;
    }
    if (!query.exec(QStringLiteral(
            "SELECT SUM(CASE WHEN state IN ('pending', 'in_flight') THEN 1 ELSE 0 END), "
            "COALESCE(SUM(CASE WHEN state IN ('pending', 'in_flight') THEN length(operations) ELSE 0 END), 0) "
            "FROM outgoing_batch")))
        return fail(QStringLiteral("cannot measure outgoing queue quota: %1").arg(query.lastError().text()), true);
    query.next();
    const qint64 heldBatches = query.value(0).toLongLong();
    const qint64 heldBytes = query.value(1).toLongLong();
    if (heldBatches >= kMaxPendingBatches || heldBytes + operations.size() > kMaxQueueBytes)
        return fail(QStringLiteral("outgoing queue quota reached; edit remains unsaved"), false);

    if (!query.exec(QStringLiteral("SELECT COALESCE(MAX(created_at), 0) FROM outgoing_batch"))
        || !query.next())
        return fail(QStringLiteral("cannot read outgoing batch order: %1").arg(query.lastError().text()), true);
    const qint64 createdAt = std::max(QDateTime::currentMSecsSinceEpoch(), query.value(0).toLongLong() + 1);

    query.prepare(QStringLiteral(
        "INSERT INTO outgoing_batch (actor, batch_id, conversation_id, created_at, operations, state, receipt) "
        "VALUES (?, ?, ?, ?, ?, 'pending', NULL)"));
    query.addBindValue(actor.address);
    query.addBindValue(batch.batchId);
    query.addBindValue(batch.conversation.value);
    query.addBindValue(createdAt);
    query.addBindValue(operations);
    if (!query.exec())
        return fail(QStringLiteral("cannot persist outgoing batch: %1").arg(query.lastError().text()), true);
    if (!query.exec(QStringLiteral("COMMIT")))
        return fail(QStringLiteral("cannot commit outgoing batch: %1").arg(query.lastError().text()), true);
    m_error.clear();
    return std::nullopt;
}

OutgoingBatchList LocalStore::retryableOutgoingBatches(const Actor &actor) const
{
    const OutgoingBatchList all = outgoingBatches(actor);
    if (const auto *failure = std::get_if<Failed>(&all))
        return *failure;
    QList<StoredOutgoingBatch> batches;
    for (const StoredOutgoingBatch &batch : std::get<QList<StoredOutgoingBatch>>(all)) {
        if (batch.state == OutgoingBatchState::Pending || batch.state == OutgoingBatchState::InFlight)
            batches.append(batch);
    }
    return batches;
}

OutgoingBatchList LocalStore::outgoingBatches(const Actor &actor) const
{
    if (!m_open || actor.isNull()) {
        m_error = QStringLiteral("invalid outgoing queue read");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT b.batch_id, b.conversation_id, b.operations, b.state, b.receipt, "
        "r.disposition, COALESCE(r.replacement_batch_id, '') "
        "FROM outgoing_batch b LEFT JOIN outgoing_recovery_resolution r "
        "ON r.actor = b.actor AND r.source_batch_id = b.batch_id "
        "WHERE b.actor = ? ORDER BY b.created_at, b.batch_id COLLATE BINARY"));
    query.addBindValue(actor.address);
    if (!query.exec()) {
        m_error = QStringLiteral("cannot read outgoing queue: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    QList<StoredOutgoingBatch> batches;
    while (query.next()) {
        const QByteArray encodedOperations = query.value(2).toByteArray();
        const auto state = outgoingStateFromId(query.value(3).toString());
        const QByteArray encodedReceipt = query.value(4).toByteArray();
        const bool applied = state && *state == OutgoingBatchState::Applied;
        const auto decoded = applied && encodedOperations.isEmpty()
            ? std::optional<QList<Operation>>{QList<Operation>{}}
            : decodeOperationList(encodedOperations);
        const auto outcomes = encodedReceipt.isEmpty()
            ? std::optional<QList<OperationOutcome>>{QList<OperationOutcome>{}}
            : decodeOutcomes(encodedReceipt);
        const bool terminal = state && (*state == OutgoingBatchState::Applied
                                         || *state == OutgoingBatchState::Rejected
                                         || *state == OutgoingBatchState::Refused);
        if (!decoded || !state || !outcomes
            || (terminal && !applied && outcomes->size() != decoded->size())
            || (applied && outcomes->isEmpty())
            || (!terminal && !outcomes->isEmpty())) {
            m_error = QStringLiteral("stored outgoing batch is corrupt or has an invalid retry state");
            return Failed{m_error, false};
        }
        OperationBatch batch{ConversationId{query.value(1).toString()}, query.value(0).toString(), *decoded};
        std::optional<OutgoingRecoveryDisposition> disposition;
        const QString resolution = query.value(5).toString();
        if (resolution == QLatin1String("replaced"))
            disposition = OutgoingRecoveryDisposition::Replaced;
        else if (resolution == QLatin1String("discarded"))
            disposition = OutgoingRecoveryDisposition::Discarded;
        else if (!resolution.isEmpty()) {
            m_error = QStringLiteral("stored outgoing recovery disposition is invalid");
            return Failed{m_error, false};
        }
        batches.append(StoredOutgoingBatch{actor, std::move(batch), *state, *outcomes,
                                           disposition, query.value(6).toString()});
    }
    m_error.clear();
    return batches;
}

ConversationRecoveryItems LocalStore::conversationRecoveryItems(const Actor &actor) const
{
    const OutgoingBatchList result = outgoingBatches(actor);
    if (const auto *failure = std::get_if<Failed>(&result))
        return *failure;

    const auto &batches = std::get<QList<StoredOutgoingBatch>>(result);
    QList<ConversationRecoveryItem> items;
    QHash<QString, const StoredOutgoingBatch *> byId;
    for (const StoredOutgoingBatch &stored : batches)
        byId.insert(stored.batch.batchId, &stored);
    QHash<QString, bool> barrierByConversation;
    QHash<QString, QString> blockerByConversation;
    QHash<QString, bool> afterDiscardByConversation;
    QSet<QString> linkedReplacementIds;
    std::function<void(const StoredOutgoingBatch &, bool)> project;
    project = [&](const StoredOutgoingBatch &stored, bool isReplacement) {
        const QString conversation = stored.batch.conversation.value;
        if (stored.state == OutgoingBatchState::Applied)
            return;
        if (stored.recoveryDisposition == OutgoingRecoveryDisposition::Discarded) {
            if (!barrierByConversation.value(conversation, false)) {
                barrierByConversation.insert(conversation, true);
                blockerByConversation.insert(conversation, stored.batch.batchId);
                afterDiscardByConversation.insert(conversation, true);
            }
            return;
        }
        if (stored.recoveryDisposition == OutgoingRecoveryDisposition::Replaced) {
            const auto child = byId.constFind(stored.replacementBatchId);
            if (child == byId.cend() || (*child)->batch.conversation != stored.batch.conversation)
                return; // Missing/cross-conversation linkage fails closed in the projection.
            linkedReplacementIds.insert(stored.replacementBatchId);
            project(**child, true);
            return;
        }

        const bool terminalRejected = stored.state == OutgoingBatchState::Rejected
                                      || stored.state == OutgoingBatchState::Refused;
        const bool blocked = barrierByConversation.value(conversation, false);
        if (terminalRejected || (blocked && (stored.state == OutgoingBatchState::Pending
                                             || stored.state == OutgoingBatchState::InFlight))) {
            const bool afterDiscard = afterDiscardByConversation.value(conversation, false);
            const bool actionable = !blocked || afterDiscard;
            items.append(ConversationRecoveryItem{
                actor, stored.batch, stored.outcomes,
                actionable ? RecoveryItemState::ActionRequired
                           : RecoveryItemState::WaitingOnPredecessor,
                actionable ? QString{} : blockerByConversation.value(conversation)});
            if (!blocked || afterDiscard) {
                barrierByConversation.insert(conversation, true);
                blockerByConversation.insert(conversation, stored.batch.batchId);
                afterDiscardByConversation.insert(conversation, false);
            }
            return;
        }

        if (isReplacement) {
            // Descendants cannot pass a replacement until its host receipt says Applied.
            items.append(ConversationRecoveryItem{actor, stored.batch, stored.outcomes,
                                                   RecoveryItemState::ReplacementPending,
                                                   stored.batch.batchId});
            barrierByConversation.insert(conversation, true);
            blockerByConversation.insert(conversation, stored.batch.batchId);
            afterDiscardByConversation.insert(conversation, false);
        }
    };
    for (const StoredOutgoingBatch &stored : batches) {
        if (linkedReplacementIds.contains(stored.batch.batchId))
            continue;
        project(stored, false);
    }
    return items;
}

std::optional<Failed> LocalStore::replaceOutgoingRecovery(const Actor &actor,
                                                          const QString &sourceBatchId,
                                                          const OperationBatch &replacement)
{
    if (!m_open || actor.isNull() || sourceBatchId.isEmpty() || replacement.batchId.isEmpty()
        || replacement.operations.isEmpty()) {
        m_error = QStringLiteral("invalid outgoing recovery replacement");
        return Failed{m_error, false};
    }
    const QByteArray operations = encodeOperationList(replacement.operations);
    if (operations.isEmpty()) {
        m_error = QStringLiteral("recovery replacement cannot be encoded or exceeds its size limit");
        return Failed{m_error, false};
    }
    const OutgoingBatchList priorRows = outgoingBatches(actor);
    if (const auto *failure = std::get_if<Failed>(&priorRows))
        return *failure;
    const auto &prior = std::get<QList<StoredOutgoingBatch>>(priorRows);
    const auto sourcePrior = std::find_if(prior.cbegin(), prior.cend(), [&](const auto &item) {
        return item.batch.batchId == sourceBatchId;
    });
    if (sourcePrior != prior.cend() && sourcePrior->recoveryDisposition) {
        if (*sourcePrior->recoveryDisposition == OutgoingRecoveryDisposition::Replaced
            && sourcePrior->replacementBatchId == replacement.batchId) {
            const auto replacementPrior = std::find_if(prior.cbegin(), prior.cend(), [&](const auto &item) {
                return item.batch.batchId == replacement.batchId;
            });
            if (replacementPrior != prior.cend()
                && replacementPrior->batch.conversation == replacement.conversation
                && encodeOperationList(replacementPrior->batch.operations) == operations)
                return std::nullopt;
        }
        m_error = QStringLiteral("recovery source already has a conflicting resolution");
        return Failed{m_error, false};
    }
    const ConversationRecoveryItems visibleItems = conversationRecoveryItems(actor);
    if (const auto *failure = std::get_if<Failed>(&visibleItems))
        return *failure;
    const auto &items = std::get<QList<ConversationRecoveryItem>>(visibleItems);
    const auto sourceItem = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == sourceBatchId && item.state == RecoveryItemState::ActionRequired;
    });
    if (sourceItem == items.cend())
        return Failed{QStringLiteral("recovery item is not currently actionable"), false};
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot begin recovery replacement: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason, bool retry) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return std::optional<Failed>{Failed{reason, retry}};
    };

    query.prepare(QStringLiteral(
        "SELECT b.conversation_id, b.state, r.disposition, r.replacement_batch_id "
        "FROM outgoing_batch b LEFT JOIN outgoing_recovery_resolution r "
        "ON r.actor = b.actor AND r.source_batch_id = b.batch_id "
        "WHERE b.actor = ? AND b.batch_id = ?"));
    query.addBindValue(actor.address);
    query.addBindValue(sourceBatchId);
    if (!query.exec() || !query.next())
        return fail(QStringLiteral("recovery source batch is absent"), false);
    const QString sourceConversation = query.value(0).toString();
    const QString sourceState = query.value(1).toString();
    const QString disposition = query.value(2).toString();
    const QString oldReplacement = query.value(3).toString();
    if (sourceConversation != replacement.conversation.value)
        return fail(QStringLiteral("recovery replacement must remain in its source conversation"), false);
    if (!disposition.isEmpty()) {
        if (disposition == QLatin1String("replaced") && oldReplacement == replacement.batchId) {
            query.prepare(QStringLiteral("SELECT operations FROM outgoing_batch WHERE actor = ? AND batch_id = ?"));
            query.addBindValue(actor.address);
            query.addBindValue(replacement.batchId);
            if (query.exec() && query.next() && query.value(0).toByteArray() == operations) {
                if (!query.exec(QStringLiteral("COMMIT")))
                    return fail(QStringLiteral("cannot commit repeated recovery replacement"), true);
                m_error.clear();
                return std::nullopt;
            }
        }
        return fail(QStringLiteral("recovery source already has a conflicting resolution"), false);
    }
    if (sourceState != QLatin1String("rejected") && sourceState != QLatin1String("refused")
        && sourceState != QLatin1String("pending"))
        return fail(QStringLiteral("recovery source is neither terminal nor dependency-blocked"), false);
    if (sourceBatchId == replacement.batchId)
        return fail(QStringLiteral("recovery replacement must have a fresh batch id"), false);

    query.prepare(QStringLiteral("SELECT conversation_id, operations FROM outgoing_batch "
                                 "WHERE actor = ? AND batch_id = ?"));
    query.addBindValue(actor.address);
    query.addBindValue(replacement.batchId);
    if (!query.exec())
        return fail(QStringLiteral("cannot check recovery replacement id: %1").arg(query.lastError().text()), true);
    if (query.next())
        return fail(QStringLiteral("recovery replacement batch id already exists"), false);

    query.prepare(QStringLiteral(
        "SELECT COALESCE(SUM(CASE WHEN state IN ('pending','in_flight') THEN 1 ELSE 0 END),0), "
        "COALESCE(SUM(CASE WHEN state IN ('pending','in_flight') THEN length(operations) ELSE 0 END),0) "
        "FROM outgoing_batch"));
    if (!query.exec() || !query.next())
        return fail(QStringLiteral("cannot measure outgoing queue quota: %1").arg(query.lastError().text()), true);
    if (query.value(0).toLongLong() >= kMaxPendingBatches
        || query.value(1).toLongLong() + operations.size() > kMaxQueueBytes)
        return fail(QStringLiteral("outgoing queue quota reached; recovery remains unsent"), false);

    query.prepare(QStringLiteral("SELECT COALESCE(MAX(created_at),0) FROM outgoing_batch"));
    if (!query.exec() || !query.next())
        return fail(QStringLiteral("cannot read outgoing batch order: %1").arg(query.lastError().text()), true);
    const qint64 createdAt = std::max(QDateTime::currentMSecsSinceEpoch(), query.value(0).toLongLong() + 1);
    query.prepare(QStringLiteral(
        "INSERT INTO outgoing_batch(actor,batch_id,conversation_id,created_at,operations,state,receipt) "
        "VALUES(?,?,?,?,?,'pending',NULL)"));
    query.addBindValue(actor.address);
    query.addBindValue(replacement.batchId);
    query.addBindValue(replacement.conversation.value);
    query.addBindValue(createdAt);
    query.addBindValue(operations);
    if (!query.exec())
        return fail(QStringLiteral("cannot persist recovery replacement: %1").arg(query.lastError().text()), true);

    query.prepare(QStringLiteral(
        "INSERT INTO outgoing_recovery_resolution(actor,source_batch_id,disposition,replacement_batch_id,resolved_at) "
        "VALUES(?,?,'replaced',?,?)"));
    query.addBindValue(actor.address);
    query.addBindValue(sourceBatchId);
    query.addBindValue(replacement.batchId);
    query.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!query.exec())
        return fail(QStringLiteral("cannot link recovery replacement: %1").arg(query.lastError().text()), true);
    if (!query.exec(QStringLiteral("COMMIT")))
        return fail(QStringLiteral("cannot commit recovery replacement: %1").arg(query.lastError().text()), true);
    m_error.clear();
    return std::nullopt;
}

std::optional<Failed> LocalStore::discardOutgoingRecovery(const Actor &actor,
                                                          const QString &sourceBatchId)
{
    if (!m_open || actor.isNull() || sourceBatchId.isEmpty()) {
        m_error = QStringLiteral("invalid outgoing recovery discard");
        return Failed{m_error, false};
    }
    const OutgoingBatchList priorRows = outgoingBatches(actor);
    if (const auto *failure = std::get_if<Failed>(&priorRows))
        return *failure;
    const auto &prior = std::get<QList<StoredOutgoingBatch>>(priorRows);
    const auto sourcePrior = std::find_if(prior.cbegin(), prior.cend(), [&](const auto &item) {
        return item.batch.batchId == sourceBatchId;
    });
    if (sourcePrior != prior.cend() && sourcePrior->recoveryDisposition) {
        if (*sourcePrior->recoveryDisposition == OutgoingRecoveryDisposition::Discarded)
            return std::nullopt;
        m_error = QStringLiteral("recovery source already has a conflicting resolution");
        return Failed{m_error, false};
    }
    const ConversationRecoveryItems visibleItems = conversationRecoveryItems(actor);
    if (const auto *failure = std::get_if<Failed>(&visibleItems))
        return *failure;
    const auto &items = std::get<QList<ConversationRecoveryItem>>(visibleItems);
    const auto sourceItem = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == sourceBatchId && item.state == RecoveryItemState::ActionRequired;
    });
    if (sourceItem == items.cend())
        return Failed{QStringLiteral("recovery item is not currently actionable"), false};
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot begin recovery discard: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason, bool retry) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return std::optional<Failed>{Failed{reason, retry}};
    };
    query.prepare(QStringLiteral(
        "SELECT b.state, r.disposition FROM outgoing_batch b LEFT JOIN outgoing_recovery_resolution r "
        "ON r.actor=b.actor AND r.source_batch_id=b.batch_id WHERE b.actor=? AND b.batch_id=?"));
    query.addBindValue(actor.address);
    query.addBindValue(sourceBatchId);
    if (!query.exec() || !query.next())
        return fail(QStringLiteral("recovery source batch is absent"), false);
    const QString state = query.value(0).toString();
    const QString oldDisposition = query.value(1).toString();
    if (oldDisposition == QLatin1String("discarded")) {
        if (!query.exec(QStringLiteral("COMMIT")))
            return fail(QStringLiteral("cannot commit repeated recovery discard"), true);
        m_error.clear();
        return std::nullopt;
    }
    if (!oldDisposition.isEmpty() || (state != QLatin1String("rejected")
                                      && state != QLatin1String("refused")
                                      && state != QLatin1String("pending")))
        return fail(QStringLiteral("recovery source is already resolved or not actionable"), false);
    query.prepare(QStringLiteral(
        "INSERT INTO outgoing_recovery_resolution(actor,source_batch_id,disposition,replacement_batch_id,resolved_at) "
        "VALUES(?,?,'discarded',NULL,?)"));
    query.addBindValue(actor.address);
    query.addBindValue(sourceBatchId);
    query.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!query.exec())
        return fail(QStringLiteral("cannot persist recovery discard: %1").arg(query.lastError().text()), true);
    if (!query.exec(QStringLiteral("COMMIT")))
        return fail(QStringLiteral("cannot commit recovery discard: %1").arg(query.lastError().text()), true);
    m_error.clear();
    return std::nullopt;
}

PendingOutgoingCount LocalStore::pendingOutgoingOperationCount(const Actor &actor) const
{
    if (!m_open || actor.isNull()) {
        m_error = QStringLiteral("invalid pending outgoing count request");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT operations FROM outgoing_batch WHERE actor = ? "
        "AND state IN ('pending', 'in_flight') ORDER BY created_at, batch_id COLLATE BINARY"));
    query.addBindValue(actor.address);
    if (!query.exec()) {
        m_error = QStringLiteral("cannot count pending outgoing operations: %1")
                      .arg(query.lastError().text());
        return Failed{m_error, true};
    }
    int count = 0;
    while (query.next()) {
        const auto operations = decodeOperationList(query.value(0).toByteArray());
        if (!operations || operations->size() > std::numeric_limits<int>::max() - count) {
            m_error = QStringLiteral("pending outgoing batch is corrupt or operation count overflows");
            return Failed{m_error, false};
        }
        count += operations->size();
    }
    m_error.clear();
    return count;
}

std::optional<Failed> LocalStore::markOutgoingInFlight(const Actor &actor, const QString &batchId)
{
    if (!m_open || actor.isNull() || batchId.isEmpty()) {
        m_error = QStringLiteral("invalid outgoing batch attempt");
        return Failed{m_error, false};
    }
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("UPDATE outgoing_batch SET state = 'in_flight' "
                                 "WHERE actor = ? AND batch_id = ? AND state IN ('pending', 'in_flight')"));
    query.addBindValue(actor.address);
    query.addBindValue(batchId);
    if (!query.exec() || query.numRowsAffected() != 1) {
        m_error = QStringLiteral("cannot mark outgoing batch in flight: %1")
                      .arg(query.lastError().text().isEmpty() ? QStringLiteral("batch is absent or terminal")
                                                              : query.lastError().text());
        return Failed{m_error, true};
    }
    m_error.clear();
    return std::nullopt;
}

std::optional<Failed> LocalStore::resolveOutgoingBatch(const Actor &actor,
                                                       const QString &batchId,
                                                       const QList<OperationOutcome> &outcomes)
{
    if (!m_open || actor.isNull() || batchId.isEmpty() || outcomes.isEmpty()) {
        m_error = QStringLiteral("invalid outgoing batch receipt");
        return Failed{m_error, false};
    }
    const QByteArray receipt = encodeOutcomes(outcomes);
    if (receipt.isEmpty()) {
        m_error = QStringLiteral("outgoing batch receipt cannot be encoded");
        return Failed{m_error, false};
    }
    QString state;
    if (std::any_of(outcomes.cbegin(), outcomes.cend(), [](const auto &o) { return std::holds_alternative<Failed>(o); }))
        state = QStringLiteral("pending");
    else if (std::all_of(outcomes.cbegin(), outcomes.cend(), [](const auto &o) { return std::holds_alternative<Applied>(o); }))
        state = QStringLiteral("applied");
    else if (std::any_of(outcomes.cbegin(), outcomes.cend(), [](const auto &o) { return std::holds_alternative<Rejected>(o); }))
        state = QStringLiteral("rejected");
    else
        state = QStringLiteral("refused");

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        m_error = QStringLiteral("cannot begin outgoing receipt transaction: %1").arg(query.lastError().text());
        return Failed{m_error, true};
    }
    const auto fail = [this, &query](const QString &reason, bool retry) {
        query.exec(QStringLiteral("ROLLBACK"));
        m_error = reason;
        return std::optional<Failed>{Failed{reason, retry}};
    };
    query.prepare(QStringLiteral("SELECT state, receipt, operations FROM outgoing_batch WHERE actor = ? AND batch_id = ?"));
    query.addBindValue(actor.address);
    query.addBindValue(batchId);
    if (!query.exec() || !query.next())
        return fail(QStringLiteral("outgoing batch receipt names no queued batch"), false);
    const QString oldState = query.value(0).toString();
    const QByteArray oldReceipt = query.value(1).toByteArray();
    if (oldState == QLatin1String("applied") || oldState == QLatin1String("rejected")
        || oldState == QLatin1String("refused")) {
        if (oldReceipt != receipt)
            return fail(QStringLiteral("conflicting terminal receipt for outgoing batch"), false);
        if (!query.exec(QStringLiteral("COMMIT")))
            return fail(QStringLiteral("cannot commit repeated outgoing receipt: %1").arg(query.lastError().text()), true);
        m_error.clear();
        return std::nullopt;
    }
    const auto operationList = decodeOperationList(query.value(2).toByteArray());
    if (!operationList || operationList->size() != outcomes.size())
        return fail(QStringLiteral("outgoing batch receipt count does not match its operations"), false);
    if (state == QLatin1String("pending")) {
        query.prepare(QStringLiteral("UPDATE outgoing_batch SET state = 'pending', receipt = NULL "
                                     "WHERE actor = ? AND batch_id = ?"));
        query.addBindValue(actor.address);
        query.addBindValue(batchId);
    } else {
        query.prepare(QStringLiteral("UPDATE outgoing_batch SET state = ?, receipt = ?, "
                                     "operations = CASE WHEN ? = 'applied' THEN X'' ELSE operations END "
                                     "WHERE actor = ? AND batch_id = ?"));
        query.addBindValue(state);
        query.addBindValue(receipt);
        query.addBindValue(state);
        query.addBindValue(actor.address);
        query.addBindValue(batchId);
    }
    if (!query.exec())
        return fail(QStringLiteral("cannot persist outgoing receipt: %1").arg(query.lastError().text()), true);
    if (!query.exec(QStringLiteral("COMMIT")))
        return fail(QStringLiteral("cannot commit outgoing receipt: %1").arg(query.lastError().text()), true);
    m_error.clear();
    return std::nullopt;
}

std::optional<Seq> LocalStore::lastSeen(const Actor &actor, const ConversationId &conversation) const
{
    // `m_error` is mutable because the read methods are const: a read that fails is
    // still a failure the caller must be able to see, and returning `std::nullopt`
    // cannot distinguish "no row" from "could not ask".
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT last_seen_seq FROM read_state WHERE actor = ?1 AND conversation_id = ?2"));
    query.addBindValue(actor.address);
    query.addBindValue(conversation.value);

    if (!query.exec()) {
        m_error = QStringLiteral("read_state SELECT failed: %1").arg(query.lastError().text());
        return std::nullopt;
    }
    // `next()` false and a failed `exec()` are different facts: the first means no
    // row, the second means we could not ask. Collapsing them would report "never
    // seen" for a broken query, and the conversation would look unread to a user
    // who has read all of it.
    if (!query.next())
        return std::nullopt;

    return Seq{query.value(0).toLongLong()};
}

bool LocalStore::markSeen(const Actor &actor, const ConversationId &conversation, Seq seq)
{
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);

    QSqlQuery read(db);
    read.prepare(QStringLiteral(
        "SELECT last_seen_seq FROM read_state WHERE actor = ?1 AND conversation_id = ?2"));
    read.addBindValue(actor.address);
    read.addBindValue(conversation.value);

    if (!read.exec()) {
        m_error = QStringLiteral("read_state SELECT failed: %1").arg(read.lastError().text());
        return false;
    }

    const bool exists = read.next();
    if (exists && read.value(0).toLongLong() >= seq.value) {
        // §6's monotonic rule. Not an error and not a report: re-reading an older
        // conversation is ordinary reading, and a cursor that moved backwards would
        // mark everything already read as unread again.
        m_error.clear();
        return true;
    }

    if (!db.transaction()) {
        m_error = QStringLiteral("read_state transaction failed: %1").arg(db.lastError().text());
        return false;
    }

    QSqlQuery write(db);
    // UPSERT rather than SELECT-then-INSERT/REPLACE. The read above is only used
    // for the monotonic check; the write is atomic, so two paths advancing the same
    // conversation cannot both decide to INSERT and one lose.
    // Each placeholder is bound separately. Reusing `?3` for the UPDATE would be
    // shorter and works in raw SQLite, but Qt counts *occurrences* of a numbered
    // parameter and reported "Parameter count mismatch" against three binds — so the
    // SQL says ?4 and the value is bound twice. Written this way deliberately so the
    // next reader does not "simplify" it back into a failure.
    write.prepare(QStringLiteral(
        "INSERT INTO read_state (actor, conversation_id, last_seen_seq) VALUES (?1, ?2, ?3)\n"
        "ON CONFLICT (actor, conversation_id) DO UPDATE SET last_seen_seq = ?4\n"
        "WHERE excluded.last_seen_seq > read_state.last_seen_seq"));
    write.addBindValue(actor.address);
    write.addBindValue(conversation.value);
    bindSeq(write, seq);
    bindSeq(write, seq);

    if (!write.exec()) {
        m_error = QStringLiteral("read_state UPSERT failed: %1").arg(write.lastError().text());
        db.rollback();
        return false;
    }
    if (!db.commit()) {
        m_error = QStringLiteral("read_state commit failed: %1").arg(db.lastError().text());
        db.rollback();
        return false;
    }

    m_error.clear();
    return true;
}

bool LocalStore::isArchivedIn(const Actor &actor, const ConversationId &conversation) const
{
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT archived FROM read_state WHERE actor = ?1 AND conversation_id = ?2"));
    query.addBindValue(actor.address);
    query.addBindValue(conversation.value);

    if (!query.exec()) {
        m_error = QStringLiteral("read_state archived SELECT failed: %1").arg(query.lastError().text());
        return false;
    }
    // No row means not archived, which is the definition rather than a default: an actor who has
    // never pressed Done has not filed anything away. The failure case is the one that reports
    // itself, through `m_error`, because returning `false` for "could not ask" and "not
    // archived" are the same answer and only one of them is true.
    if (!query.next())
        return false;

    return query.value(0).toLongLong() != 0;
}

bool LocalStore::markDone(const Actor &actor, const ConversationId &conversation, Seq visible)
{
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);

    if (!db.transaction()) {
        m_error = QStringLiteral("read_state transaction failed: %1").arg(db.lastError().text());
        return false;
    }

    // One statement, both facts. `archived` and the cursor are written together or not at all,
    // because "filed away but still showing as unread" and "caught up but still in the Inbox"
    // are both states a user cannot act on: one hides a wave they want, the other nags them
    // about a wave they filed.
    //
    // The cursor advances monotonically exactly as `markSeen` does, and the way that is written
    // took two attempts and a look at real SQLite. `markSeen` uses
    // `DO UPDATE SET last_seen_seq = ?4 WHERE excluded.last_seen_seq > read_state.last_seen_seq`,
    // and copying that here **silently dropped the archive**: SQLite's `ON CONFLICT ... WHERE`
    // filters the whole update, not individual assignments, so a Done issued against a stale view
    // of a conversation whose cursor had already moved on was discarded entirely. The wave stayed
    // in the Inbox and nothing said so. `doneIsMonotonicAndIdempotent` caught it by asserting
    // both halves of the outcome.
    //
    // So the conditional moved into the assignment: `MAX(current, excluded)` for the cursor,
    // unconditional for the flag. Verified against real SQLite in all four cases — stale Done,
    // fresh Done, and the INSERT path for a conversation with no row at all.
    QSqlQuery write(db);
    write.prepare(QStringLiteral(
        "INSERT INTO read_state (actor, conversation_id, last_seen_seq, archived)\n"
        "VALUES (?1, ?2, ?3, 1)\n"
        "ON CONFLICT (actor, conversation_id) DO UPDATE SET\n"
        "    last_seen_seq = MAX(read_state.last_seen_seq, excluded.last_seen_seq),\n"
        "    archived = 1"));
    // One bind per placeholder. `markSeen` needs two because it reuses the value on both sides
    // of a `WHERE`; here `MAX` reads the excluded value from the row being upserted, so a second
    // bind would be a parameter-count mismatch rather than a redundancy.
    write.addBindValue(actor.address);
    write.addBindValue(conversation.value);
    bindSeq(write, visible);

    if (!write.exec()) {
        m_error = QStringLiteral("read_state done UPSERT failed: %1").arg(write.lastError().text());
        db.rollback();
        return false;
    }
    if (!db.commit()) {
        m_error = QStringLiteral("read_state commit failed: %1").arg(db.lastError().text());
        db.rollback();
        return false;
    }

    m_error.clear();
    return true;
}

bool LocalStore::isUnreadIn(const Actor &actor, const ConversationId &conversation, Seq visible) const
{
    // §6: unread means `visible_seq > last_seen_event_seq`. Written as the negation
    // of "seen up to the high-water mark" so a `last_seen_seq` *above* the visible
    // mark reads as seen, which §6 explicitly requires — that state is legal and
    // means the actor saw events an ACL change later removed from their view.
    const std::optional<Seq> seen = lastSeen(actor, conversation);
    if (!seen.has_value())
        return visible.value > NoSeq.value;

    return seen->value < visible.value;
}

} // namespace Wave
