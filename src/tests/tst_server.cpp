// SPDX-License-Identifier: GPL-3.0-or-later
//
// T-201 — the server skeleton: users, sessions, and a registry derived from the log.
//
// Every test here builds a real `server.db` (and a real `wave.db` where the registry needs
// one). Nothing is stubbed, and the point of several of these tests is a property you cannot
// see from the API at all: what is *on disk*. A credential store that hashes correctly in
// memory and writes a plaintext column is green here and worthless in production, so the
// hash and the session table are read back out of the file.

#include "wave/Bind.h"
#include "wave/EventStore.h"
#include "wave/ConversationWriter.h"
#include "wave/LocalTransport.h"
#include "wave/server/ConversationRegistry.h"
#include "wave/server/UserStore.h"

#include <QDateTime>
#include <QFile>
#include <QDir>
#include <QObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include <cstdio>

using namespace Wave;

namespace
{

const QString kPassword = QStringLiteral("correct-horse-battery-staple");
const QString kOther = QStringLiteral("a-different-password");

/// A scratch directory, the store under test, and enough of a log for the registry.
///
/// Both stores are opened **here**. The first version opened only the log, and four tests
/// then failed on `createUser` returning nothing — which was the fixture's fault and read,
/// at a glance, like `createUser` being broken.
struct Fixture
{
    QTemporaryDir dir;
    EventStore store;
    LocalTransport transport;
    ConversationWriter writer;
    Server::UserStore users;
    /// One second connection for the whole fixture, so a test can read the file the way a
    /// thief would — with SQL and no help from the class that wrote it.
    ///
    /// Opened once and **never removed**. The first version opened a connection per
    /// `rawQuery()` call and dropped it immediately, which is Qt's "connection is still in
    /// use" hazard: the driver is torn down under a live `QSqlQuery` and the heap is
    /// corrupted. `ONBOARDING.md` § Traps, and I walked into it again anyway.
    QSqlDatabase raw;

    explicit Fixture(const QString &logName = QStringLiteral("wave.db"))
        : dir()
        , store(dir.filePath(logName))
        , transport(store)
        , writer(&transport)
        , users(dir.path())
    {
        const auto storeFailure = store.open();
        if (storeFailure.has_value())
            qFatal("cannot open the log: %s", qPrintable(storeFailure->reason));
        const Actor clinton{QStringLiteral("clinton@waves.local")};
        transport.setActor(clinton);
        writer.setActor(clinton);

        const auto usersFailure = users.open();
        if (usersFailure.has_value())
            qFatal("cannot open server.db: %s", qPrintable(usersFailure->reason));

        static int counter = 0;
        raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                        QStringLiteral("tst-server-raw-%1").arg(++counter));
        raw.setDatabaseName(users.path());
        raw.open();
    }

    QSqlQuery rawQuery() const { return QSqlQuery(raw); }
};

QString cell(QSqlQuery &query)
{
    return query.next() ? query.value(0).toString() : QString();
}

} // namespace

class TestServer : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // --- users ---
    void createsAUserAndFindsItAgain();
    void refusesToCreateTheSameUserTwiceAndKeepsTheFirstPassword();
    void theStoredHashIsArgon2idAndCarriesNoPlaintext();
    void anUnknownUserIsRefusedExactlyLikeAWrongPassword();

    // --- sessions ---
    void loginIssuesATokenStoredOnlyAsADigest();
    void aTokenResolvesToItsUser();
    void anExpiredTokenIsRefused();
    void aDisabledUserCannotLogInAndTheirTokenStopsResolving();
    void revokingATokenStopsItWorking();
    void revokeAllForStopsEverySessionForThatUser();
    void purgeExpiredRemovesOnlyExpiredRows();

    // --- the registry, which is derived and not stored ---
    void theRegistryFindsAConversationInTheLogAndNothingElse();
    void theRegistryHasNoTableOfItsOwnToDisagreeWith();
    void serverDbVersionOneMigrationPreservesHumanCredentials();
    void aNewerServerDbIsRefusedRatherThanDowngraded();

    // --- the edges ---
    void anEmptyPasswordIsRefused();
    void anOpenFailureIsDiagnosed();
};

// ---------------------------------------------------------------------------
// Users
// ---------------------------------------------------------------------------

void TestServer::createsAUserAndFindsItAgain()
{
    Fixture fixture;
    QVERIFY(fixture.users.isOpen());

    const auto outcome = fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                                  QStringLiteral("Clinton"), kPassword);
    QCOMPARE(outcome, std::optional<Server::UserCreation>(Server::UserCreation::Created));

    const auto found = fixture.users.user(Actor{QStringLiteral("clinton@waves.local")});
    QVERIFY2(found.has_value(), "the user was created and cannot be read back");
    QCOMPARE(found->displayName, QStringLiteral("Clinton"));
    QVERIFY2(!found->disabled, "a user created here is enabled, so a read-back saying otherwise is "
                               "a bug in the write or the read");

    QVERIFY(!fixture.users.user(Actor{QStringLiteral("nobody@waves.local")}).has_value());
}

void TestServer::refusesToCreateTheSameUserTwiceAndKeepsTheFirstPassword()
{
    Fixture fixture;

    QCOMPARE(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                      QStringLiteral("Clinton"), kPassword),
             std::optional<Server::UserCreation>(Server::UserCreation::Created));
    QCOMPARE(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                      QStringLiteral("Impostor"), kOther),
             std::optional<Server::UserCreation>(Server::UserCreation::AlreadyExists));

    // The duplicate must have changed *nothing*. An `INSERT OR IGNORE` that updated the
    // display name would leave a user whose row says one thing and whose credential says
    // another, and the display name is what an operator reads.
    const auto found = fixture.users.user(Actor{QStringLiteral("clinton@waves.local")});
    QVERIFY(found.has_value());
    QCOMPARE(found->displayName, QStringLiteral("Clinton"));
    QVERIFY2(fixture.users.verifyPassword(Actor{QStringLiteral("clinton@waves.local")}, kPassword),
             "the original password stopped working after a duplicate create, so the second call "
             "wrote something");
    QVERIFY2(!fixture.users.verifyPassword(Actor{QStringLiteral("clinton@waves.local")}, kOther),
             "the rejected create's password works, so it was not rejected");
}

void TestServer::theStoredHashIsArgon2idAndCarriesNoPlaintext()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());

    // Read back with plain SQL. `bindText`, because the first version passed a raw `?` with
    // nothing bound and Qt reported "cannot read the user table" — which looks exactly like a
    // storage bug and is not one.
    QSqlQuery query = fixture.rawQuery();
    query.prepare(QStringLiteral("SELECT password_hash FROM user WHERE address = ?"));
    bindText(query, QStringLiteral("clinton@waves.local"));
    QVERIFY2(query.exec(), qPrintable(QStringLiteral("cannot read the user table back out of the "
                                                      "file: %1 — the storage claim is untested")
                                          .arg(query.lastError().text())));

    const QString hash = cell(query);

    QVERIFY2(hash.startsWith(QStringLiteral("$argon2id$")),
             qPrintable(QStringLiteral("the stored hash is '%1', which is not an argon2id encoded "
                                       "hash — if this is QCryptographicHash then a stolen "
                                       "server.db can be cracked at billions of guesses a second")
                            .arg(hash.left(24))));
    // The parameters travel with the hash, which is what lets the work factor be raised
    // later without invalidating anybody's password.
    QVERIFY2(hash.contains(QStringLiteral("m=65536")) && hash.contains(QStringLiteral("t=3")),
             qPrintable(QStringLiteral("the encoded hash carries no cost parameters ('%1'), so it "
                                       "cannot be re-hashed with a stronger one later")
                            .arg(hash)));
    QVERIFY2(!hash.contains(kPassword) && !hash.contains(QStringLiteral("horse")),
             "the plaintext password appears inside the stored hash");
}

void TestServer::anUnknownUserIsRefusedExactlyLikeAWrongPassword()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());

    // Three causes, one answer. Anything that tells them apart — a distinct error, a
    // different return type, a measurable pause — is an account-existence oracle, and at
    // stage 2 that is a real leak rather than a theoretical one.
    const bool wrongPassword = fixture.users.verifyPassword(
        Actor{QStringLiteral("clinton@waves.local")}, kOther);
    const bool unknownUser = fixture.users.verifyPassword(
        Actor{QStringLiteral("nobody@waves.local")}, kPassword);
    QCOMPARE(wrongPassword, unknownUser);
    QVERIFY2(!wrongPassword,
             "a wrong password verified, so the comparison is not actually reading the hash");
}

// ---------------------------------------------------------------------------
// Sessions
// ---------------------------------------------------------------------------

void TestServer::loginIssuesATokenStoredOnlyAsADigest()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());

    const auto session = fixture.users.login(Actor{QStringLiteral("clinton@waves.local")},
                                             kPassword, std::chrono::hours(1));
    QVERIFY2(session.has_value(),
             qPrintable(QStringLiteral("a correct password did not open a session: %1")
                            .arg(fixture.users.lastError())));
    QCOMPARE(session->token.size(), 32);
    QVERIFY2(session->expiresAt > qint64(QDateTime::currentSecsSinceEpoch()),
             "the session is issued already expired, which would make every later check pass "
             "vacuously");

    QSqlQuery query = fixture.rawQuery();
    QVERIFY(query.exec(QStringLiteral("SELECT token_hash FROM session")));
    const QString stored = cell(query);

    QCOMPARE(stored.size(), 64); // SHA-256, hex.
    QVERIFY2(!stored.contains(QString::fromLatin1(session->token.toHex())),
             "the token itself is in the session table, so a copy of server.db is a list of "
             "live logins");
    QVERIFY2(stored != QString::fromLatin1(session->token.toHex()),
             "the token is stored verbatim under the column name token_hash");
}

void TestServer::aTokenResolvesToItsUser()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());
    const auto session = fixture.users.login(Actor{QStringLiteral("clinton@waves.local")},
                                             kPassword, std::chrono::hours(1));
    QVERIFY(session.has_value());

    QCOMPARE(fixture.users.actorForToken(session->token),
             std::optional<Actor>(Actor{QStringLiteral("clinton@waves.local")}));
    QVERIFY2(!fixture.users.actorForToken(QByteArray(32, 'x')).has_value(),
             "a token nobody issued resolved to a user, so the lookup is not checking the digest");
    QVERIFY2(!fixture.users.actorForToken(QByteArray()).has_value(),
             "an empty token resolved, which would be a way in with no credential at all");
}

void TestServer::anExpiredTokenIsRefused()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());

    // Issued with one second of life, then aged out of the table directly. Sleeping would
    // test the clock rather than the check, and a test that sleeps is a test that is slow
    // when it fails.
    const auto session = fixture.users.login(Actor{QStringLiteral("clinton@waves.local")},
                                             kPassword, std::chrono::seconds(1));
    QVERIFY(session.has_value());

    QSqlQuery query = fixture.rawQuery();
    QVERIFY(query.exec(QStringLiteral("UPDATE session SET expires_at = 1 WHERE token_hash = "
                                      "(SELECT token_hash FROM session LIMIT 1)")));
    QVERIFY2(!fixture.users.actorForToken(session->token).has_value(),
             "a token past its expiry still resolved to a user, so expiry is not enforced on "
             "the read path");

    // A session issued with no life at all is refused rather than silently useless: "logged
    // in" with a token that is already dead is the hardest kind of failure to diagnose.
    QVERIFY(!fixture.users.login(Actor{QStringLiteral("clinton@waves.local")}, kPassword,
                                 std::chrono::seconds(0))
                 .has_value());
}

void TestServer::aDisabledUserCannotLogInAndTheirTokenStopsResolving()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());
    const auto session = fixture.users.login(Actor{QStringLiteral("clinton@waves.local")},
                                             kPassword, std::chrono::hours(1));
    QVERIFY(session.has_value());
    QVERIFY(fixture.users.actorForToken(session->token).has_value());

    QSqlQuery query = fixture.rawQuery();
    query.prepare(QStringLiteral("UPDATE user SET disabled = 1 WHERE address = ?"));
    bindText(query, QStringLiteral("clinton@waves.local"));
    QVERIFY2(query.exec(), qPrintable(QStringLiteral("cannot disable the user: %1")
                                          .arg(query.lastError().text())));
    QVERIFY2(!fixture.users.actorForToken(session->token).has_value(),
             "a token still resolves after its user was disabled, so disabling an account does "
             "not end its sessions");

    QVERIFY2(!fixture.users.login(Actor{QStringLiteral("clinton@waves.local")}, kPassword,
                                  std::chrono::hours(1))
                 .has_value(),
             "a disabled user logged in again, so `disabled` is only a label on a row");
}

void TestServer::revokingATokenStopsItWorking()
{
    Fixture fixture;
    QVERIFY(fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                     QStringLiteral("Clinton"), kPassword)
                .has_value());
    const auto session = fixture.users.login(Actor{QStringLiteral("clinton@waves.local")},
                                             kPassword, std::chrono::hours(1));
    QVERIFY(session.has_value());

    QVERIFY(fixture.users.revokeToken(session->token));
    QVERIFY2(!fixture.users.actorForToken(session->token).has_value(),
             "the token still resolves after being revoked");
    QVERIFY2(!fixture.users.revokeToken(session->token),
             "revoking the same token twice reported a change, so `revokeToken` cannot be used "
             "to tell whether a token was live");
}

void TestServer::revokeAllForStopsEverySessionForThatUser()
{
    Fixture fixture;
    const Actor clinton{QStringLiteral("clinton@waves.local")};
    const Actor sam{QStringLiteral("sam@waves.local")};
    QVERIFY(fixture.users.createUser(clinton, QStringLiteral("Clinton"), kPassword).has_value());
    QVERIFY(fixture.users.createUser(sam, QStringLiteral("Sam"), kOther).has_value());

    const auto clintonsFirst = fixture.users.login(clinton, kPassword, std::chrono::hours(1));
    const auto clintonsSecond = fixture.users.login(clinton, kPassword, std::chrono::hours(1));
    const auto sams = fixture.users.login(sam, kOther, std::chrono::hours(1));
    QVERIFY(clintonsFirst.has_value() && clintonsSecond.has_value() && sams.has_value());
    // Two tokens for one user, so "revoke everything" has more than one row to remove.
    QVERIFY2(clintonsFirst->token != clintonsSecond->token,
             "two logins returned the same token, so revoking one would have revoked both and "
             "the count below would prove nothing");

    QCOMPARE(fixture.users.revokeAllFor(clinton), 2);
    QVERIFY2(!fixture.users.actorForToken(clintonsFirst->token).has_value()
                 && !fixture.users.actorForToken(clintonsSecond->token).has_value(),
             "a revoked user's token still works");
    QVERIFY2(fixture.users.actorForToken(sams->token).has_value(),
             "revoking clinton's sessions took out sam's as well, so the delete is not keyed by "
             "user");
}

void TestServer::purgeExpiredRemovesOnlyExpiredRows()
{
    Fixture fixture;
    const Actor clinton{QStringLiteral("clinton@waves.local")};
    QVERIFY(fixture.users.createUser(clinton, QStringLiteral("Clinton"), kPassword).has_value());
    const auto live = fixture.users.login(clinton, kPassword, std::chrono::hours(1));
    const auto doomed = fixture.users.login(clinton, kPassword, std::chrono::seconds(1));
    QVERIFY(live.has_value() && doomed.has_value());

    // **Only the short-lived one** is aged out. The first version aged every session in the
    // table — which was all of them, because there was only one — so the live token died with
    // the expired one and the test's own precondition was false.
    QSqlQuery age = fixture.rawQuery();
    // Targeted at the doomed session's *own* expiry value. The second version used
    // `expires_at > 2 AND expires_at < now`, which matches nothing: a session with a
    // one-second life expires in the future, so it is never `< now`. The third silently
    // aged nothing and the purge then reported 0 — which reads as a purge bug.
    age.prepare(QStringLiteral("UPDATE session SET expires_at = 1 WHERE expires_at = ?"));
    bindInt64(age, doomed->expiresAt);
    QVERIFY2(age.exec(), qPrintable(QStringLiteral("cannot age the session: %1")
                                        .arg(age.lastError().text())));

    QCOMPARE(fixture.users.purgeExpired(QDateTime::currentSecsSinceEpoch()), 1);
    QVERIFY2(fixture.users.actorForToken(live->token).has_value(),
             "purging expired rows removed a live session too, so the comparison is not against "
             "the current time");
    QVERIFY2(!fixture.users.actorForToken(doomed->token).has_value(),
             "the aged session still resolves after being purged");
}

// ---------------------------------------------------------------------------
// The registry, which is derived and not stored
// ---------------------------------------------------------------------------

void TestServer::theRegistryFindsAConversationInTheLogAndNothingElse()
{
    Fixture fixture;
    Server::ConversationRegistry registry(fixture.store);

    QVERIFY2(registry.all().isEmpty(),
             "a log with no events reported a conversation, so the registry is not reading the log");
    QVERIFY2(!registry.hosts(ConversationId{QStringLiteral("%1@waves.local")
                                               .arg(QStringLiteral("0").rightJustified(32, QLatin1Char('0')))}),
             "a conversation that does not exist reported as hosted");

    const auto wave = fixture.writer.createConversation(Host{QStringLiteral("waves.local")},
                                                       QStringLiteral("Registry"));
    QVERIFY2(wave.has_value(), "cannot create a conversation, so the rest of this tests nothing");

    QCOMPARE(registry.all().size(), 1);
    QVERIFY(registry.hosts(*wave));
    const auto found = registry.find(*wave);
    QVERIFY(found.has_value());
    QCOMPARE(found->id, *wave);
    QCOMPARE(found->committed, Seq{1});
}

void TestServer::theRegistryHasNoTableOfItsOwnToDisagreeWith()
{
    Fixture fixture;
    QVERIFY(fixture.writer.createConversation(Host{QStringLiteral("waves.local")},
                                              QStringLiteral("Registry"))
                .has_value());

    QSqlQuery query = fixture.rawQuery();
    QVERIFY(query.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type = 'table'")));
    QStringList tables;
    while (query.next())
        tables.append(query.value(0).toString());
    tables.sort();

    // The whole argument for deriving the registry is that it cannot disagree with the log.
    // A table would be a second source of truth, and the failure it permits is a
    // conversation that exists for the server and for nobody else — an authorisation bug
    // wearing the costume of a cache.
    QVERIFY2(!tables.contains(QStringLiteral("conversation")),
             "server.db must not acquire an independent conversation registry table");
    QCOMPARE(tables, (QStringList{QStringLiteral("robot_credential"),
                                  QStringLiteral("robot_credential_audit"),
                                  QStringLiteral("robot_credential_conversation"),
                                  QStringLiteral("robot_credential_operation"),
                                  QStringLiteral("session"), QStringLiteral("user")}));
}

void TestServer::aNewerServerDbIsRefusedRatherThanDowngraded()
{
    // A file written by a future build, carrying a version this one has never heard of.
    {
        Fixture seed;
        QVERIFY(seed.users.open() == std::nullopt);
    }
    {
        const QTemporaryDir dir;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                        QStringLiteral("tst-server-future"));
            db.setDatabaseName(dir.filePath(QStringLiteral("server.db")));
            QVERIFY(db.open());
            QSqlQuery create(db);
            QVERIFY(create.exec(QStringLiteral("CREATE TABLE user (address TEXT PRIMARY KEY) STRICT")));
            create.finish();
            QVERIFY(create.exec(QStringLiteral("PRAGMA user_version = 9999")));
            create.finish();
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("tst-server-future"));

        QFile beforeFile(dir.filePath(QStringLiteral("server.db")));
        QVERIFY2(beforeFile.open(QIODevice::ReadOnly), qPrintable(beforeFile.errorString()));
        const QByteArray before = beforeFile.readAll();
        beforeFile.close();

        {
            Server::UserStore future(dir.path());
            const auto failure = future.open();
            QVERIFY2(failure.has_value(),
                     "a server.db stamped with a future user_version was opened, so this build would "
                     "be reading a credential table whose columns it does not know");
            QVERIFY2(future.lastError().contains(QStringLiteral("9999")),
                     qPrintable(QStringLiteral("the refusal does not name the version it refused: %1")
                                    .arg(future.lastError())));
        }
        QFile afterFile(dir.filePath(QStringLiteral("server.db")));
        QVERIFY2(afterFile.open(QIODevice::ReadOnly), qPrintable(afterFile.errorString()));
        QVERIFY2(afterFile.readAll() == before,
                 "refusing future server.db must not add tables or change its journal mode");
    }
}

void TestServer::serverDbVersionOneMigrationPreservesHumanCredentials()
{
    const QTemporaryDir directory;
    const Actor alice{QStringLiteral("alice@waves.local")};
    const QString password = QStringLiteral("version-one-human-password");
    {
        Server::UserStore baseline(directory.path());
        QVERIFY2(!baseline.open(), qPrintable(baseline.lastError()));
        QVERIFY2(baseline.createUser(alice, QStringLiteral("Alice"), password).has_value(),
                 "baseline user fixture must be created");
    }

    QString originalHash;
    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                        QStringLiteral("tst-server-v1-migration"));
        legacy.setDatabaseName(directory.filePath(QStringLiteral("server.db")));
        QVERIFY2(legacy.open(), qPrintable(legacy.lastError().text()));
        {
            QSqlQuery query(legacy);
            QVERIFY2(query.exec(QStringLiteral("SELECT password_hash FROM user WHERE address='alice@waves.local'")),
                     qPrintable(query.lastError().text()));
            QVERIFY(query.next());
            originalHash = query.value(0).toString();
            QVERIFY(!originalHash.isEmpty());
            QVERIFY(query.exec(QStringLiteral("DROP TABLE robot_credential_audit")));
            QVERIFY(query.exec(QStringLiteral("DROP TABLE robot_credential_operation")));
            QVERIFY(query.exec(QStringLiteral("DROP TABLE robot_credential_conversation")));
            QVERIFY(query.exec(QStringLiteral("DROP TABLE robot_credential")));
            QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=1")));
        }
        legacy.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("tst-server-v1-migration"));

    {
        Server::UserStore upgraded(directory.path());
        const auto failure = upgraded.open();
        QVERIFY2(!failure.has_value(),
                 qPrintable(QStringLiteral("version-1 server.db did not migrate: %1")
                                .arg(failure ? failure->reason : QString())));
        QVERIFY2(upgraded.verifyPassword(alice, password),
                 "the migrated server.db did not preserve the human password hash");
        QVERIFY2(upgraded.login(alice, password, std::chrono::seconds{60}).has_value(),
                 "the migrated human credential could not issue a session");
    }

    {
        QSqlDatabase check = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                       QStringLiteral("tst-server-v1-check"));
        check.setDatabaseName(directory.filePath(QStringLiteral("server.db")));
        QVERIFY2(check.open(), qPrintable(check.lastError().text()));
        QSqlQuery query(check);
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), Server::UserStore::kServerDbVersion);
        QVERIFY(query.exec(QStringLiteral("SELECT password_hash FROM user WHERE address='alice@waves.local'")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), originalHash);
        check.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("tst-server-v1-check"));
}

void TestServer::anEmptyPasswordIsRefused()
{
    Fixture fixture;
    QVERIFY2(!fixture.users.createUser(Actor{QStringLiteral("clinton@waves.local")},
                                      QStringLiteral("Clinton"), QString())
                 .has_value(),
             "an account was created with no password, which is an account nobody can use and "
             "one a credential-stuffing list would find first");
    QVERIFY(!fixture.users.user(Actor{QStringLiteral("clinton@waves.local")}).has_value());

    QVERIFY2(!fixture.users.createUser(Actor(), QStringLiteral("Nobody"), kPassword).has_value(),
             "a user was created with no address, which every other query then has to defend "
             "against");
}

void TestServer::anOpenFailureIsDiagnosed()
{
    const QTemporaryDir dir;
    // A directory that does not exist. `UserStore` does not create it, for the same reason
    // `LocalStore` does not: where the installation lives is the program's decision.
    Server::UserStore missing(dir.filePath(QStringLiteral("not-here")));

    const auto failure = missing.open();
    QVERIFY2(failure.has_value(), "opening a store under a missing directory reported success");
    QVERIFY2(missing.lastError().contains(missing.path()),
             qPrintable(QStringLiteral("the diagnosis does not name the path: '%1'")
                            .arg(missing.lastError())));
    QVERIFY2(!missing.verifyPassword(Actor{QStringLiteral("clinton@waves.local")}, kPassword),
             "a store that failed to open verified a password, so a caller cannot tell a refused "
             "credential from an absent database");
}

QTEST_MAIN(TestServer)
#include "tst_server.moc"
