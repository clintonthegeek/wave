// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/LocalStore.h"

#include "wave/Bind.h"
#include "wave/Schema.h"

#include <QDir>
#include <QSqlError>
#include <QSqlQuery>

#include <atomic>

namespace Wave
{

namespace
{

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
        || !query.exec(QStringLiteral("PRAGMA foreign_keys = ON"))
        || !query.exec(QStringLiteral("PRAGMA journal_mode = WAL"))) {
        return Failed{QStringLiteral("cannot configure local.db: %1").arg(query.lastError().text()), true};
    }

    // §2's DDL, applied by the same splitter `EventStore` uses so there is one
    // multi-statement implementation rather than two that can drift.
    //
    // Applied *before* the version gate, and that order is deliberate. A fresh file has
    // `user_version = 0` and no tables, so a gate that ran first would see version 0 and
    // have to decide what version 0 means; applying the DDL first means a fresh file is
    // created already at the current shape and the gate below only ever has to reason about
    // files somebody else wrote.
    if (!Schema::applyDdl(query, Schema::localDbDdl())) {
        return Failed{QStringLiteral("cannot apply local.db schema to %1: %2")
                          .arg(m_path, query.lastError().text()),
                      false};
    }

    // The version gate, replacing the stamp that used to run on every open.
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

    if (!hasColumn(query, QStringLiteral("read_state"), QStringLiteral("archived"))) {
        // A `NOT NULL` added column is legal in SQLite when it carries a `DEFAULT`, so the
        // constraint is kept rather than relaxed to a nullable flag nobody would remember to
        // check. `DEFAULT 0` is also what makes every existing row *not archived*, which is
        // the correct answer for a device that has never had a Done button.
        if (!query.exec(QStringLiteral(
                "ALTER TABLE read_state ADD COLUMN archived INTEGER NOT NULL DEFAULT 0"))) {
            return Failed{QStringLiteral("cannot add read_state.archived to %1: %2")
                              .arg(m_path, query.lastError().text()),
                          false};
        }
    }

    if (version != Schema::kLocalDbVersion
        && !query.exec(QStringLiteral("PRAGMA user_version = %1").arg(Schema::kLocalDbVersion))) {
        return Failed{QStringLiteral("cannot stamp local.db version: %1").arg(query.lastError().text()), false};
    }

    m_open = true;
    m_error.clear();
    return std::nullopt;
}

bool LocalStore::isOpen() const
{
    return m_open;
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