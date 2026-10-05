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
    if (!Schema::applyDdl(query, Schema::localDbDdl())) {
        return Failed{QStringLiteral("cannot apply local.db schema to %1: %2")
                          .arg(m_path, query.lastError().text()),
                      false};
    }

    // Read state is disposable, so there is no migration to preserve and no
    // `user_version` gate: a future version of this file either understands the
    // rows or recreates the table. Recording the version anyway, so a *newer* build's
    // file is refused rather than silently misread.
    if (!query.exec(QStringLiteral("PRAGMA user_version = 1"))) {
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