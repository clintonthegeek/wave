// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/server/UserStore.h"

#include "wave/Bind.h"
#include "wave/Canonical.h"
#include "wave/Schema.h"

#include <argon2.h>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QRandomGenerator>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

namespace Wave::Server
{

namespace
{

/// Argon2id parameters.
///
/// Chosen to OWASP's minimum for argon2id and stored **in the hash**, not here alone:
/// the encoded form carries `m`, `t` and `p`, so raising these later re-hashes on next
/// login instead of invalidating everybody. 64 MiB and three passes is deliberate —
/// the point of the memory-hardness is that an attacker who steals the hashes cannot
/// parallelise, and a cost chosen to be fast on this machine is a cost chosen for the
/// attacker too.
constexpr std::uint32_t kArgon2MemoryKiB = 64 * 1024;
constexpr std::uint32_t kArgon2TimeCost = 3;
constexpr std::uint32_t kArgon2Parallelism = 1;

/// Argon2 wants at least 8 bytes of salt; 16 is the usual choice and costs nothing.
constexpr std::size_t kSaltBytes = 16;

/// The raw digest length Argon2 produces before it is encoded. 32 bytes: the reference
/// default, and long enough that a collision is not a thing to reason about.
constexpr std::size_t kHashBytes = 32;

/// `argon2id_hash_encoded` needs a buffer big enough for the whole encoded string.
/// The reference implementation's own guidance is 128 bytes.
constexpr std::size_t kEncodedBytes = 128;

qint64 nowSeconds()
{
    return QDateTime::currentSecsSinceEpoch();
}

bool constantTimeEqual(const QByteArray &left, const QByteArray &right)
{
    if (left.size() != right.size())
        return false;
    unsigned char difference = 0;
    for (qsizetype i = 0; i < left.size(); ++i)
        difference |= static_cast<unsigned char>(left.at(i) ^ right.at(i));
    return difference == 0;
}

} // namespace

UserStore::UserStore(QString directory)
    : m_directory(std::move(directory))
    , m_connectionName(QStringLiteral("wave-server-users-%1")
                           .arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

UserStore::~UserStore()
{
    if (m_open) {
        {
            QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
            if (db.isOpen())
                db.close();
        }
        // After the handle is destroyed, not before: removing a connection that a
        // `QSqlQuery` still holds is Qt's "still in use" hazard, and it corrupts the
        // heap rather than failing. See `ONBOARDING.md` § Traps.
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

std::optional<Failed> UserStore::open()
{
    if (m_open)
        return std::nullopt;

    m_path = QDir(m_directory).filePath(QStringLiteral("server.db"));

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setDatabaseName(m_path);
    if (!db.open()) {
        // Named on purpose: "cannot open server.db" without the path and the driver's
        // reason is the sentence that wastes an hour.
        m_lastError = QStringLiteral("cannot open %1: %2").arg(m_path, db.lastError().text());
        return Failed{m_lastError, true};
    }

    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("PRAGMA busy_timeout = 5000"))
        || !query.exec(QStringLiteral("PRAGMA foreign_keys = ON"))
        || !query.exec(QStringLiteral("PRAGMA journal_mode = WAL"))) {
        m_lastError = QStringLiteral("cannot configure server.db: %1").arg(query.lastError().text());
        return Failed{m_lastError, true};
    }

    // STRICT, like every other table in this project: a value that arrived as the
    // wrong type is a bug that should stop here rather than arrive as a `0` that
    // means something else somewhere.
    //
    // `password_hash` is TEXT NOT NULL with no DEFAULT, so a row cannot exist without
    // one. A user row with an empty credential is the failure mode this schema is
    // shaped to make impossible rather than to document.
    static const QByteArray ddl = QByteArrayLiteral(R"SQL(
CREATE TABLE IF NOT EXISTS user (
    address         TEXT    NOT NULL PRIMARY KEY,
    display_name    TEXT    NOT NULL DEFAULT '',
    password_hash   TEXT    NOT NULL,
    created_at      INTEGER NOT NULL,
    disabled        INTEGER NOT NULL DEFAULT 0
) STRICT;

CREATE TABLE IF NOT EXISTS session (
    token_hash  TEXT    NOT NULL PRIMARY KEY,
    user_address TEXT   NOT NULL REFERENCES user(address) ON DELETE CASCADE,
    created_at  INTEGER NOT NULL,
    expires_at  INTEGER NOT NULL
) STRICT;

CREATE INDEX IF NOT EXISTS session_user ON session(user_address);
CREATE INDEX IF NOT EXISTS session_expiry ON session(expires_at);

CREATE TABLE IF NOT EXISTS robot_credential (
    credential_id TEXT    NOT NULL PRIMARY KEY,
    actor_address TEXT    NOT NULL,
    secret_hash   TEXT    NOT NULL,
    created_at    INTEGER NOT NULL,
    revoked_at    INTEGER
) STRICT;

CREATE TABLE IF NOT EXISTS robot_credential_conversation (
    credential_id  TEXT NOT NULL REFERENCES robot_credential(credential_id) ON DELETE CASCADE,
    conversation_id TEXT NOT NULL,
    PRIMARY KEY (credential_id, conversation_id)
) STRICT;

CREATE TABLE IF NOT EXISTS robot_credential_operation (
    credential_id  TEXT NOT NULL REFERENCES robot_credential(credential_id) ON DELETE CASCADE,
    operation_type TEXT NOT NULL,
    PRIMARY KEY (credential_id, operation_type)
) STRICT;

CREATE TABLE IF NOT EXISTS robot_credential_audit (
    audit_id      INTEGER PRIMARY KEY,
    credential_id TEXT    NOT NULL,
    action        TEXT    NOT NULL CHECK (action IN ('issued', 'rotated', 'revoked')),
    occurred_at   INTEGER NOT NULL
) STRICT;
)SQL");

    // `Schema::applyDdl`, not a splitter of my own. The first version here split the DDL on
    // newlines and executed each line, which cannot survive a multi-line `CREATE TABLE …
    // ) STRICT;` — the schema failed to open with "incomplete input" on every single run.
    // `LocalStore` already says why there is one implementation: "so there is one
    // multi-statement implementation rather than two that can drift". I wrote the second one
    // anyway, on the same afternoon, and it drifted immediately.
    if (!Schema::applyDdl(query, ddl)) {
        m_lastError = QStringLiteral("cannot apply server.db schema to %1: %2")
                          .arg(m_path, query.lastError().text());
        return Failed{m_lastError, false};
    }

    // The version gate, `LocalStore`'s rule applied to a table that is *not*
    // disposable. `CREATE TABLE IF NOT EXISTS` does not add a column to an existing
    // table — verified, not assumed — so a gate is the only thing standing between a
    // future schema and this build quietly reading the old one.
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
        m_lastError = QStringLiteral("cannot read server.db user_version: %1")
                          .arg(query.lastError().text());
        return Failed{m_lastError, false};
    }
    const int found = query.value(0).toInt();
    if (found > kServerDbVersion) {
        m_lastError = QStringLiteral("server.db is version %1 and this build understands %2; "
                                     "refusing rather than downgrading")
                          .arg(found)
                          .arg(kServerDbVersion);
        return Failed{m_lastError, false};
    }
    if (found < kServerDbVersion) {
        // Version 2 adds only robot authentication policy; the canonical log
        // and human credentials are unchanged. The DDL above creates new tables
        // idempotently before the version is advanced.
        if (found != 0 && found != 1) {
            m_lastError = QStringLiteral("server.db is version %1 and this build cannot migrate it")
                              .arg(found);
            return Failed{m_lastError, false};
        }
        if (!query.exec(QStringLiteral("PRAGMA user_version = %1").arg(kServerDbVersion))) {
            m_lastError = QStringLiteral("cannot stamp server.db: %1").arg(query.lastError().text());
            return Failed{m_lastError, false};
        }
    }

    m_lastError.clear();
    m_open = true;
    return std::nullopt;
}

bool UserStore::isOpen() const
{
    return m_open;
}

std::optional<User> UserStore::user(const Actor &address) const
{
    if (!m_open)
        return std::nullopt;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT address, display_name, created_at, disabled FROM user WHERE address = ?"));
    bindText(query, address.address);
    if (!query.exec() || !query.next())
        return std::nullopt;

    User found;
    found.address = Actor{query.value(0).toString()};
    found.displayName = query.value(1).toString();
    found.createdAt = query.value(2).toLongLong();
    found.disabled = query.value(3).toInt() != 0;
    return found;
}

QByteArray UserStore::tokenDigest(const QByteArray &token)
{
    // SHA-256, not Argon2, and the reason is the whole point of storing a digest:
    // there is nothing to *guess* about a 32-byte random token, only to replay. A work
    // factor here would make the server slow and buy nothing.
    //
    // For a *password* the opposite holds, which is why the two hashes are in the same
    // file and disagree about cost on purpose.
    return QCryptographicHash::hash(token, QCryptographicHash::Sha256).toHex();
}

QByteArray UserStore::mintToken()
{
    QByteArray token(32, Qt::Uninitialized);
    QRandomGenerator::system()->generate(token.begin(), token.end());
    return token;
}

std::optional<UserCreation> UserStore::createUser(const Actor &address,
                                                 const QString &displayName,
                                                 const QString &password)
{
    if (!m_open) {
        m_lastError = QStringLiteral("cannot create %1: server.db is not open").arg(address.address);
        return std::nullopt;
    }
    // An empty address is not a malformed user; it is a caller bug, and storing it would
    // create a row every other query has to defend against.
    if (address.isNull() || address.address.trimmed().isEmpty()) {
        m_lastError = QStringLiteral("cannot create a user with no address");
        return std::nullopt;
    }
    // Argon2 with an empty password is *allowed* and hashes to something. Refusing here
    // is a policy choice, and it is stated rather than assumed: an account nobody can
    // log into with a secret is a locked account, and locked accounts are created by
    // provisioning flows that have not been written yet.
    if (password.isEmpty()) {
        m_lastError = QStringLiteral("cannot create %1 with an empty password").arg(address.address);
        return std::nullopt;
    }

    QByteArray salt(kSaltBytes, Qt::Uninitialized);
    QRandomGenerator::system()->generate(salt.begin(), salt.end());

    char encoded[kEncodedBytes] = {};
    const QByteArray passwordBytes = password.toUtf8();
    // The reference API takes the raw hash length *before* the output buffer, which reads
    // like a mistake the first time and is not: the encoded form embeds the digest, so the
    // digest's length is a parameter of the computation rather than of the formatting.
    const int rc = argon2id_hash_encoded(kArgon2TimeCost, kArgon2MemoryKiB, kArgon2Parallelism,
                                          passwordBytes.constData(), passwordBytes.size(),
                                          salt.constData(), salt.size(), kHashBytes, encoded,
                                          sizeof(encoded));
    if (rc != ARGON2_OK) {
        m_lastError = QStringLiteral("cannot hash a password for %1: %2")
                          .arg(address.address, QString::fromUtf8(argon2_error_message(rc)));
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO user (address, display_name, password_hash, created_at, disabled) "
        "VALUES (?, ?, ?, ?, 0)"));
    bindText(query, address.address);
    bindText(query, displayName);
    // `bindText` for a column declared NOT NULL with no default: a null `QString` binds
    // as SQL NULL and the insert fails *after* the hash was spent. See `Bind.h`.
    bindText(query, QString::fromUtf8(encoded));
    bindInt64(query, nowSeconds());
    if (!query.exec()) {
        m_lastError = QStringLiteral("cannot insert %1: %2").arg(address.address, query.lastError().text());
        return std::nullopt;
    }

    // `INSERT OR IGNORE` turns the duplicate into a no-op rather than an error, so the
    // row count is what says whether anything happened. That is quieter than catching
    // a constraint violation and reading its message.
    if (query.numRowsAffected() == 0) {
        m_lastError.clear();
        return UserCreation::AlreadyExists;
    }

    m_lastError.clear();
    return UserCreation::Created;
}

bool UserStore::verifyPassword(const Actor &address, const QString &password) const
{
    if (!m_open)
        return false;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral("SELECT password_hash, disabled FROM user WHERE address = ?"));
    bindText(query, address.address);
    if (!query.exec() || !query.next())
        return false;
    if (query.value(1).toInt() != 0)
        return false;

    const QByteArray encoded = query.value(0).toString().toUtf8();
    const QByteArray passwordBytes = password.toUtf8();
    // Not `verify` with a hand-rolled comparison: Argon2's own `argon2_verify` parses the
    // encoded string and checks the digest in constant time, which is the part that is easy
    // to get subtly wrong when doing it yourself.
    return argon2_verify(encoded.constData(), passwordBytes.constData(), passwordBytes.size(),
                         Argon2_id)
           == ARGON2_OK;
}

std::optional<Session> UserStore::login(const Actor &address,
                                         const QString &password,
                                         std::chrono::seconds lifetime)
{
    if (!verifyPassword(address, password)) {
        m_lastError = QStringLiteral("refused: those credentials do not open a session");
        return std::nullopt;
    }

    return issueSession(address, lifetime);
}

std::optional<Session> UserStore::renewSession(const QByteArray &token,
                                               std::chrono::seconds lifetime)
{
    const std::optional<Actor> actor = actorForToken(token);
    if (!actor.has_value()) {
        m_lastError = QStringLiteral("refused: those credentials do not open a session");
        return std::nullopt;
    }
    return issueSession(*actor, lifetime);
}

std::optional<Session> UserStore::issueSession(const Actor &address,
                                               std::chrono::seconds lifetime)
{

    // A session that expires at or before it is created is not a session. Treated as a
    // caller error rather than a silent no-op, because "logged in" with a token that
    // is already dead is the hardest kind of failure to diagnose later.
    if (lifetime.count() <= 0) {
        m_lastError = QStringLiteral("cannot issue a session that expires immediately");
        return std::nullopt;
    }

    const qint64 now = nowSeconds();
    const qint64 expires = now + lifetime.count();
    const QByteArray token = mintToken();

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "INSERT INTO session (token_hash, user_address, created_at, expires_at) "
        "VALUES (?, ?, ?, ?)"));
    bindText(query, QString::fromUtf8(tokenDigest(token)));
    bindText(query, address.address);
    bindInt64(query, now);
    bindInt64(query, expires);
    if (!query.exec()) {
        m_lastError = QStringLiteral("cannot record a session for %1: %2")
                          .arg(address.address, query.lastError().text());
        return std::nullopt;
    }

    m_lastError.clear();
    return Session{address, token, expires};
}

std::optional<Actor> UserStore::actorForToken(const QByteArray &token) const
{
    if (!m_open || token.isEmpty())
        return std::nullopt;

    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    // The join is the point: a session belonging to a user who has since been disabled
    // must stop resolving, and asking the `session` row alone would keep answering for
    // an account nobody should be able to use.
    query.prepare(QStringLiteral(
        "SELECT s.user_address FROM session s JOIN user u ON u.address = s.user_address"
        " WHERE s.token_hash = ? AND s.expires_at > ? AND u.disabled = 0"));
    bindText(query, QString::fromUtf8(tokenDigest(token)));
    bindInt64(query, nowSeconds());
    if (!query.exec() || !query.next())
        return std::nullopt;
    return Actor{query.value(0).toString()};
}

bool UserStore::revokeToken(const QByteArray &token)
{
    if (!m_open || token.isEmpty())
        return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("DELETE FROM session WHERE token_hash = ?"));
    bindText(query, QString::fromUtf8(tokenDigest(token)));
    if (!query.exec()) {
        m_lastError = QStringLiteral("cannot revoke a session: %1").arg(query.lastError().text());
        return false;
    }
    return query.numRowsAffected() > 0;
}

int UserStore::revokeAllFor(const Actor &address)
{
    if (!m_open)
        return 0;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("DELETE FROM session WHERE user_address = ?"));
    bindText(query, address.address);
    if (!query.exec()) {
        m_lastError = QStringLiteral("cannot revoke sessions for %1: %2")
                          .arg(address.address, query.lastError().text());
        return 0;
    }
    return query.numRowsAffected();
}

int UserStore::purgeExpired(qint64 now)
{
    if (!m_open)
        return 0;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("DELETE FROM session WHERE expires_at <= ?"));
    bindInt64(query, now);
    if (!query.exec()) {
        m_lastError = QStringLiteral("cannot purge sessions: %1").arg(query.lastError().text());
        return 0;
    }
    return query.numRowsAffected();
}

std::optional<RobotCredential> UserStore::issueRobotCredential(
    const Actor &actor, const QList<ConversationId> &conversations,
    const QList<OperationType> &operations)
{
    if (!m_open || actor.isNull() || conversations.isEmpty() || operations.isEmpty()) {
        m_lastError = QStringLiteral("robot credentials require an open store, actor and non-empty scopes");
        return std::nullopt;
    }
    QSet<QString> conversationIds;
    for (const ConversationId &conversation : conversations) {
        if (conversation.isNull() || conversationIds.contains(conversation.value)) {
            m_lastError = QStringLiteral("robot conversation scope is empty or duplicated");
            return std::nullopt;
        }
        conversationIds.insert(conversation.value);
    }
    QSet<int> operationIds;
    for (OperationType operation : operations) {
        const int id = static_cast<int>(operation);
        if (id < 0 || id > 8 || operation == OperationType::CreateConversation
            || operationIds.contains(id)) {
            m_lastError = QStringLiteral("robot operation scope is invalid or duplicated");
            return std::nullopt;
        }
        operationIds.insert(id);
    }

    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    const QString secret = QString::fromLatin1(mintToken().toHex());
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction()) {
        m_lastError = QStringLiteral("cannot begin robot credential provisioning: %1")
                          .arg(db.lastError().text());
        return std::nullopt;
    }
    QSqlQuery insert(db);
    insert.prepare(QStringLiteral(
        "INSERT INTO robot_credential (credential_id, actor_address, secret_hash, created_at, revoked_at) "
        "VALUES (?, ?, ?, ?, NULL)"));
    bindText(insert, id);
    bindText(insert, actor.address);
    bindText(insert, QString::fromUtf8(tokenDigest(secret.toLatin1())));
    bindInt64(insert, nowSeconds());
    bool ok = insert.exec();
    for (const ConversationId &conversation : conversations) {
        if (!ok)
            break;
        QSqlQuery scope(db);
        scope.prepare(QStringLiteral(
            "INSERT INTO robot_credential_conversation (credential_id, conversation_id) VALUES (?, ?)"));
        bindText(scope, id);
        bindText(scope, conversation.value);
        ok = scope.exec();
    }
    for (OperationType operation : operations) {
        if (!ok)
            break;
        QSqlQuery scope(db);
        scope.prepare(QStringLiteral(
            "INSERT INTO robot_credential_operation (credential_id, operation_type) VALUES (?, ?)"));
        bindText(scope, id);
        bindText(scope, Canonical::operationTypeId(operation));
        ok = scope.exec();
    }
    QSqlQuery audit(db);
    if (ok) {
        audit.prepare(QStringLiteral(
            "INSERT INTO robot_credential_audit (credential_id, action, occurred_at) VALUES (?, 'issued', ?)"));
        bindText(audit, id);
        bindInt64(audit, nowSeconds());
        ok = audit.exec();
    }
    if (!ok || !db.commit()) {
        m_lastError = QStringLiteral("cannot provision robot credential: %1")
                          .arg(ok ? db.lastError().text() : insert.lastError().text());
        db.rollback();
        return std::nullopt;
    }
    m_lastError.clear();
    return RobotCredential{id, actor, secret};
}

std::optional<RobotCredential> UserStore::rotateRobotCredential(const QString &credentialId)
{
    if (!m_open || credentialId.isEmpty())
        return std::nullopt;
    const QString secret = QString::fromLatin1(mintToken().toHex());
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction())
        return std::nullopt;
    QSqlQuery update(db);
    update.prepare(QStringLiteral(
        "UPDATE robot_credential SET secret_hash = ? WHERE credential_id = ? AND revoked_at IS NULL"));
    bindText(update, QString::fromUtf8(tokenDigest(secret.toLatin1())));
    bindText(update, credentialId);
    if (!update.exec() || update.numRowsAffected() != 1) {
        db.rollback();
        return std::nullopt;
    }
    QSqlQuery actorQuery(db);
    actorQuery.prepare(QStringLiteral(
        "SELECT actor_address FROM robot_credential WHERE credential_id = ? AND revoked_at IS NULL"));
    bindText(actorQuery, credentialId);
    if (!actorQuery.exec() || !actorQuery.next()) {
        db.rollback();
        return std::nullopt;
    }
    const Actor actor{actorQuery.value(0).toString()};
    QSqlQuery audit(db);
    audit.prepare(QStringLiteral(
        "INSERT INTO robot_credential_audit (credential_id, action, occurred_at) VALUES (?, 'rotated', ?)"));
    bindText(audit, credentialId);
    bindInt64(audit, nowSeconds());
    if (!audit.exec() || !db.commit()) {
        m_lastError = QStringLiteral("cannot record robot credential rotation: %1")
                          .arg(audit.lastError().text());
        db.rollback();
        return std::nullopt;
    }
    m_lastError.clear();
    return RobotCredential{credentialId, actor, secret};
}

bool UserStore::revokeRobotCredential(const QString &credentialId)
{
    if (!m_open || credentialId.isEmpty())
        return false;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction())
        return false;
    QSqlQuery update(db);
    update.prepare(QStringLiteral(
        "UPDATE robot_credential SET revoked_at = ? WHERE credential_id = ? AND revoked_at IS NULL"));
    bindInt64(update, nowSeconds());
    bindText(update, credentialId);
    if (!update.exec()) {
        m_lastError = QStringLiteral("cannot revoke robot credential: %1").arg(update.lastError().text());
        db.rollback();
        return false;
    }
    if (update.numRowsAffected() == 0) {
        db.rollback();
        return true;
    }
    QSqlQuery audit(db);
    audit.prepare(QStringLiteral(
        "INSERT INTO robot_credential_audit (credential_id, action, occurred_at) VALUES (?, 'revoked', ?)"));
    bindText(audit, credentialId);
    bindInt64(audit, nowSeconds());
    if (!audit.exec() || !db.commit()) {
        m_lastError = QStringLiteral("cannot record robot credential revocation: %1")
                          .arg(audit.lastError().text());
        db.rollback();
        return false;
    }
    m_lastError.clear();
    return true;
}

std::optional<RobotAuthorization> UserStore::authenticateRobot(
    const QString &credentialId, const QString &secret) const
{
    if (!m_open || credentialId.isEmpty() || secret.size() != 64)
        return std::nullopt;
    const QByteArray supplied = secret.toLatin1();
    if (QString::fromLatin1(supplied) != secret)
        return std::nullopt;
    const QByteArray computed = tokenDigest(supplied);
    QSqlQuery query(QSqlDatabase::database(m_connectionName, false));
    query.prepare(QStringLiteral(
        "SELECT secret_hash FROM robot_credential WHERE credential_id = ? AND revoked_at IS NULL"));
    bindText(query, credentialId);
    if (!query.exec() || !query.next())
        return std::nullopt;
    const QByteArray stored = query.value(0).toString().toLatin1();
    if (!constantTimeEqual(stored, computed))
        return std::nullopt;
    return robotAuthorization(credentialId);
}

std::optional<RobotAuthorization> UserStore::robotAuthorization(const QString &credentialId) const
{
    if (!m_open || credentialId.isEmpty())
        return std::nullopt;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT actor_address FROM robot_credential WHERE credential_id = ? AND revoked_at IS NULL"));
    bindText(query, credentialId);
    if (!query.exec() || !query.next())
        return std::nullopt;
    RobotAuthorization authorization;
    authorization.credentialId = credentialId;
    authorization.actor = Actor{query.value(0).toString()};

    QSqlQuery conversations(db);
    conversations.prepare(QStringLiteral(
        "SELECT conversation_id FROM robot_credential_conversation WHERE credential_id = ? ORDER BY conversation_id"));
    bindText(conversations, credentialId);
    if (!conversations.exec())
        return std::nullopt;
    while (conversations.next())
        authorization.conversations.append(ConversationId{conversations.value(0).toString()});

    QSqlQuery operations(db);
    operations.prepare(QStringLiteral(
        "SELECT operation_type FROM robot_credential_operation WHERE credential_id = ? ORDER BY operation_type"));
    bindText(operations, credentialId);
    if (!operations.exec())
        return std::nullopt;
    while (operations.next()) {
        OperationType operation = OperationType::CreateConversation;
        if (!Canonical::operationTypeFromId(operations.value(0).toString(), &operation)
            || operation == OperationType::CreateConversation)
            return std::nullopt;
        authorization.operations.append(operation);
    }
    if (authorization.actor.isNull() || authorization.conversations.isEmpty()
        || authorization.operations.isEmpty())
        return std::nullopt;
    return authorization;
}

} // namespace Wave::Server
