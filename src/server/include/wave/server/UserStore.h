// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Refusal.h"
#include "wave/Operation.h"
#include "wave/Types.h"

#include <QByteArray>
#include <QSqlDatabase>
#include <QString>

#include <chrono>
#include <optional>
#include <QList>

namespace Wave::Server
{

/// What the server knows about a user. Not a `ConversationView` participant and not
/// an ACL: a login.
struct User
{
    Actor address;
    QString displayName;
    qint64 createdAt = 0;
    bool disabled = false;

    friend bool operator==(const User &, const User &) = default;
};

/// A session, as **the holder of the token** knows it.
///
/// `token` is returned exactly once, by `login`, and is stored nowhere: the row in
/// `session` holds `SHA-256(token)`. So this struct is the only place a live token
/// exists in the process, and a struct that could be re-read from the database
/// would quietly undo that.
struct Session
{
    Actor user;
    QByteArray token;
    qint64 expiresAt = 0;

    friend bool operator==(const Session &, const Session &) = default;
};

/// One-time provisioning result. `secret` is returned only from issue/rotate;
/// the database retains its digest and later reads cannot recover it.
struct RobotCredential
{
    QString id;
    Actor actor;
    QString secret;
};

/// Current service authorization loaded from the credential store. It contains
/// no secret and is re-read before every submission so revocation and scope
/// changes apply to already-connected peers.
struct RobotAuthorization
{
    QString credentialId;
    Actor actor;
    QList<ConversationId> conversations;
    QList<OperationType> operations;
};

/// The one outcome `createUser` has that is not a failure.
enum class UserCreation {
    Created,
    AlreadyExists,
};

/// `server.db`: users, password hashes and sessions. **Not** the event log, and the
/// separation is the point — see the plan.
///
/// ## Why a different file from `wave.db`
///
/// The log is append-only, hash-chained, and `tst_eventlog` assumes its tables are
/// only ever appended to. This table set is the opposite: sessions expire, users get
/// disabled, display names change. Putting the two in one file would put mutable rows
/// in a file whose integrity argument is about immutability, and it would make "drop
/// every session" and "reset the log" the same operation, which they must never be —
/// the second one destroys history and the first one is a Tuesday.
///
/// ## Why this is not `Wave::LocalStore`
///
/// `LocalStore` is per-*device* and disposable by design (§6: read state is never
/// federated, and a reinstall legitimately marks everything unread again). User
/// credentials are the opposite of disposable and strictly shared. Putting them in
/// the same class would invite exactly the reasoning that produced
/// `CREATE TABLE IF NOT EXISTS` as a migration, so they are a separate type with a
/// separate file.
///
/// ## Passwords
///
/// Argon2id, via the system `libargon2`, stored in its standard encoded form — which
/// carries the parameters, so the work factor can be raised later without
/// invalidating anybody's password. Not `QCryptographicHash`: that is a fast hash,
/// the wrong tool for a guessable secret, and the most common way a password store
/// gets cracked.
class UserStore
{
public:
    /// `directory` must already exist. Same rule as `LocalStore`, and for the same
    /// reason: where the installation lives is `main.cpp`'s decision.
    explicit UserStore(QString directory);
    ~UserStore();

    UserStore(const UserStore &) = delete;
    UserStore &operator=(const UserStore &) = delete;

    /// Opens/creates `server.db`, applies the DDL and gates on `user_version`.
    ///
    /// Empty on success. `lastError()` says why otherwise — an open failure that
    /// reports only "failed" costs an hour every time.
    std::optional<Failed> open();

    bool isOpen() const;
    QString path() const { return m_path; }
    QString lastError() const { return m_lastError; }

    /// Creates a user. `AlreadyExists` for a duplicate address, and `std::nullopt`
    /// for a failure the caller must hear about.
    ///
    /// `Rejected` is *not* used here and neither is `Refusal`, on purpose: those are
    /// §7.3's answers for operations inside a batch, and provisioning a login is not
    /// one. `Rejected::AlreadyExists` would have been a protocol amendment to express
    /// a fact about this table.
    std::optional<UserCreation> createUser(const Actor &address,
                                           const QString &displayName,
                                           const QString &password);

    /// The user, or nothing. A disabled user is still returned: `disabled` is a
    /// fact about the account, and pretending the row is gone would make "disabled"
    /// and "never existed" the same answer to a caller deciding what to say.
    std::optional<User> user(const Actor &address) const;

    /// Checks `password` against the stored hash.
    ///
    /// **False for an unknown user, a disabled one, and a wrong password** — one
    /// answer for three causes, deliberately. Any difference would let a caller (or
    /// a timing difference) enumerate accounts. The distinction belongs in the
    /// server's log, not in this return value.
    bool verifyPassword(const Actor &address, const QString &password) const;

    /// Verifies a password and issues a session, in one step.
    ///
    /// `std::nullopt` covers a wrong password, an unknown user, a disabled account and
    /// a database failure, for the same reason `verifyPassword` does not distinguish
    /// them. The token is 32 bytes of `QRandomGenerator`; only `SHA-256` of it is
    /// stored, so a copy of `server.db` grants nothing.
    std::optional<Session> login(const Actor &address,
                                 const QString &password,
                                 std::chrono::seconds lifetime);

    /// Resolves a live bearer token and issues its replacement session without
    /// requiring the password again.
    std::optional<Session> renewSession(const QByteArray &token,
                                        std::chrono::seconds lifetime);

    /// The user a bearer token belongs to, or nothing when the token is unknown,
    /// expired, or belongs to a user who has since been disabled.
    std::optional<Actor> actorForToken(const QByteArray &token) const;

    /// Revokes one session. True when a row went, false when the token was unknown —
    /// revoking a token twice is not an error.
    bool revokeToken(const QByteArray &token);

    /// Revokes every session for a user. The count, so a caller can say something.
    int revokeAllFor(const Actor &address);

    /// Deletes expired rows. Housekeeping, not security: an expired token is refused
    /// by `actorForToken` whether or not this has run.
    int purgeExpired(qint64 now);

    /// Provisions a robot identity and explicit, non-empty allowlists. Create
    /// conversation is excluded because credentials cannot confer ownership.
    std::optional<RobotCredential> issueRobotCredential(
        const Actor &actor, const QList<ConversationId> &conversations,
        const QList<OperationType> &operations);
    /// Rotates an active credential's secret without changing its actor or scope.
    std::optional<RobotCredential> rotateRobotCredential(const QString &credentialId);
    /// Revokes immediately. Repeating revocation is a successful no-op.
    bool revokeRobotCredential(const QString &credentialId);
    /// Authenticates a first-frame secret, returning identity and current scope.
    std::optional<RobotAuthorization> authenticateRobot(const QString &credentialId,
                                                        const QString &secret) const;
    /// Re-reads active identity and scope for an authenticated socket submission.
    std::optional<RobotAuthorization> robotAuthorization(const QString &credentialId) const;

    /// The `user_version` this build writes and the newest it will open. A file
    /// stamped higher is **refused**, not downgraded: a server that silently read an
    /// older shape of the credential table would be deciding that the extra columns
    /// did not matter, and whether they matter is not this build's call.
    static constexpr int kServerDbVersion = 2;

private:
    /// `SHA-256(token)`, hex. One place, because the login path and the verify path
    /// must not be able to disagree about what is stored — and if they ever did, every
    /// session would simply stop working with no error anywhere.
    static QByteArray tokenDigest(const QByteArray &token);

    /// 32 bytes from `QRandomGenerator`, which seeds itself from the OS.
    static QByteArray mintToken();

    std::optional<Session> issueSession(const Actor &address,
                                        std::chrono::seconds lifetime);

    QString m_directory;
    QString m_path;
    QString m_connectionName;
    QString m_lastError;
    bool m_open = false;
};

} // namespace Wave::Server
