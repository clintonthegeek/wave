// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/DraftCoalescer.h"
#include "wave/Inverter.h"
#include "wave/LocalTransport.h"
#include "wave/Schema.h"
#include "wave/WholeDocumentDocument.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QProcess>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <cstdio>
#include <memory>

using namespace Wave;
namespace
{
const Actor Alice{QStringLiteral("alice@example.net")};
const Actor Bob{QStringLiteral("bob@example.net")};
const ThreadId Root{QStringLiteral("root")};
ConversationId conversation(int n) { return {QString(32, QChar('0' + n)) + QStringLiteral("@example.net")}; }
BlockId block(int n)
{
    return {QStringLiteral("00000000-0000-4000-8000-%1").arg(n, 12, 10, QLatin1Char('0'))};
}
Operation create(int n)
{
    return CreateConversation{conversation(n), Host{QStringLiteral("example.net")}, QStringLiteral("title"),
                              std::nullopt};
}
Operation insert(int n, std::optional<BlockId> anchor = {})
{
    InsertBlock value;
    value.block = block(n);
    value.body = QStringLiteral("body");
    value.anchorBlock = anchor;
    if (!anchor)
        value.parentThread = Root;
    return value;
}
QList<OperationOutcome> submit(LocalTransport &transport, const OperationBatch &batch)
{
    QList<OperationOutcome> result;
    auto connection = QObject::connect(&transport, &WaveTransport::batchResolved,
                                       [&](auto, auto, const auto &outcomes) { result = outcomes; });
    transport.submit(batch);
    QObject::disconnect(connection);
    return result;
}
} // namespace

class Foundation : public QObject
{
    Q_OBJECT
  private:
    QTemporaryDir directory;
    QString path;
    std::unique_ptr<EventStore> store;
    std::unique_ptr<LocalTransport> transport;
    void open()
    {
        store = std::make_unique<EventStore>(path);
        const auto error = store->open();
        QVERIFY2(!error, error ? qPrintable(error->reason) : "store must open");
        transport = std::make_unique<LocalTransport>(*store);
        transport->setActor(Alice);
    }
    void close()
    {
        transport.reset();
        store.reset();
    }
    QList<OperationOutcome> send(const QList<Operation> &operations, int n = 1)
    {
        return submit(*transport, OperationBatch::create(conversation(n), operations));
    }
    void apply(const QList<Operation> &operations, int n = 1)
    {
        const auto outcomes = send(operations, n);
        QCOMPARE(outcomes.size(), operations.size());
        for (const auto &outcome : outcomes)
            QVERIFY2(std::holds_alternative<Applied>(outcome), "fixture operation must commit");
    }
    ProjectionState state(int n = 1)
    {
        return ConversationProjection::replayTo(*store, conversation(n), store->lastSeq(conversation(n)));
    }
    qint64 count(const QString &table, int n = 1)
    {
        QSqlQuery query(transport->connection());
        query.prepare(QStringLiteral("SELECT count(*) FROM %1 WHERE conversation_id = ?").arg(table));
        query.addBindValue(conversation(n).value);
        if (!query.exec() || !query.next())
        {
            QTest::qFail(qPrintable(query.lastError().text()), __FILE__, __LINE__);
            return -1;
        }
        return query.value(0).toLongLong();
    }
    void sql(const QString &statement)
    {
        QSqlQuery query(transport->connection());
        QVERIFY2(query.exec(statement), qPrintable(query.lastError().text()));
    }
    InversionOutcome undoLast()
    {
        const auto event = store->eventAt(conversation(1), store->lastSeq(conversation(1)));
        if (!event)
        {
            QTest::qFail("subject event must exist", __FILE__, __LINE__);
            return {};
        }
        return Inverter::invert(*event, *store);
    }
  private slots:
    void init()
    {
        path = directory.filePath(QUuid::createUuid().toString() + QStringLiteral(".db"));
        open();
        apply({create(1), insert(1), insert(2), insert(3)});
    }
    void cleanup() { close(); }
    void conversationsHaveIndependentRootThreads()
    {
        apply({create(2), insert(4)}, 2);
        QCOMPARE(count(QStringLiteral("thread")), 1);
        QCOMPARE(count(QStringLiteral("thread"), 2), 1);
        apply({RenameConversation{QStringLiteral("first")}});
        QCOMPARE(count(QStringLiteral("block"), 2), 1);
        QCOMPARE(state(2).title, QStringLiteral("title"));
    }
    void scopedRebuildPreservesOtherConversation()
    {
        apply({create(2), insert(4)}, 2);
        const auto otherState = state(2);
        const auto hash = store->historyHashAt(conversation(2), store->lastSeq(conversation(2)));
        auto &projection = transport->projectionFor(conversation(1));
        QVERIFY2(projection.rebuild(*store, conversation(1)), qPrintable(projection.lastError()));
        QCOMPARE(count(QStringLiteral("block"), 2), 1);
        QCOMPARE(count(QStringLiteral("thread"), 2), 1);
        QCOMPARE(state(2), otherState);
        QCOMPARE(store->historyHashAt(conversation(2), store->lastSeq(conversation(2))), hash);
        QCOMPARE(store->committedSeq(conversation(2)), Seq{2});
    }
    void startupRepairsDroppedProjectionTables()
    {
        apply({create(2), insert(4)}, 2);
        const auto hash = store->historyHashAt(conversation(1), store->lastSeq(conversation(1)));
        sql(QStringLiteral("DROP VIEW thread_order"));
        for (const auto &table : ConversationProjection::projectionTables())
            sql(QStringLiteral("DROP TABLE %1").arg(QString::fromUtf8(table)));
        QCOMPARE(store->committedSeq(conversation(1)), Seq{4});
        close();
        open();
        QCOMPARE(count(QStringLiteral("block")), 3);
        QCOMPARE(count(QStringLiteral("block"), 2), 1);
        QCOMPARE(store->historyHashAt(conversation(1), store->lastSeq(conversation(1))), hash);
        apply({RenameConversation{QStringLiteral("recovered")}}, 2);
        QCOMPARE(count(QStringLiteral("block"), 2), 1);
    }
    void legacySchemaUpgradePreservesHistoryAndReceipts()
    {
        apply({create(2), insert(4)}, 2);
        const auto batch =
            OperationBatch::create(conversation(1), {RenameConversation{QStringLiteral("legacy")}});
        const auto original = submit(*transport, batch);
        const auto hash = store->historyHashAt(conversation(1), store->lastSeq(conversation(1)));
        sql(QStringLiteral("CREATE TABLE legacy_batch (actor TEXT NOT NULL, batch_id TEXT NOT "
                           "NULL, received_at INTEGER NOT NULL, first_seq INTEGER NOT NULL, "
                           "last_seq INTEGER NOT NULL, outcome TEXT NOT NULL, PRIMARY "
                           "KEY(actor,batch_id)) STRICT"));
        sql(QStringLiteral("INSERT INTO legacy_batch SELECT "
                           "actor,batch_id,received_at,first_seq,last_seq,outcome "
                           "FROM applied_batch"));
        sql(QStringLiteral("DROP TABLE applied_batch"));
        sql(QStringLiteral("ALTER TABLE legacy_batch RENAME TO applied_batch"));
        sql(QStringLiteral("DROP TABLE thread"));
        sql(QStringLiteral("CREATE TABLE thread (thread_id TEXT PRIMARY KEY, "
                           "conversation_id TEXT NOT NULL, anchor_block_id TEXT, "
                           "created_seq INTEGER NOT NULL) STRICT"));
        // These tables are the version-1 shape described by the schema history:
        // globally keyed threads and receipts without final result fields.
        sql(QStringLiteral("PRAGMA user_version=1"));
        close();
        open();
        QCOMPARE(count(QStringLiteral("thread")), 1);
        QCOMPARE(count(QStringLiteral("thread"), 2), 1);
        QCOMPARE(store->historyHashAt(conversation(1), store->lastSeq(conversation(1))), hash);
        QCOMPARE(submit(*transport, batch), original);
        QVERIFY2(!store->historyBreakpoint(conversation(1)), "upgrade must preserve verifiable history");
    }
    void versionZeroWaveDbAdvancesToCurrentSchema()
    {
        QTemporaryDir legacyDirectory;
        QVERIFY2(legacyDirectory.isValid(), "version-zero fixture directory must exist");
        const QString legacyPath = legacyDirectory.filePath(QStringLiteral("wave.db"));
        {
            QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                              QStringLiteral("foundation-wave-v0"));
            legacy.setDatabaseName(legacyPath);
            QVERIFY2(legacy.open(), qPrintable(legacy.lastError().text()));
            QSqlQuery query(legacy);
            QVERIFY2(query.exec(QStringLiteral("PRAGMA user_version=0")),
                     qPrintable(query.lastError().text()));
            legacy.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("foundation-wave-v0"));
        {
            EventStore upgraded(legacyPath);
            const auto failure = upgraded.open();
            QVERIFY2(!failure.has_value(),
                     qPrintable(QStringLiteral("version-zero wave.db did not migrate: %1")
                                    .arg(failure ? failure->reason : QString())));
        }
        {
            QSqlDatabase check = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                           QStringLiteral("foundation-wave-v0-check"));
            check.setDatabaseName(legacyPath);
            QVERIFY2(check.open(), qPrintable(check.lastError().text()));
            QSqlQuery versionQuery(check);
            QVERIFY(versionQuery.exec(QStringLiteral("PRAGMA user_version")));
            QVERIFY(versionQuery.next());
            QCOMPARE(versionQuery.value(0).toInt(), Schema::kWaveDbVersion);
            check.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("foundation-wave-v0-check"));
    }
    void newerWaveDbIsRefusedWithoutMutation()
    {
        QTemporaryDir futureDirectory;
        QVERIFY2(futureDirectory.isValid(), "future-schema fixture directory must exist");
        const QString futurePath = futureDirectory.filePath(QStringLiteral("wave.db"));
        {
            QSqlDatabase future = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                              QStringLiteral("foundation-future-wave"));
            future.setDatabaseName(futurePath);
            QVERIFY2(future.open(), qPrintable(future.lastError().text()));
            {
                QSqlQuery query(future);
                QVERIFY2(query.exec(QStringLiteral("CREATE TABLE sentinel (value TEXT NOT NULL)")),
                         qPrintable(query.lastError().text()));
                QVERIFY2(query.exec(QStringLiteral("INSERT INTO sentinel VALUES ('preserve me')")),
                         qPrintable(query.lastError().text()));
                QVERIFY2(query.exec(QStringLiteral("PRAGMA user_version=9999")),
                         qPrintable(query.lastError().text()));
            }
            future.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("foundation-future-wave"));
        QFile beforeFile(futurePath);
        QVERIFY2(beforeFile.open(QIODevice::ReadOnly), qPrintable(beforeFile.errorString()));
        const QByteArray before = beforeFile.readAll();
        beforeFile.close();

        {
            EventStore future(futurePath);
            const auto refusal = future.open();
            QVERIFY2(refusal.has_value(), "a future wave.db schema must be refused");
            QVERIFY2(refusal->reason.contains(QStringLiteral("newer")),
                     qPrintable(QStringLiteral("future schema refusal lacks a diagnosis: %1")
                                    .arg(refusal->reason)));
        }

        QFile afterFile(futurePath);
        QVERIFY2(afterFile.open(QIODevice::ReadOnly), qPrintable(afterFile.errorString()));
        const QByteArray after = afterFile.readAll();
        QVERIFY2(after == before,
                 "refusing future wave.db must preserve every original database byte");
    }
    void projectionSqlFailureRollsBackAndReportsError()
    {
        auto &projection = transport->projectionFor(conversation(1));
        const auto before = projection.state();
        sql(QStringLiteral("CREATE TRIGGER reject_projection BEFORE INSERT ON block BEGIN SELECT "
                           "RAISE(ABORT,'injected cache failure'); END"));
        QVERIFY2(!projection.rebuild(*store, conversation(1)), "injected SQL failure must fail rebuild");
        QVERIFY2(projection.lastError().contains(QStringLiteral("injected cache failure")),
                 "failure must carry SQL diagnosis");
        QCOMPARE(projection.state(), before);
        const auto rolledBackBody = projection.document().body(block(1));
        QVERIFY2(rolledBackBody.has_value(), "SQL rollback lost the projected document block");
        QCOMPARE(rolledBackBody->toPlainText(), before.block(block(1))->body);
        QCOMPARE(count(QStringLiteral("block")), 3);
        sql(QStringLiteral("DROP TRIGGER reject_projection"));
        const auto &recovered = transport->projectionFor(conversation(1));
        QVERIFY2(recovered.lastError().isEmpty(), qPrintable(recovered.lastError()));
        QCOMPARE(recovered.state(), before);
        const auto recoveredBody = recovered.document().body(block(1));
        QVERIFY2(recoveredBody.has_value(), "rebuild lost the projected document block");
        QCOMPARE(recoveredBody->toPlainText(), before.block(block(1))->body);
    }
    void committedWriteSurvivesProjectionFailure()
    {
        sql(QStringLiteral("CREATE TRIGGER reject_projection BEFORE INSERT ON block BEGIN SELECT "
                           "RAISE(ABORT,'injected cache failure'); END"));
        const auto batch = OperationBatch::create(
            conversation(1),
            {ReplaceBody{block(1), Revision{1}, QStringLiteral("durable"), BodyFormat::textPlain()}});
        const auto result = submit(*transport, batch);
        QVERIFY2(std::holds_alternative<Applied>(result.first()),
                 "a durable event must remain acknowledged when cache write fails");
        QCOMPARE(state().block(block(1))->body, QStringLiteral("durable"));
        sql(QStringLiteral("DROP TRIGGER reject_projection"));
        QCOMPARE(submit(*transport, batch), result);
        auto &projection = transport->projectionFor(conversation(1));
        QVERIFY2(projection.lastError().isEmpty(), qPrintable(projection.lastError()));
        QCOMPARE(projection.state().block(block(1))->body, QStringLiteral("durable"));
        const auto projectedBody = projection.document().body(block(1));
        QVERIFY2(projectedBody.has_value(), "recovered cache lost the document body");
        QCOMPARE(projectedBody->toPlainText(), QStringLiteral("durable"));
    }
    void receiptSqlFailureDoesNotCommitAndRemainsRetryable()
    {
        sql(QStringLiteral("CREATE TRIGGER reject_receipt BEFORE INSERT ON applied_batch BEGIN SELECT "
                           "RAISE(ABORT,'injected receipt failure'); END"));
        const auto batch = OperationBatch::create(conversation(1), {insert(6)});
        const auto seq = store->lastSeq(conversation(1));
        const auto failed = submit(*transport, batch);
        QVERIFY2(std::holds_alternative<Failed>(failed.first()),
                 "receipt failure must fail the whole transaction");
        QCOMPARE(store->lastSeq(conversation(1)), seq);
        QVERIFY2(!store->batchRecord(batch.batchId, Alice), "host failure must not become a final receipt");
        sql(QStringLiteral("DROP TRIGGER reject_receipt"));
        const auto retry = submit(*transport, batch);
        QVERIFY2(std::holds_alternative<Applied>(retry.first()),
                 "same submission must commit after transient receipt failure");
        QCOMPARE(store->lastSeq(conversation(1)), Seq{seq.value + 1});
    }
    void submissionIdsDifferAcrossProcesses()
    {
        QList<QByteArray> ids;
        for (int i = 0; i < 2; ++i)
        {
            QProcess process;
            process.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--submission-id")});
            QVERIFY2(process.waitForFinished(), "submission-id child process must finish");
            QCOMPARE(process.exitCode(), 0);
            ids.append(process.readAllStandardOutput().trimmed());
            QVERIFY2(!QUuid(QString::fromLatin1(ids.last())).isNull(), "submission id must be a UUID");
        }
        QVERIFY2(ids.first() != ids.last(),
                 "fresh processes must generate distinct submissions for identical "
                 "content");
    }
    void rejectedRetryRetainsOriginalResultAfterRestart()
    {
        const auto batch = OperationBatch::create(
            conversation(1), {RenameConversation{QStringLiteral("aborted")}, RemoveParticipant{Bob}});
        const auto original = submit(*transport, batch);
        QCOMPARE(original.size(), 2);
        QCOMPARE(std::get<Rejected>(original.first()).reason, Rejected::Reason::BatchAborted);
        QVERIFY2(store->batchRecord(batch.batchId, Alice).has_value(),
                 "rejected batch must have a durable receipt");
        apply({AddParticipant{Bob, Role::Reader}});
        close();
        open();
        const auto seq = store->lastSeq(conversation(1));
        QCOMPARE(submit(*transport, batch), original);
        QCOMPARE(store->lastSeq(conversation(1)), seq);
        QVERIFY2(state().isMember(Bob), "retry must not reevaluate the formerly invalid removal");
        QCOMPARE(state().title, QStringLiteral("title"));
    }
    void refusedRetryIsConstantAfterMembershipChanges()
    {
        transport->setActor(Bob);
        const auto batch = OperationBatch::create(
            conversation(1), {RenameConversation{QStringLiteral("secret")},
                              ReplaceBody{block(99), Revision{1}, QString(), BodyFormat::textPlain()}});
        const auto original = submit(*transport, batch);
        QCOMPARE(original.size(), 2);
        for (const auto &outcome : original)
            QVERIFY2(std::holds_alternative<Refusal>(outcome),
                     "all outcomes of a refused batch must be constant");
        transport->setActor(Alice);
        apply({AddParticipant{Bob, Role::Owner}});
        close();
        open();
        transport->setActor(Bob);
        QCOMPARE(submit(*transport, batch), original);
    }
    void abortedBatchReportsEveryFailureWithoutApplied()
    {
        const auto outcomes = send({RenameConversation{QStringLiteral("aborted")}, RemoveParticipant{Bob},
                                    ReplaceBody{block(99), Revision{1}, QString(), BodyFormat::textPlain()}});
        QCOMPARE(outcomes.size(), 3);
        for (const auto &outcome : outcomes)
            QVERIFY2(std::holds_alternative<Rejected>(outcome),
                     "aborted batch must never acknowledge an Applied sibling");
        QCOMPARE(std::get<Rejected>(outcomes.at(1)).reason, Rejected::Reason::NotAMember);
        QCOMPARE(std::get<Rejected>(outcomes.at(2)).reason, Rejected::Reason::BlockMissing);
        QCOMPARE(store->lastSeq(conversation(1)), Seq{4});
    }
    void repeatedIdCannotChangeSubmissionIntent()
    {
        auto batch = OperationBatch::create(conversation(1), {RenameConversation{QStringLiteral("first")}});
        const auto result = submit(*transport, batch);
        QVERIFY2(std::holds_alternative<Applied>(result.first()), "original intent must commit");
        const auto seq = store->lastSeq(conversation(1));
        batch.operations = {RenameConversation{QStringLiteral("changed")}};
        const auto changed = submit(*transport, batch);
        QVERIFY2(std::holds_alternative<Refusal>(changed.first()),
                 "changed intent under retained id must be refused");
        QCOMPARE(store->lastSeq(conversation(1)), seq);
        QCOMPARE(state().title, QStringLiteral("first"));
        const QList<Operation> ordered{RenameConversation{QStringLiteral("a")},
                                       RenameConversation{QStringLiteral("b")}};
        const QList<Operation> reversed{ordered.last(), ordered.first()};
        QVERIFY2(Canonical::batchContentHash(conversation(1), ordered) !=
                     Canonical::batchContentHash(conversation(1), reversed),
                 "request fingerprint must preserve operation order");
    }
    void createMustMatchBatchIdentity()
    {
        const auto outcomes = send({create(2)});
        QVERIFY2(std::holds_alternative<Rejected>(outcomes.first()),
                 "mismatched create envelope must be rejected before storage");
        QCOMPARE(store->lastSeq(conversation(1)), Seq{4});
        QCOMPARE(store->lastSeq(conversation(2)), NoSeq);
    }
    void closedStoreAnswersEveryOperation()
    {
        EventStore closed(directory.filePath(QStringLiteral("closed.db")));
        LocalTransport local(closed);
        QCOMPARE(local.connectionState(), ConnectionState::Offline);
        QVERIFY2(local.isOffline(), "closed-store transport must report offline");
        const auto outcomes = submit(
            local, OperationBatch::create(conversation(1), {RenameConversation{}, RenameConversation{}}));
        QCOMPARE(outcomes.size(), 2);
        for (const auto &outcome : outcomes)
            QVERIFY2(std::holds_alternative<Failed>(outcome), "closed store must fail each operation");
    }
    void legalReparentingAndCycles()
    {
        // The target thread does not exist yet; it is anchored to a sibling.
        apply({MoveBlock{block(3), std::nullopt, block(1), std::nullopt}});
        auto outcomes = send({MoveBlock{block(1), std::nullopt, block(3), std::nullopt}});
        QVERIFY2(std::holds_alternative<Refusal>(outcomes.first()),
                 "moving ancestor into descendant's new reply thread must be refused");
        outcomes = send({MoveBlock{block(2), std::nullopt, block(2), std::nullopt}});
        QVERIFY2(std::holds_alternative<Refusal>(outcomes.first()),
                 "moving block into its own new reply thread must be refused");
        apply({MoveBlock{block(2), std::nullopt, block(1), std::nullopt}});
        const auto reply = ProjectionState::threadIdFor({}, block(1));
        QCOMPARE(state().threadOrder(reply), QList<BlockId>({block(3), block(2)}));
    }
    void moveInverseRestoresOrder_data()
    {
        QTest::addColumn<int>("which");
        QTest::newRow("first") << 1;
        QTest::newRow("middle") << 2;
        QTest::newRow("last") << 3;
    }
    void moveInverseRestoresOrder()
    {
        QFETCH(int, which);
        const auto before = state().threadOrder(Root);
        apply({MoveBlock{block(which), Root, std::nullopt,
                         which == 3 ? InsertIntent::before(block(1)) : InsertIntent::end()}});
        QVERIFY2(state().threadOrder(Root) != before, "move fixture must actually change order");
        const auto inverse = undoLast();
        QCOMPARE(inverse.result, InverseResult::Applied);
        apply({inverse.inverse});
        QCOMPARE(state().threadOrder(Root), before);
    }
    void moveInverseSkipsPreviouslyDeletedNeighbour()
    {
        apply({SetDeleted{block(1), true}});
        apply({MoveBlock{block(2), Root, std::nullopt, InsertIntent::end()}});
        const auto inverse = undoLast();
        QCOMPARE(inverse.result, InverseResult::Applied);
        apply({inverse.inverse});
        const auto ordered = state().threadOrder(Root);
        QVERIFY2(ordered.indexOf(block(2)) < ordered.indexOf(block(3)),
                 "inverse must restore visible order despite a deleted predecessor");
    }
    void membershipInverseRestoresRole_data()
    {
        QTest::addColumn<int>("prior");
        QTest::addColumn<int>("next");
        QTest::newRow("promote") << int(Role::Reader) << int(Role::Owner);
        QTest::newRow("demote") << int(Role::Owner) << int(Role::Participant);
        QTest::newRow("repeat") << int(Role::Reader) << int(Role::Reader);
    }
    void membershipInverseRestoresRole()
    {
        QFETCH(int, prior);
        QFETCH(int, next);
        apply({AddParticipant{Bob, Role(prior)}});
        apply({AddParticipant{Bob, Role(next)}});
        const auto inverse = undoLast();
        apply({inverse.inverse});
        QVERIFY2(state().isMember(Bob), "undoing role change must keep existing participant");
        QCOMPARE(state().participant(Bob)->role, Role(prior));
    }
    void deletionInverseRestoresPreviousValue_data()
    {
        QTest::addColumn<bool>("prior");
        QTest::addColumn<bool>("next");
        QTest::newRow("delete") << false << true;
        QTest::newRow("restore") << true << false;
        QTest::newRow("repeat-delete") << true << true;
        QTest::newRow("repeat-restore") << false << false;
    }
    void deletionInverseRestoresPreviousValue()
    {
        QFETCH(bool, prior);
        QFETCH(bool, next);
        apply({SetDeleted{block(1), prior}});
        apply({SetDeleted{block(1), next}});
        const auto inverse = undoLast();
        apply({inverse.inverse});
        QCOMPARE(state().block(block(1))->deleted, prior);
    }
    void inverseNeighbourChangeReportsConflict()
    {
        apply({MoveBlock{block(2), Root, std::nullopt, InsertIntent::end()}});
        const auto event = store->eventAt(conversation(1), store->lastSeq(conversation(1)));
        QVERIFY2(event.has_value(), "moved event must be retained");
        apply({SetDeleted{block(1), true}});
        const auto inverse = Inverter::invert(*event, *store);
        QCOMPARE(inverse.result, InverseResult::Conflict);
        QCOMPARE(Inverter::reconciliationFor(inverse), Reconciliation::Conflict);
    }
    void unknownPositionNeverBecomesWholeBlock()
    {
        WholeDocumentDocument document;
        document.createBlock(block(1), BlockBody::plainText(QStringLiteral("body")), FirstRevision);
        const auto bytes = QByteArrayLiteral("wpos99:unknown");
        const auto position = Position::fromToken(bytes);
        QVERIFY2(!position.isNull(), "unknown position must remain distinct from whole-block");
        QCOMPARE(position.token(), bytes);
        QCOMPARE(document.resolveAnchor(block(1), position), AnchorResolution(AnchorStatus::Stale));
        QCOMPARE(document.resolveAnchor(block(99), Position::null()), AnchorResolution(AnchorStatus::Gone));
        QCOMPARE(document.resolveAnchor(block(1), Position::null()), AnchorResolution(ResolvedOffset{0}));
        // ADR 0009. This adapter has no anchor node, so an unreadable token is
        // Stale and must not be reported as the lost-node answer. Detached is
        // its own outcome: not offset 0, not an unreadable token, not a missing block.
        QCOMPARE(describe(document.resolveAnchor(block(1), position)), QStringLiteral("stale"));
        QCOMPARE(describe(AnchorResolution{AnchorStatus::Detached}), QStringLiteral("detached"));
        QVERIFY2(describe(AnchorResolution{AnchorStatus::Detached})
                     != describe(AnchorResolution{ResolvedOffset{0}}),
                 "a detached anchor must not be reported as offset 0");
        QVERIFY2(describe(AnchorResolution{AnchorStatus::Detached})
                     != describe(AnchorResolution{AnchorStatus::Stale}),
                 "a lost anchor node is not the same failure as an unreadable token");
        QVERIFY2(describe(AnchorResolution{AnchorStatus::Detached})
                     != describe(AnchorResolution{AnchorStatus::Gone}),
                 "a lost anchor node keeps its block");
    }
    void reconciliationPreservesFailuresAndConflicts()
    {
        const Operation rename = RenameConversation{QStringLiteral("title")};
        QCOMPARE(Inverter::reconciliationFor(Applied{Seq{5}}, rename), Reconciliation::Accept);
        QCOMPARE(Inverter::reconciliationFor(Failed{QStringLiteral("retry")}, rename), Reconciliation::Retry);
        QCOMPARE(Inverter::reconciliationFor(Failed{QStringLiteral("retry")}, create(1)),
                 Reconciliation::Retry);
        QCOMPARE(Inverter::reconciliationFor(Rejected{}, rename), Reconciliation::Rollback);
        QCOMPARE(Inverter::reconciliationFor(Rejected{}, create(1)), Reconciliation::Discard);
        QCOMPARE(Inverter::reconciliationFor(Refusal::instance(), rename), Reconciliation::Discard);
        InversionOutcome inverse;
        inverse.result = InverseResult::Conflict;
        QCOMPARE(Inverter::reconciliationFor(inverse), Reconciliation::Conflict);
    }
    void aDraftCollapsesToTheLatestAndWritesNothing()
    {
        const Seq before = store->lastSeq(conversation(1));
        const qint64 events = count(QStringLiteral("event"));
        DraftPreview draft;
        draft.conversation = conversation(1);
        draft.block = block(1);
        draft.baseRevision = FirstRevision;
        draft.text = QStringLiteral("typing");
        draft.cursor = 3;
        transport->publishDraft(draft);
        transport->withdrawDraft(conversation(1), block(1));
        QCOMPARE(store->lastSeq(conversation(1)), before);
        QCOMPARE(count(QStringLiteral("event")), events);

        DraftCoalescer coalescer;
        const QString key = draftPreviewKey(Alice, conversation(1), block(1));
        draft.text = QStringLiteral("a");
        const auto first = coalescer.note(key, Alice, draft, 0);
        QVERIFY2(first.has_value(), "the first preview in a quiet window must not be delayed");
        QCOMPARE(first->draft.text, QStringLiteral("a"));
        draft.text = QStringLiteral("b");
        QVERIFY2(!coalescer.note(key, Alice, draft, 50).has_value(),
                 "a preview inside the window was sent instead of held");
        draft.text = QStringLiteral("c");
        QVERIFY(!coalescer.note(key, Alice, draft, 60).has_value());
        QVERIFY2(coalescer.flush(99).isEmpty(), "the window elapsed early");
        const auto due = coalescer.flush(DraftPreviewIntervalMs);
        QCOMPARE(due.size(), 1);
        QCOMPARE(due.first().draft.text, QStringLiteral("c"));
        draft.text = QStringLiteral("d");
        QVERIFY(!coalescer.note(key, Alice, draft, DraftPreviewIntervalMs + 50).has_value());
        QVERIFY2(coalescer.cancel(key), "the held preview was already gone");
        QVERIFY2(coalescer.flush(DraftPreviewIntervalMs * 2).isEmpty(),
                 "a withdrawn preview was sent after the window");
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (app.arguments().contains(QStringLiteral("--submission-id")))
    {
        const auto id =
            OperationBatch::create(conversation(1), {RenameConversation{QStringLiteral("same")}}).batchId;
        std::puts(qPrintable(id));
        return 0;
    }
    Foundation tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_foundation.moc"
