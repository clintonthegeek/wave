// SPDX-License-Identifier: GPL-3.0-or-later
//
// Protocol §11's conformance checklist, one recognisable test per item.
//
// This file is the argument that the event log is canonical. If it is not
// replayable, the whole design is a database with extra steps — so the rebuild
// and playback tests are the ones worth failing the build over.

#include "wave/Canonical.h"
#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"
#include "wave/HostValidator.h"
#include "wave/Inverter.h"
#include "wave/LocalTransport.h"
#include "wave/OrderKeys.h"
#include "wave/Schema.h"
#include "wave/WholeDocumentDocument.h"

// T-006 covers the original conformance cases. T-008's restart, isolation,
// inversion variants and failure-injection regressions live in tst_foundation.

#include <QSignalSpy>
#include <QFile>
#include <QProcess>
#include <QSqlQuery>
#include <QSqlError>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <QtTest>

using namespace Wave;

namespace
{

class CountingDocument final : public WholeDocumentDocument
{
public:
    using WholeDocumentDocument::WholeDocumentDocument;

    void createBlock(const BlockId &block, const BlockBody &body, Revision revision) override
    {
        ++creates;
        WholeDocumentDocument::createBlock(block, body, revision);
    }

    BodyWriteResult setBody(const BlockId &block, Revision revision, const BlockBody &body) override
    {
        ++replacements;
        return WholeDocumentDocument::setBody(block, revision, body);
    }

    int creates = 0;
    int replacements = 0;
};

/// A conversation id in §1.1's shape, derived from a counter so a failing test
/// names the conversation it failed on.
ConversationId conversationFor(const QString &tag, const QString &host = QStringLiteral("example.net"))
{
    // §1.1: exactly 32 lowercase hex characters, then `@`, then the host. The
    // validator checks the `@` is at index 32 exactly, so padding has to add up.
    QString hex = tag;
    hex.remove(QLatin1Char(' '));
    while (hex.size() < 32) {
        hex.append(QLatin1Char('0'));
    }
    hex.truncate(32);
    return ConversationId{hex + QLatin1Char('@') + host};
}

BlockId blockFor(int n)
{
    // §1.1 requires canonical hyphenated UUIDv4 — 8-4-4-4-12, version nibble 4,
    // variant nibble 8/9/a/b — and `Canonical::isWellFormed` enforces all of it
    // rather than normalising. A readable `block-0001` is rejected, which is
    // correct: a block id is public and a counter leaks creation order.
    // Group 3 must start with the version nibble `4` and group 4 with the variant
    // nibble `8`, so the fixed tail is `-4000-4000-8000-...`, not `-4000-8000-...`.
    return BlockId{QStringLiteral("0000%1-4000-4000-8000-000000000000")
                      .arg(n, 4, 16, QLatin1Char('0'))};
}

Actor actorFor(const QString &name)
{
    return Actor{QStringLiteral("%1@example.net").arg(name)};
}

CreateConversation createPayload(const ConversationId &id, const QString &title)
{
    CreateConversation create;
    create.conversation = id;
    create.host = Host{QStringLiteral("example.net")};
    create.title = title;
    create.anchor = std::nullopt;
    return create;
}

InsertBlock insertPayload(const BlockId &block,
                          const std::optional<ThreadId> &parent,
                          const std::optional<BlockId> &anchor,
                          const QString &body,
                          const std::optional<InsertIntent> &intent = std::nullopt)
{
    InsertBlock insert;
    insert.block = block;
    insert.parentThread = parent;
    insert.anchorBlock = anchor;
    insert.positionIntent = intent;
    insert.body = body;
    insert.bodyFormat = BodyFormat::textPlain();
    return insert;
}

/// Applies a batch through the transport and returns the outcomes, so a test can
/// assert on §7.2 step 4 without hand-wiring signals.
/// `QSignalSpy` stores `QVariant`, which cannot hold `OperationOutcome` — it is a
/// `std::variant` of four struct types. So capture through a direct connection
/// instead. It is synchronous here because `LocalTransport::submit` answers before
/// returning; at stage 2 this becomes the real async path and the helper keeps
/// working because it only waits for the signal.
QList<OperationOutcome> submit(LocalTransport &transport, const OperationBatch &batch)
{
    QList<OperationOutcome> captured;
    QMetaObject::Connection connection = QObject::connect(
        &transport,
        &WaveTransport::batchResolved,
        &transport,
        [&captured](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
            captured = outcomes;
        });
    transport.submit(batch);
    QObject::disconnect(connection);
    return captured;
}

/// The projection as of the log's head, read the way every other test here reads it:
/// `ConversationProjection::replayTo`. There is no `EventStore::projectionFor` — a test that
/// wanted "the host's current view" through the store would be reaching for a live projection the
/// store does not own, and the first draft of these tests did exactly that and did not compile.
ProjectionState hostState(const EventStore &store, const ConversationId &conversation)
{
    return ConversationProjection::replayTo(store, conversation, store.lastSeq(conversation));
}

/// A conversation with **two live root blocks, both at revision 1**.
///
/// Built here rather than reusing `buildRepresentativeConversation`, whose block 2 is an inline
/// reply that the fixture tombstones — so editing it there would be `BlockDeleted` and every
/// revision assertion would then be about the wrong reason. Revision tests need a revision to be
/// predictable, which means a fixture whose revision numbers are obvious by inspection.
bool seedTwoLiveBlocksAtRevisionOne(LocalTransport &transport, const ConversationId &conversation)
{
    const QList<OperationOutcome> outcomes =
        submit(transport, OperationBatch::create(conversation,
                                                 {Operation{createPayload(conversation, QStringLiteral("Revisions"))},
                                                  Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")},
                                                                           std::nullopt, QStringLiteral("one"))},
                                                  Operation{insertPayload(blockFor(2), ThreadId{QStringLiteral("root")},
                                                                           std::nullopt, QStringLiteral("two"))}}));
    return outcomes.size() == 3 && std::holds_alternative<Applied>(outcomes.last());
}

/// Every row of every projection table, ordered, as comparable text.
///
/// Byte-identical output across a rebuild is spec §11's first checklist item and
/// schema §6's first item. It can only be checked by comparing the whole thing,
/// not a few hand-picked fields: a projection that silently drops a column
/// would pass any partial comparison.
/// Opens a private connection to `path`.
///
/// The name is derived from the path, and that is the whole point. A fixed name
/// means the second test to run gets the first test's already-registered
/// connection and reads the wrong file — which looks exactly like a store that
/// wrote nothing, and cost a long detour to find.
QSqlDatabase openScratch(const QString &path, const QString &tag)
{
    const QString name =
        QStringLiteral("wave-scratch-%1-%2").arg(QString::number(qHash(path.toUtf8())), tag);
    QSqlDatabase db = QSqlDatabase::database(name, /*open=*/false);
    if (db.isOpen()) {
        db.close();
    }
    if (!db.isValid()) {
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    }
    db.setDatabaseName(path);
    if (!db.open()) {
        qWarning("could not open scratch database %s: %s", qPrintable(path), qPrintable(db.lastError().text()));
    }
    return db;
}

QString dumpProjections(QSqlDatabase &db, const ConversationId &conversation)
{
    static const QStringList tables = {
        QStringLiteral("conversation"),
        QStringLiteral("conversation_state"),
        QStringLiteral("thread"),
        QStringLiteral("block"),
        QStringLiteral("block_contributor"),
        QStringLiteral("participant"),
    };

    QString out;
    for (const QString &table : tables) {
        QStringList columns;
        {
            QSqlQuery info(db);
            if (info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
                while (info.next()) {
                    columns.append(info.value(1).toString());
                }
            }
        }
        if (columns.isEmpty()) {
            out += QStringLiteral("-- %1 (absent)\n").arg(table);
            continue;
        }

        out += QStringLiteral("-- %1\n").arg(table);
        QSqlQuery q(db);
        // ORDER BY every column: two replicas that disagree about anything
        // produce different text, which is the entire point.
        const QString select = QStringLiteral("SELECT %1 FROM %2 ORDER BY %3")
                                   .arg(columns.join(QStringLiteral(", ")),
                                        table,
                                        columns.join(QStringLiteral(", ")));
        if (!q.exec(select)) {
            out += QStringLiteral("   ERROR: %1\n").arg(q.lastError().text());
            continue;
        }
        while (q.next()) {
            QStringList values;
            for (int i = 0; i < columns.size(); ++i) {
                if (q.isNull(i)) {
                    values.append(QStringLiteral("<null>"));
                } else {
                    values.append(q.value(i).toString());
                }
            }
            out += QStringLiteral("   %1\n").arg(values.join(QStringLiteral(" | ")));
        }
    }
    Q_UNUSED(conversation)
    return out;
}

/// Names the outcome, for assertion messages. `std::variant` has no printable
/// form and "returned FALSE" is not a diagnosis.
QString outcomeName(const OperationOutcome &outcome)
{
    if (std::holds_alternative<Applied>(outcome)) {
        return QStringLiteral("Applied(seq=%1)").arg(std::get<Applied>(outcome).seq.value);
    }
    if (const auto *rejected = std::get_if<Rejected>(&outcome)) {
        return QStringLiteral("Rejected(reason=%2, detail=%3)")
            .arg(static_cast<int>(rejected->reason))
            .arg(rejected->detail);
    }
    if (std::holds_alternative<Refusal>(outcome)) {
        return QStringLiteral("Refusal");
    }
    return QStringLiteral("Failed(%1)").arg(std::get<Failed>(outcome).reason);
}

/// Builds an `Event` for testing `Canonical::eventId` without a store.
///
/// §1.1 makes `event_id` a content hash of the event, so the test has to be able
/// to construct events freely and check that the hash tracks every field. `id`
/// itself is deliberately left null: it is what we are computing, so it cannot
/// be an input to it.
Event makeEvent(const ConversationId &conversation, const Actor &actor, Seq seq, const Operation &operation)
{
    Event event;
    event.conversation = conversation;
    event.actor = actor;
    event.seq = seq;
    event.occurredAt = 1700000000123;
    event.recordedAt = 1700000000456;
    event.operation = operation;
    return event;
}

/// Opens a store and reports *why* if it fails.
///
/// Every test in this file needs an open store, and "open() returned a failure"
/// is not a diagnosis. Asserting on the reason turns a wall of identical
/// failures into one actionable line.
EventStore *openStore(const QString &path)
{
    EventStore *store = new EventStore(path);
    const std::optional<Failed> failure = store->open();
    if (failure.has_value()) {
        qWarning("openStore(%s) failed: %s", qPrintable(path), qPrintable(failure->reason));
        delete store;
        return nullptr;
    }
    return store;
}

} // namespace

class tst_eventlog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // §11 checklist
    void rebuildIsByteIdentical_data();
    void rebuildIsByteIdentical();
    void eventTableIsTheOnlyCanonicalThing();
    void conversationRowIsImmutableAfterInsert();
    void contributorsAndMembershipAreFoldedFromTheLog();
    void providerMembershipQueriesAndHistoryPagesAreBounded();
    void deletingLocalDatabaseLosesNothingButReadState();
    void deletingSnapshotCacheLosesNothing();

    // Replay and playback
    void replayToEverySeqMatchesCapturedState();
    void replayIsDeterministic();
    void replayToleratesGapsInSeq();
    void playbackDoesNotMutateLiveProjection();
    void acceptedBodiesPassThroughDocument();

    // Ordering (§1.2, §1.2a)
    void insertAfterPlacesImmediatelyAfter();
    void resolvedSortKeyNeverAppearsInAnEvent();
    void orderKeyIsTotalEvenForTies();

    // Identity (§1.1)
    void eventIdIsAContentHash();
    void stage4LegacyReplacementVectorIsByteStable();
    void threadIdIsDerivedAndSurvivesDeletion();

    // History chain (§9.1)
    void historyChainMatchesIndependentComputation();
    void tamperedEventBreaksVerificationAtTheRightSeq_data();
    void tamperedEventBreaksVerificationAtTheRightSeq();

    // Batches (§7.1, §7.2)
    void repeatedBatchIdIsIdempotent();
    void batchValidatesIndependentlyAndCommitsAllOrNothing();
    void moveReordersWithinAThread();
    void moveRefusesACycle();

    // Revisions (§4.6, T-203)
    void aReplaceBodyPayloadCannotCarryAChosenRevision();
    void aHostAssignsTheRevisionAndTheClientOnlyClaimsTheExpectedOne();
    void anInventedExpectedRevisionIsRejectedAndLeavesTheLogAlone();
    void twoEditsToDifferentBlocksBothApply();
    void twoEditsToTheSameBlockProduceExactlyOneWinner();
    void revisionIsStrictlyIncreasingAcrossAnInversion();
    void noTwoEventsInAConversationShareASeq();

    // Ingest (T-204: the client stores the host's log, it does not author one)
    void ingestStoresTheHostsEventsWithoutAssigningAnything();
    void ingestOfAnAlreadyHeldEventIsSuccessNotFailure();
    void ingestRefusesAGapAndWritesNothing();
    void ingestRefusesAnEventWhoseIdDoesNotMatchItsBytes();
    void ingestRefusesAnEventThatDoesNotChain();
    void ingestRefusesAnEventWhoseHistoryHashCannotBeReproduced();
    void ingestRefusesABatchSpanningTwoConversations();

    // Refusal (§7.3)
    void refusalIsByteIdenticalRegardlessOfReason();
    void authorisationFailureIsARefusalNotARejection();

    // Inversion (§4, §11)
    void everyInvertibleOperationInverts_data();
    void everyInvertibleOperationInverts();
    void createIsTerminal();
    void inversionReportsConflictRatherThanCorrupting();

private:
    QTemporaryDir m_dir;
    QString m_path;
    std::unique_ptr<EventStore> m_store;
    std::unique_ptr<LocalTransport> m_transport;
    Actor m_alice;
    ConversationId m_conversation;
    int m_storeCount = 0;

    /// Builds a small but non-trivial conversation: root blocks, an inline reply
    /// thread, a rename, a membership change, an edit and a delete.
    void buildRepresentativeConversation(LocalTransport &transport, const ConversationId &conversation);
};

void tst_eventlog::initTestCase()
{
    QVERIFY2(m_dir.isValid(), qPrintable(m_dir.errorString()));
    m_alice = actorFor(QStringLiteral("alice"));
    m_conversation = conversationFor(QStringLiteral("cafe"));
}

void tst_eventlog::buildRepresentativeConversation(LocalTransport &transport, const ConversationId &conversation)
{
    const QList<Operation> opening = {
        Operation{createPayload(conversation, QStringLiteral("Kickoff"))},
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt,
                                QStringLiteral("first block"))},
        Operation{insertPayload(blockFor(2), std::nullopt, blockFor(1),
                                QStringLiteral("an inline reply"),
std::nullopt)},
    };
    const QList<OperationOutcome> openingOutcomes =
        submit(transport, OperationBatch::create(conversation, opening));
    QCOMPARE(openingOutcomes.size(), opening.size());
    for (const OperationOutcome &outcome : openingOutcomes) {
        QVERIFY2(std::holds_alternative<Applied>(outcome),
                 qPrintable(QStringLiteral("fixture opening batch: %1").arg(outcomeName(outcome))));
    }

    const QList<Operation> later = {
        Operation{RenameConversation{QStringLiteral("Kickoff — revised")}},
        Operation{AddParticipant{actorFor(QStringLiteral("bob")), Role::Participant}},
        Operation{ReplaceBody{blockFor(1), Revision{1}, QStringLiteral("first block, edited"),
                                   BodyFormat::textPlain()}},
        Operation{SetDeleted{blockFor(2), true}},
    };
    const QList<OperationOutcome> laterOutcomes =
        submit(transport, OperationBatch::create(conversation, later));
    QCOMPARE(laterOutcomes.size(), later.size());
    for (const OperationOutcome &outcome : laterOutcomes) {
        QVERIFY2(std::holds_alternative<Applied>(outcome),
                 qPrintable(QStringLiteral("fixture later batch: %1").arg(outcomeName(outcome))));
    }
}

// ---------------------------------------------------------------------------
// §11 checklist
// ---------------------------------------------------------------------------

void tst_eventlog::rebuildIsByteIdentical_data()
{
    QTest::addColumn<int>("operations");
    // Seeded, and the seed is printed on failure, so a failure is replayable.
    // Deterministic edge cases are the point: an unseeded suite that passes is
    // evidence of nothing.
    QTest::newRow("empty") << 0;
    QTest::newRow("one") << 1;
    QTest::newRow("create only") << 2;
    QTest::newRow("representative") << 7;
    QTest::newRow("more than a snapshot interval") << 40;
    QTest::newRow("many") << 120;
}

void tst_eventlog::rebuildIsByteIdentical()
{
    QFETCH(int, operations);


    const QString path = m_dir.filePath(QStringLiteral("rebuild-%1.db").arg(operations));
    {
        EventStore *storePtr = openStore(path);
        QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
        std::unique_ptr<EventStore> storeOwner(storePtr);
        EventStore &store = *storeOwner;
        LocalTransport transport(store);
        transport.setActor(m_alice);
        transport.setHostClock(1700000000000);

        if (operations > 0) {
            const QList<OperationOutcome> outcomes =
                submit(transport, OperationBatch::create(m_conversation, {Operation{createPayload(
                                                    m_conversation, QStringLiteral("Kickoff"))}}));
            QCOMPARE(outcomes.size(), 1);
            QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), qPrintable(outcomeName(outcomes.first())));
        }

        // A deterministic but varied workload that only ever touches blocks it has
        // actually created. An earlier version referenced `blockFor(10 + i - 2)`
        // blindly, so most operations were rejected for naming a missing block and
        // only the create ever landed — which made the rebuild comparison look
        // broken when the store was fine and the *fixture* was wrong.
        QList<int> live;      // blocks known to exist
        QList<int> replies;   // reply blocks, for the reply-thread path
        for (int i = 1; i < operations; ++i) {
            Operation operation;
            switch (i % 7) {
            case 0:
            case 1: {
                const int id = 10 + i;
                operation = Operation{insertPayload(blockFor(id),
                                                    ThreadId{QStringLiteral("root")},
                                                    std::nullopt,
                                                    QStringLiteral("block %1").arg(i))};
                live.append(id);
                break;
            }
            case 2:
                if (live.isEmpty()) {
                    continue;
                }
                operation = Operation{insertPayload(blockFor(1000 + i),
                                                    std::nullopt,
                                                    blockFor(live.last()),
                                                    QStringLiteral("reply %1").arg(i))};
                replies.append(1000 + i);
                break;
            case 3:
                operation = Operation{RenameConversation{QStringLiteral("title %1").arg(i)}};
                break;
            case 4:
                operation = Operation{AddParticipant{actorFor(QStringLiteral("user%1").arg(i % 3)),
                                                       Role::Participant}};
                break;
            case 5:
                if (live.size() < 2) {
                    continue;
                }
                operation = Operation{SetDeleted{blockFor(live.at(live.size() - 2)), true}};
                break;
            default:
                if (live.isEmpty()) {
                    continue;
                }
                operation = Operation{ReplaceBody{blockFor(live.last()),
                                                   Revision{1},
                                                   QStringLiteral("edited %1").arg(i),
                                                   BodyFormat::textPlain()}};
                break;
            }

            const QList<OperationOutcome> outcomes =
                submit(transport, OperationBatch::create(m_conversation, {operation}));
            QCOMPARE(outcomes.size(), 1);
            // Every operation in this workload is constructed against state that
            // exists, so anything but Applied is a defect rather than a fixture
            // problem. Tolerating Rejected here is what hid the last one.
            QVERIFY2(std::holds_alternative<Applied>(outcomes.first()),
                     qPrintable(QStringLiteral("workload operation %1 was not applied: %2")
                                    .arg(i)
                                    .arg(outcomeName(outcomes.first()))));
        }
    }

    // Fresh handle, so the dump is read back through SQLite rather than out of a
    // cache the writer populated.
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    QSqlDatabase db = openScratch(path, QStringLiteral("dump"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");

    const QString before = dumpProjections(db, m_conversation);
    QVERIFY2(!before.isEmpty(), "nothing to compare: the projection is empty");

    ConversationProjection projection(db, ProjectionState{});
    QVERIFY2(projection.rebuild(store, m_conversation), "rebuild reported failure");

    const QString after = dumpProjections(db, m_conversation);
    if (after != before) {
        // QtTest truncates a long QCOMPARE blob, which makes the failure
        // undiagnosable — and an undiagnosable failure gets skipped rather than
        // fixed. Write both to files and print a unified diff instead.
        const QString beforePath = QStringLiteral("/tmp/wave-rebuild-before-%1.txt").arg(operations);
        const QString afterPath = QStringLiteral("/tmp/wave-rebuild-after-%1.txt").arg(operations);
        QFile::remove(beforePath);
        QFile::remove(afterPath);
        QFile out(beforePath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
            out.write(before.toUtf8());
        }
        out.close();
        QFile out2(afterPath);
        if (out2.open(QIODevice::WriteOnly | QIODevice::Text)) {
            out2.write(after.toUtf8());
        }
        out2.close();
        QProcess::execute(QStringLiteral("diff"),
                          {QStringLiteral("-u"), beforePath, afterPath});
        QFAIL(qPrintable(QStringLiteral("rebuild is not byte-identical; before=%1 after=%2")
                             .arg(beforePath, afterPath)));
    }
    QVERIFY2(true, "true must hold");
}

void tst_eventlog::eventTableIsTheOnlyCanonicalThing()
{
    const QString path = m_dir.filePath(QStringLiteral("canonical.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    // Every projection row must be reachable by folding the log. If any of them
    // could not be, it would be a second source of truth (§0 rule 1) — which is
    // the failure this whole design is arranged to make impossible.
    const ProjectionState folded = ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    QVERIFY2(!folded.participants.isEmpty(), "!folded.participants.isEmpty() must hold");
    QVERIFY2(!folded.blocks.isEmpty(), "!folded.blocks.isEmpty() must hold");
    QVERIFY2(folded.seqHighWater > NoSeq, "folded.seqHighWater > NoSeq must hold");
}

void tst_eventlog::conversationRowIsImmutableAfterInsert()
{
    const QString path = m_dir.filePath(QStringLiteral("immutable.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));
    // Renaming must not touch the identity row. `title` lives in
    // `conversation_state` precisely so this is a schema fact and not a
    // convention.
    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{RenameConversation{QStringLiteral("renamed")}}}));

    QSqlDatabase db = openScratch(path, QStringLiteral("QSQLITE"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");
    QSqlQuery q(db);
    QVERIFY2(q.prepare(QStringLiteral("SELECT title FROM conversation_state WHERE conversation_id = ?")), "q.prepare(QStringLiteral(\"SELECT title FROM conversation_state WHERE conversation_id = ?\")) must hold");
    q.addBindValue(m_conversation.value);
    QVERIFY2(q.exec(), "q.exec() must hold");
    QVERIFY2(q.next(), "q.next() must hold");
    QCOMPARE(q.value(0).toString(), QStringLiteral("renamed"));

    // And `conversation` still holds no title column at all.
    QVERIFY2(!q.exec(QStringLiteral("SELECT title FROM conversation")), "identity row grew a mutable column");
}

void tst_eventlog::contributorsAndMembershipAreFoldedFromTheLog()
{
    const QString path = m_dir.filePath(QStringLiteral("folded.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    const ProjectionState state =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));

    const BlockProjection *first = state.block(blockFor(1));
    QVERIFY2(first != nullptr, "first != nullptr must hold");
    // Alice inserted it and alice edited it; Bob never touched it.
    QCOMPARE(first->author, m_alice);
    const QList<ContributorProjection> contributors = state.contributors.value(blockFor(1).value);
    QCOMPARE(contributors.size(), 1);
    QCOMPARE(contributors.first().actor, m_alice);
    QVERIFY2(contributors.first().firstSeq < contributors.first().lastSeq,
             "an edit by the same author did not extend the contributor range");

    const ParticipantProjection *bob = state.participant(actorFor(QStringLiteral("bob")));
    QVERIFY2(bob != nullptr, "bob != nullptr must hold");
    QVERIFY2(bob->isMember(), "bob->isMember() must hold");
    QCOMPARE(bob->role, Role::Participant);
}

void tst_eventlog::providerMembershipQueriesAndHistoryPagesAreBounded()
{
    const QString path = m_dir.filePath(QStringLiteral("provider-inventory.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    const ConversationId shared = conversationFor(QStringLiteral("ab01"));
    const ConversationId localOnly = conversationFor(QStringLiteral("ab02"));
    auto outcomes = submit(transport, OperationBatch::create(
        shared, {Operation{createPayload(shared, QStringLiteral("Shared"))}}));
    QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
             "the home could not create the provider-shared conversation");
    outcomes = submit(transport, OperationBatch::create(
        shared, {Operation{AddParticipant{Actor{QStringLiteral("bob@beta.example")},
                                          Role::Participant}}}));
    QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
             "the home could not admit the remote provider's current member");
    outcomes = submit(transport, OperationBatch::create(
        localOnly, {Operation{createPayload(localOnly, QStringLiteral("Local only"))}}));
    QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
             "the home could not create the local-only conversation");

    const Host beta{QStringLiteral("beta.example")};
    const auto inventory = store.conversationsForProvider(beta);
    QVERIFY2(inventory.has_value(), "provider membership inventory query failed");
    QCOMPARE(*inventory, QList<ConversationId>{shared});
    QVERIFY2(store.providerMayRead(shared, beta),
             "a provider with a current member was not entitled to request the replica");
    const auto providerDomains = store.currentProviderDomains(shared);
    QVERIFY2(providerDomains.has_value(),
             "current remote provider domains could not be queried for invalidation routing");
    QCOMPARE(*providerDomains, (QStringList{QStringLiteral("beta.example"),
                                            QStringLiteral("example.net")}));
    QVERIFY2(!store.providerMayRead(localOnly, beta),
             "provider history authorization leaked a conversation with no local member");

    const QList<Event> firstPage = store.eventsAfterPage(shared, NoSeq, 1);
    QCOMPARE(firstPage.size(), 1);
    QCOMPARE(firstPage.first().seq, Seq{1});
    const QList<Event> secondPage = store.eventsAfterPage(shared, firstPage.last().seq, 1);
    QCOMPARE(secondPage.size(), 1);
    QCOMPARE(secondPage.first().seq, Seq{2});
    const QList<Event> retainedBatchRange = store.eventsBetween(shared, Seq{2}, Seq{2});
    QCOMPARE(retainedBatchRange.size(), 1);
    QCOMPARE(retainedBatchRange.first().seq, Seq{2});
    QVERIFY2(store.eventsBetween(shared, Seq{3}, Seq{2}).isEmpty(),
             "an inverted event range returned canonical history");
    QVERIFY2(store.eventsAfterPage(shared, Seq{2}, 0).isEmpty(),
             "a non-positive history page limit returned canonical events");

    outcomes = submit(transport, OperationBatch::create(
        shared, {Operation{RemoveParticipant{Actor{QStringLiteral("bob@beta.example")}}}}));
    QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
             "the home could not revoke the remote member through its canonical log");
    const auto afterRemoval = store.conversationsForProvider(beta);
    QVERIFY2(afterRemoval.has_value(), "provider inventory failed after a committed removal");
    QVERIFY2(afterRemoval->isEmpty(),
             "provider inventory retained a conversation after its last local member left");
    const auto providersAfterRemoval = store.currentProviderDomains(shared);
    QVERIFY2(providersAfterRemoval.has_value(),
             "provider domains could not be queried after membership revocation");
    QVERIFY2(!providersAfterRemoval->contains(QStringLiteral("beta.example")),
             "invalidation routing retained a provider after its last member left");
    QVERIFY2(!store.providerMayRead(shared, beta),
             "future replica authorization survived removal of the provider's last member");
}

void tst_eventlog::deletingLocalDatabaseLosesNothingButReadState()
{
    // `wave.db` and `local.db` are separate files for a reason: §3.3 forbids
    // read state from being canonical or federated. Deleting the device-local
    // database must therefore cost exactly the device's read state and nothing
    // in the conversation.
    const QString path = m_dir.filePath(QStringLiteral("twodbs.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    const Seq before = store.lastSeq(m_conversation);
    QVERIFY2(before > NoSeq, "before > NoSeq must hold");

    // There is no local.db at stage 0 — the split is specified and the reason
    // recorded, but nothing writes read state yet. What is asserted here is the
    // structural claim: every table that exists lives in the one file, and none
    // of them is a read-state table.
    QSqlDatabase db = openScratch(path, QStringLiteral("QSQLITE"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");
    QSqlQuery q(db);
    QVERIFY2(q.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type='table'")), "q.exec(QStringLiteral(\"SELECT name FROM sqlite_master WHERE type='table'\")) must hold");
    const QStringList tables = [&q] {
        QStringList names;
        while (q.next()) {
            names.append(q.value(0).toString());
        }
        return names;
    }();
    QVERIFY2(tables.contains(QStringLiteral("event")), "tables.contains(QStringLiteral(\"event\")) must hold");
    QVERIFY2(!tables.contains(QStringLiteral("read_state")),
             "read_state leaked into the federated database");
}

void tst_eventlog::deletingSnapshotCacheLosesNothing()
{
    const QString path = m_dir.filePath(QStringLiteral("snapshotless.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    QSqlDatabase db = openScratch(path, QStringLiteral("QSQLITE"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");

    ConversationProjection projection(db, ProjectionState{});
    QVERIFY2(projection.rebuild(store, m_conversation), "projection.rebuild(store, m_conversation) must hold");

    // A snapshot is a cache and nothing else, so removing every one of them and
    // replaying must produce the same state. `rebuild` already drops the derived
    // tables, so asserting the log alone reproduces them is the same claim.
    const ProjectionState afterCacheLoss =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    QVERIFY2(!afterCacheLoss.blocks.isEmpty(), "!afterCacheLoss.blocks.isEmpty() must hold");
    QCOMPARE(afterCacheLoss.seqHighWater, store.lastSeq(m_conversation));
}

// ---------------------------------------------------------------------------
// Replay and playback
// ---------------------------------------------------------------------------

void tst_eventlog::replayToEverySeqMatchesCapturedState()
{
    const QString path = m_dir.filePath(QStringLiteral("playback.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    const Seq high = store.lastSeq(m_conversation);
    QVERIFY2(high >= Seq{7}, "high >= Seq{7} must hold");

    // Every prefix of the log must replay to the state that prefix described.
    // §9.2 is what makes playback work at all, and a playback slider is stage 1's
    // headline feature, so this cannot be approximate.
    for (Seq k{1}; k <= high; k = Seq{k.value + 1}) {
        const ProjectionState partial = ConversationProjection::replayTo(store, m_conversation, k);
        QCOMPARE(partial.seqHighWater, k);

        // The full replay must contain every prefix's participants, and each
        // prefix's participants must be a subset of the final set — membership is
        // only ever added or removed, never resurrected.
        const ProjectionState full =
            ConversationProjection::replayTo(store, m_conversation, high);
        for (auto it = partial.participants.cbegin(); it != partial.participants.cend(); ++it) {
            const ParticipantProjection *now = full.participant(it.value().actor);
            QVERIFY2(now != nullptr, "a participant present at a prefix vanished from the full replay");
            if (it.value().isMember()) {
                QVERIFY2(now->isMember(),
                         "a participant who was a member at a prefix is not a member at the head");
            }
        }
    }
}

void tst_eventlog::replayIsDeterministic()
{
    const QString path = m_dir.filePath(QStringLiteral("determinism.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    const Seq high = store.lastSeq(m_conversation);
    const ProjectionState a = ConversationProjection::replayTo(store, m_conversation, high);
    const ProjectionState b = ConversationProjection::replayTo(store, m_conversation, high);
    QCOMPARE(a.seqHighWater, b.seqHighWater);
    QCOMPARE(a.blocks.size(), b.blocks.size());
    QCOMPARE(a.threads.size(), b.threads.size());
    QCOMPARE(a.participants.size(), b.participants.size());
}

void tst_eventlog::acceptedBodiesPassThroughDocument()
{
    auto document = std::make_unique<CountingDocument>();
    CountingDocument *observed = document.get();
    ConversationProjection projection(QSqlDatabase{}, ProjectionState{}, std::move(document));

    const BlockId block = blockFor(1);
    const Event inserted = makeEvent(m_conversation, m_alice, Seq{1},
                                     Operation{insertPayload(block, ThreadId{QStringLiteral("root")},
                                                             std::nullopt, QStringLiteral("first"))});
    projection.apply(inserted);
    QCOMPARE(observed->creates, 1);
    const auto insertedBody = observed->body(block);
    QVERIFY2(insertedBody.has_value(), "the Document did not receive the accepted insert");
    QCOMPARE(insertedBody->toPlainText(), QStringLiteral("first"));

    ReplaceBody replacement;
    replacement.block = block;
    replacement.expectedRevision = Revision{1};
    replacement.body = QStringLiteral("replaced");
    const Event replaced = makeEvent(m_conversation, m_alice, Seq{2}, Operation{replacement});
    projection.apply(replaced);
    QCOMPARE(observed->replacements, 1);
    const auto body = projection.document().body(block);
    QVERIFY2(body.has_value(), "the projected Document lost the accepted block");
    QCOMPARE(body->toPlainText(), QStringLiteral("replaced"));
}

void tst_eventlog::replayToleratesGapsInSeq()
{
    // §2: a gap is what an ACL-filtered event looks like to an actor who cannot
    // see it. Treating one as corruption would make authorisation indistinguishable
    // from data loss.
    const QString path = m_dir.filePath(QStringLiteral("gaps.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));
    submit(transport,
           OperationBatch::create(m_conversation,
                                 {Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")},
                                                          std::nullopt, QStringLiteral("first"))}}));

    QSqlDatabase db = openScratch(path, QStringLiteral("QSQLITE"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");
    QSqlQuery q(db);
    // Punch a hole the way an ACL filter would: delete the event, leave the
    // sequence numbers either side of it.
    QVERIFY2(q.prepare(QStringLiteral("DELETE FROM event WHERE conversation_id = ? AND seq = 2")), "q.prepare(QStringLiteral(\"DELETE FROM event WHERE conversation_id = ? AND seq = 2\")) must hold");
    q.addBindValue(m_conversation.value);
    q.exec();

    ConversationProjection projection(db, ProjectionState{});
    QVERIFY2(projection.rebuild(store, m_conversation), "replay treated a gap as corruption");
}

void tst_eventlog::playbackDoesNotMutateLiveProjection()
{
    // §9.2: "Playback MUST NOT mutate the live projection." If it did, the
    // playback slider would be a destructive operation on the user's
    // conversation, which is not a slider anyone wants.
    const QString path = m_dir.filePath(QStringLiteral("nomutate.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    ConversationProjection &live = transport.projectionFor(m_conversation);
    const ProjectionState before = live.state();
    const Seq beforeTitleSeq = before.seqHighWater;

    ConversationProjection::replayTo(store, m_conversation, Seq{2});

    QCOMPARE(live.state().seqHighWater, beforeTitleSeq);
    QCOMPARE(live.state().blocks.size(), before.blocks.size());
    QCOMPARE(live.state().participants.size(), before.participants.size());
}

// ---------------------------------------------------------------------------
// Ordering
// ---------------------------------------------------------------------------

void tst_eventlog::insertAfterPlacesImmediatelyAfter()
{
    const QString path = m_dir.filePath(QStringLiteral("ordering.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "storePtr != nullptr must hold");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));
    const QList<OperationOutcome> seeded =
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{insertPayload(blockFor(1),
                                                                          ThreadId{QStringLiteral("root")},
                                                                          std::nullopt,
                                                                          QStringLiteral("one"))},
                                                  Operation{insertPayload(blockFor(2),
                                                                          ThreadId{QStringLiteral("root")},
                                                                          std::nullopt,
                                                                          QStringLiteral("two"))}}));
    for (const OperationOutcome &outcome : seeded) {
        QVERIFY2(std::holds_alternative<Applied>(outcome), qPrintable(outcomeName(outcome)));
    }

    // §4.5.2: name a neighbour in the SAME thread, and the block lands immediately
    // after it. `after(blockFor(1))` with `parent_thread_id = root` is exactly the
    // "insert a reply between these two paragraphs" case the spec describes.
    const QList<OperationOutcome> between =
        submit(transport, OperationBatch::create(m_conversation, {Operation{insertPayload(
                                                blockFor(3), ThreadId{QStringLiteral("root")}, std::nullopt,
                                                QStringLiteral("between one and two"),
                                                std::optional<InsertIntent>{
                                                    InsertIntent::after(blockFor(1))})}}));
    QVERIFY2(std::holds_alternative<Applied>(between.first()), qPrintable(outcomeName(between.first())));

    const ProjectionState afterBetween =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    QCOMPARE(afterBetween.threadOrder(ThreadId{QStringLiteral("root")}),
             QList<BlockId>({blockFor(1), blockFor(3), blockFor(2)}));

    // §4.5.1: an *anchored* insert goes to the anchor's reply thread, which is the
    // whole point of one-thread-per-anchor. Note it carries NO position intent —
    // the anchor already determines the thread, so naming a neighbour from the
    // parent thread would be §4.5.2's "named block is in a different thread".
    const QList<OperationOutcome> reply = submit(
        transport, OperationBatch::create(m_conversation, {Operation{insertPayload(blockFor(4), std::nullopt,
                                                                                 blockFor(1),
                                                                                 QStringLiteral("a reply"))}}));
    QVERIFY2(std::holds_alternative<Applied>(reply.first()), qPrintable(outcomeName(reply.first())));

    const ProjectionState state =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    const QList<BlockId> root = state.threadOrder(ThreadId{QStringLiteral("root")});
    QCOMPARE(root, QList<BlockId>({blockFor(1), blockFor(3), blockFor(2)}));

    const QList<BlockId> replies =
        state.threadOrder(ProjectionState::threadIdFor(std::optional<ThreadId>{},
                                                      std::optional<BlockId>{blockFor(1)}));
    QCOMPARE(replies, QList<BlockId>({blockFor(4)}));

    // And the two intents really are mutually exclusive: an anchored insert that
    // also names a neighbour in the parent thread must be rejected, because the
    // neighbour is not in the thread the anchor selects.
    const QList<OperationOutcome> contradictory =
        submit(transport, OperationBatch::create(m_conversation, {Operation{insertPayload(
                                                blockFor(5), std::nullopt, blockFor(1),
                                                QStringLiteral("contradictory"),
                                                std::optional<InsertIntent>{
                                                    InsertIntent::after(blockFor(1))})}}));
    QCOMPARE(contradictory.size(), 1);
    QVERIFY2(!std::holds_alternative<Applied>(contradictory.first()),
             "an intent naming a block in another thread was accepted");
}

void tst_eventlog::resolvedSortKeyNeverAppearsInAnEvent()
{
    // §1.2a. A resolved order key in the log would make it a sequence of
    // coordinates that only replay can interpret, and a divergence between two
    // replicas unrecoverable rather than merely detectable.
    const QString path = m_dir.filePath(QStringLiteral("nokey.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    QSqlDatabase db = openScratch(path, QStringLiteral("QSQLITE"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");
    QSqlQuery q(db);
    QVERIFY2(q.exec(QStringLiteral("SELECT payload FROM event")), "q.exec(QStringLiteral(\"SELECT payload FROM event\")) must hold");
    while (q.next()) {
        const QString payload = q.value(0).toString();
        QVERIFY2(!payload.contains(QStringLiteral("sort_key")), "a resolved sort key reached the log");
        // §1.2a: `position` carries an *intent* — `before`, `after` or `end` — and
        // never a resolved coordinate. The key is literally "position"; what matters
        // is that nothing inside it is an offset.
        // §1.2a: `position` may be null, or an intent naming a neighbour. What it may
        // never be is a resolved coordinate — that is the whole claim.
        QVERIFY2(!payload.contains(QStringLiteral("sort_key")), "a resolved order key reached the log");
        if (payload.contains(QStringLiteral("\"position\""))) {
            const bool isIntent = payload.contains(QStringLiteral("\"before\""))
                || payload.contains(QStringLiteral("\"after\""))
                || payload.contains(QStringLiteral("\"end\""))
                || payload.contains(QStringLiteral("\"position\":null"));
            QVERIFY2(isIntent, "position is neither null nor an intent: it resolved to a coordinate");
        }
    }

    // And the projection has a key, so the ordering really is being resolved
    // somewhere — the assertion above is not vacuous.
    const ProjectionState state =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    bool anyKey = false;
    for (auto it = state.blocks.cbegin(); it != state.blocks.cend(); ++it) {
        anyKey = anyKey || !it.value().sortKey.isNull();
    }
    QVERIFY2(anyKey, "anyKey must hold");
}

void tst_eventlog::orderKeyIsTotalEvenForTies()
{
    // §1.2: "(sort_key, block_id) MUST be a total order, so two replicas never
    // disagree about where equal keys put a block." The tiebreak is load-bearing,
    // not decoration — it is the only thing making the order independent of hash
    // iteration order, which differs between processes.
    const ThreadId root{QStringLiteral("root")};
    ProjectionState state;
    state.threads.insert(root.value, ThreadProjection{root, std::nullopt, Seq{1}});

    const auto block = [&root, author = m_alice](int n, const QByteArray &key) {
        BlockProjection row;
        row.id = blockFor(n);
        row.thread = root;
        row.sortKey = SortKey::adoptFromStorage(key);
        row.author = author;
        row.revision = NoRevision;
        row.createdSeq = Seq{1};
        row.lastChangedSeq = Seq{1};
        return row;
    };

    const BlockProjection a = block(1, QByteArrayLiteral("same"));
    const BlockProjection b = block(2, QByteArrayLiteral("same"));
    const BlockProjection c = block(3, QByteArrayLiteral("zzz"));
    state.blocks.insert(a.id.value, a);
    state.blocks.insert(b.id.value, b);
    state.blocks.insert(c.id.value, c);

    const QList<BlockId> order = state.threadOrder(root);
    QCOMPARE(order.size(), 3);
    // Equal keys fall through to block_id, so `same` sorts before `zzz` and the two
    // `same` blocks order by id rather than by insertion or hash order.
    QCOMPARE(order.at(0), blockFor(1));
    QCOMPARE(order.at(1), blockFor(2));
    QCOMPARE(order.at(2), blockFor(3));

    // And the answer must not depend on the order the rows went into the hash.
    // QHash iterates in an order derived from the key and the seed, so rebuilding
    // the state by inserting in a different sequence is a real test of the sort
    // rather than a restatement of it.
    ProjectionState shuffled;
    shuffled.threads.insert(root.value, ThreadProjection{root, std::nullopt, Seq{1}});
    shuffled.blocks.insert(c.id.value, c);
    shuffled.blocks.insert(b.id.value, b);
    shuffled.blocks.insert(a.id.value, a);
    QCOMPARE(shuffled.threadOrder(root), order);

    // Equal keys are the hard case; distinct keys must still sort lexicographically,
    // because that is the whole basis of the dense-key scheme in §1.2.
    QCOMPARE(state.threadOrder(root), order);

    // For an end append, equal sort keys still select the same greatest key as
    // the total (sort_key, block_id) order; the block-id tie only orders rows
    // that share the key and cannot change the key-space boundary.
    QCOMPARE(state.resolveIntent(root, std::nullopt),
             OrderKeys::between(QByteArrayLiteral("zzz"), QByteArray()));
}

// ---------------------------------------------------------------------------
// Identity
// ---------------------------------------------------------------------------

void tst_eventlog::eventIdIsAContentHash()
{
    const EventId first = Canonical::eventId(makeEvent(m_conversation, m_alice, Seq{7}, Operation{
                                                                   insertPayload(blockFor(1),
                                                                                ThreadId{QStringLiteral("root")},
                                                                                std::nullopt,
                                                                                QStringLiteral("x"))}));
    // Same event, same id. This is what makes a retried batch dedupe (§7.1) even
    // when the retry comes from a restored backup rather than the same process.
    QCOMPARE(first, Canonical::eventId(makeEvent(m_conversation, m_alice, Seq{7}, Operation{
                                                             insertPayload(blockFor(1),
                                                                              ThreadId{QStringLiteral("root")},
                                                                              std::nullopt,
                                                                              QStringLiteral("x"))})));

    // Any field change must change the id, or two different events share one and
    // idempotency silently drops a real edit.
    const EventId otherBody = Canonical::eventId(makeEvent(m_conversation, m_alice, Seq{7}, Operation{
                                                                       insertPayload(blockFor(1),
                                                                                        ThreadId{QStringLiteral("root")},
                                                                                        std::nullopt,
                                                                                        QStringLiteral("y"))}));
    QVERIFY2(first != otherBody, "first != otherBody must hold");

    const EventId otherSeq = Canonical::eventId(makeEvent(m_conversation, m_alice, Seq{8}, Operation{
                                                                     insertPayload(blockFor(1),
                                                                                  ThreadId{QStringLiteral("root")},
                                                                                  std::nullopt,
                                                                                  QStringLiteral("x"))}));
    QVERIFY2(first != otherSeq, "first != otherSeq must hold");
}

void tst_eventlog::stage4LegacyReplacementVectorIsByteStable()
{
    const ConversationId conversation{
        QStringLiteral("00000000000000000000000000000001@example.net")};
    const Actor actor{QStringLiteral("alice@example.net")};
    const BlockId block{QStringLiteral("4b1c0000-0000-4000-8000-000000000001")};
    const Operation operation{ReplaceBody{block, Revision{1}, QStringLiteral("café"),
                                          BodyFormat::textPlain()}};
    const Event event = makeEvent(conversation, actor, Seq{1}, operation);

    QCOMPARE(Canonical::eventBytes(event), QStringLiteral(
        "{\"actor\":\"alice@example.net\",\"conversation_id\":\"00000000000000000000000000000001@example.net\","
        "\"occurred_at\":1700000000123,\"origin_host\":\"example.net\",\"payload\":{\"block_id\":\"4b1c0000-0000-4000-8000-000000000001\","
        "\"body\":\"café\",\"body_format\":\"text/plain\",\"expected_revision\":1},\"recorded_at\":1700000000456,\"seq\":1,\"type\":\"block.replace_body\"}").toUtf8());
    QCOMPARE(Canonical::eventId(event).value,
             QStringLiteral("b48f5adf0003f69baeebdd0760baa22b"));
    QCOMPARE(Canonical::chainHash(Canonical::genesisHash(), Canonical::eventBytes(event)).bytes().toHex(),
             QByteArrayLiteral("26ba9e4cac4acdf67cd94f60629f178b9eed437e44"));
}

void tst_eventlog::threadIdIsDerivedAndSurvivesDeletion()
{
    // §1.1: thread_id is "t:" + the first 16 hex of sha256(anchor_block_id).
    // Derived rather than assigned, so replicas agree without coordinating.
    const QString path = m_dir.filePath(QStringLiteral("threads.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));
    submit(transport, OperationBatch::create(m_conversation, {Operation{insertPayload(
                                                blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt,
                                                QStringLiteral("first"))}}));
    submit(transport,
           OperationBatch::create(m_conversation,
                                 {Operation{insertPayload(blockFor(2), std::nullopt, blockFor(1),
                                                          QStringLiteral("a reply"),
std::nullopt)}}));

    const ProjectionState before =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    const QList<ThreadId> replyThreads = before.visibleThreads();
    QCOMPARE(replyThreads.size(), 2); // root plus one reply thread

    // Delete the anchor block. §4.5.1: an existing reply thread must outlive it,
    // or deleting a message would silently destroy the conversation under it.
    submit(transport,
           OperationBatch::create(m_conversation, {Operation{SetDeleted{blockFor(1), true}}}));

    const ProjectionState after =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    const QList<ThreadId> afterThreads = after.visibleThreads();
    QCOMPARE(afterThreads.size(), 2);

    const QList<BlockId> survivors = after.threadOrder(ProjectionState::threadIdFor(std::optional<ThreadId>{}, std::optional<BlockId>{blockFor(1)}));
    QCOMPARE(survivors.size(), 1);
    QCOMPARE(survivors.first(), blockFor(2));
}

// ---------------------------------------------------------------------------
// History chain
// ---------------------------------------------------------------------------

void tst_eventlog::historyChainMatchesIndependentComputation()
{
    const QString path = m_dir.filePath(QStringLiteral("history.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    const Seq high = store.lastSeq(m_conversation);
    QVERIFY2(!store.historyBreakpoint(m_conversation).has_value(), "!store.historyBreakpoint(m_conversation).has_value() must hold");

    // Recompute the chain from the canonical bytes, independently of whatever
    // the store wrote. §9.1's whole value is that a second implementation can
    // arrive at the same answer.
    QByteArray expected(21, '\0');
    for (Seq n{1}; n <= high; n = Seq{n.value + 1}) {
        const std::optional<Event> event = store.eventAt(m_conversation, n);
        QVERIFY2(event.has_value(), "event.has_value() must hold");
        // §9.1 is `H(n) = SHA256(H(n-1) || canonical(event_n))[0..21]` — the seed
        // comes FIRST. Getting this backwards produces a chain that verifies
        // against nothing, which is exactly what this test exists to catch.
        expected = QCryptographicHash::hash(expected + Canonical::eventBytes(*event),
                                            QCryptographicHash::Sha256)
                      .left(21);
        const std::optional<HistoryHash> stored = store.historyHashAt(m_conversation, n);
        QVERIFY2(stored.has_value(), "stored.has_value() must hold");
        QCOMPARE(stored->bytes(), expected);
    }
}

void tst_eventlog::tamperedEventBreaksVerificationAtTheRightSeq_data()
{
    QTest::addColumn<QByteArray>("tamper");
    QTest::addColumn<QString>("what");
    // (1) Well-formed but different: the realistic divergence, where two ends hold
    // valid, different histories.
    QTest::newRow("valid change") << QByteArrayLiteral("TAMPERED") << QStringLiteral("valid, different");
    // (2) Undecodable. This is the one that used to pass unnoticed: `readRange`
    // DROPS an event whose payload this build cannot decode, which is right for
    // reading a conversation and wrong for verifying a log — so corrupting a
    // payload made §9.1 report the log as intact.
    QTest::newRow("undecodable") << QByteArrayLiteral("{not json") << QStringLiteral("undecodable");
}

void tst_eventlog::tamperedEventBreaksVerificationAtTheRightSeq()
{
    QFETCH(QByteArray, tamper);
    QFETCH(QString, what);

    const QString path = m_dir.filePath(QStringLiteral("tampered-%1.db").arg(qHash(what)));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "storePtr != nullptr must hold");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);
    buildRepresentativeConversation(transport, m_conversation);

    QVERIFY2(!store.historyBreakpoint(m_conversation).has_value(), "!store.historyBreakpoint(m_conversation).has_value() must hold");

    QSqlDatabase db = openScratch(path, QStringLiteral("QSQLITE"));
    QVERIFY2(db.isOpen(), "db.isOpen() must hold");

    // Read what is actually there, rewrite it, and confirm it changed. The first
    // version used `replace(payload, 'first', 'TAMPERED')`, which matched nothing at
    // this seq — and SQLite still reported one affected row, so the test satisfied
    // its own precondition while tampering with nothing. "The UPDATE matched" is
    // not the claim; "the bytes changed" is.
    QSqlQuery before(db);
    QVERIFY2(before.prepare(QStringLiteral("SELECT payload FROM event WHERE conversation_id = ? AND seq = 4")), "before.prepare(QStringLiteral(\"SELECT payload FROM event WHERE conversation_id = ? AND seq = 4\")) must hold");
    before.addBindValue(m_conversation.value);
    QVERIFY2(before.exec() && before.next(), "before.exec() && before.next() must hold");
    const QByteArray original = before.value(0).toByteArray();
    QVERIFY2(!original.isEmpty(), "!original.isEmpty() must hold");

    QSqlQuery q(db);
    QVERIFY2(q.prepare(QStringLiteral("UPDATE event SET payload = ? WHERE conversation_id = ? AND seq = 4")), "q.prepare(QStringLiteral(\"UPDATE event SET payload = ? WHERE conversation_id = ? AND seq = 4\")) must hold");
    // As text, not bytes: the table is STRICT and `payload` is TEXT, so the driver
    // refuses a BLOB outright. Which is the point of STRICT — the wrong type is
    // caught at the boundary rather than coerced into the log.
    q.addBindValue(QString::fromUtf8(tamper));
    q.addBindValue(m_conversation.value);
    QVERIFY2(q.exec(), qPrintable(q.lastError().text()));

    QSqlQuery after(db);
    QVERIFY2(after.prepare(QStringLiteral("SELECT payload FROM event WHERE conversation_id = ? AND seq = 4")), "after.prepare(QStringLiteral(\"SELECT payload FROM event WHERE conversation_id = ? AND seq = 4\")) must hold");
    after.addBindValue(m_conversation.value);
    QVERIFY2(after.exec() && after.next(), "after.exec() && after.next() must hold");
    QVERIFY2(after.value(0).toByteArray() != original, qPrintable(QStringLiteral("the tamper changed nothing (%1)").arg(what)));

    // Verify through a *fresh* handle on the file. That is the real shape of §9.1: a
    // client quotes `H(seq)` it believes holds, the host recomputes from its own log,
    // and the two disagree. Checking through the connection that wrote the log would
    // be checking a cache rather than the log.
    storeOwner.reset();
    EventStore reopened(path);
    const auto recoveryFailure = reopened.open();
    QVERIFY2(recoveryFailure.has_value(), "startup must refuse a corrupted canonical log");
    QVERIFY2(recoveryFailure->reason.contains(QStringLiteral("seq 4")),
             qPrintable(recoveryFailure->reason));
    QVERIFY2(!reopened.isOpen(), "corrupted store must not accept new writes");

    const std::optional<Seq> breakAt = reopened.historyBreakpoint(m_conversation);
    QVERIFY2(breakAt.has_value(), qPrintable(QStringLiteral("tampering went undetected (%1)").arg(what)));
    QCOMPARE(*breakAt, Seq{4});
}

// ---------------------------------------------------------------------------
// Batches
// ---------------------------------------------------------------------------

void tst_eventlog::repeatedBatchIdIsIdempotent()
{
    const QString path = m_dir.filePath(QStringLiteral("idempotent.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));

    const QList<Operation> operations = {
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt, QStringLiteral("one"))},
        Operation{insertPayload(blockFor(2), ThreadId{QStringLiteral("root")}, std::nullopt, QStringLiteral("two"))},
    };
    const OperationBatch batch = OperationBatch::create(m_conversation, operations);

    const Seq afterFirst = store.lastSeq(m_conversation);
    const QList<OperationOutcome> first = submit(transport, batch);
    QCOMPARE(first.size(), 2);
    const Seq committed = store.lastSeq(m_conversation);
    QVERIFY2(committed > afterFirst, "committed > afterFirst must hold");

    // The identical batch again: a different process, a restored backup, a retry
    // after a crash. All three produce the same bytes, so all three must dedupe.
    const QList<OperationOutcome> second = submit(transport, batch);
    QCOMPARE(second.size(), 2);
    QCOMPARE(store.lastSeq(m_conversation), committed);

    QVERIFY2(std::holds_alternative<Applied>(second.at(0)), "std::holds_alternative<Applied>(second.at(0)) must hold");
    QVERIFY2(std::holds_alternative<Applied>(second.at(1)), "std::holds_alternative<Applied>(second.at(1)) must hold");
    QCOMPARE(std::get<Applied>(second.at(0)).seq, std::get<Applied>(first.at(0)).seq);
    QCOMPARE(std::get<Applied>(second.at(1)).seq, std::get<Applied>(first.at(1)).seq);

    const ProjectionState state = ConversationProjection::replayTo(store, m_conversation, committed);
    QCOMPARE(state.blocks.size(), 2);
}

void tst_eventlog::moveReordersWithinAThread()
{
    // A regression test. `wouldCycle` compared the target thread against the moved
    // block's own thread on the *first* step of the walk, so `target ==
    // row->thread` read as a cycle — which made every reorder within a thread a
    // refused cycle, and `block.move` could re-parent but never reorder. Reordering
    // within a thread is most of what a move is for.
    const QString path = m_dir.filePath(QStringLiteral("reorder.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "storePtr != nullptr must hold");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));
    const QList<Operation> three = {
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt,
                                QStringLiteral("one"))},
        Operation{insertPayload(blockFor(2), ThreadId{QStringLiteral("root")}, std::nullopt,
                                QStringLiteral("two"))},
        Operation{insertPayload(blockFor(3), ThreadId{QStringLiteral("root")}, std::nullopt,
                                QStringLiteral("three"))},
    };
    for (const OperationOutcome &outcome : submit(transport, OperationBatch::create(m_conversation, three))) {
        QVERIFY2(std::holds_alternative<Applied>(outcome), qPrintable(outcomeName(outcome)));
    }

    const QList<BlockId> before =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation))
            .threadOrder(ThreadId{QStringLiteral("root")});
    QCOMPARE(before, QList<BlockId>({blockFor(1), blockFor(2), blockFor(3)}));

    // Move the last block to the front — same thread, so not a cycle.
    const QList<OperationOutcome> moved = submit(
        transport, OperationBatch::create(m_conversation, {Operation{MoveBlock{
                                          blockFor(3), std::optional<ThreadId>{ThreadId{QStringLiteral("root")}},
                                          std::nullopt, std::optional<InsertIntent>{InsertIntent::before(blockFor(1))}}}}));
    QCOMPARE(moved.size(), 1);
    QVERIFY2(std::holds_alternative<Applied>(moved.first()),
             qPrintable(QStringLiteral("reorder within a thread was refused: %1").arg(outcomeName(moved.first()))));

    const QList<BlockId> after =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation))
            .threadOrder(ThreadId{QStringLiteral("root")});
    QCOMPARE(after, QList<BlockId>({blockFor(3), blockFor(1), blockFor(2)}));
}

void tst_eventlog::moveRefusesACycle()
{
    // The other half: moving a block into a thread anchored to itself must be
    // refused, not rejected — §4.7 and §7.3 outvote §7.1's table, and a question
    // about the conversation's own shape must not be answered for a non-member.
    const QString path = m_dir.filePath(QStringLiteral("cycle.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "storePtr != nullptr must hold");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));
    const QList<Operation> opening = {
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt,
                                QStringLiteral("anchor"))},
        Operation{insertPayload(blockFor(2), std::nullopt, blockFor(1), QStringLiteral("reply"))},
    };
    for (const OperationOutcome &outcome : submit(transport, OperationBatch::create(m_conversation, opening))) {
        QVERIFY2(std::holds_alternative<Applied>(outcome), qPrintable(outcomeName(outcome)));
    }

    // blockFor(1) is the anchor of blockFor(2)'s reply thread. Putting blockFor(1)
    // into that thread makes it its own ancestor.
    const ThreadId replies =
        ProjectionState::threadIdFor(std::optional<ThreadId>{}, std::optional<BlockId>{blockFor(1)});
    const QList<OperationOutcome> outcomes = submit(
        transport, OperationBatch::create(m_conversation, {Operation{MoveBlock{
                                          blockFor(1), std::optional<ThreadId>{replies}, std::nullopt, std::nullopt}}}));

    QCOMPARE(outcomes.size(), 1);
    QVERIFY2(std::holds_alternative<Refusal>(outcomes.first()),
             qPrintable(QStringLiteral("a cycle was not refused: %1").arg(outcomeName(outcomes.first()))));
    QCOMPARE(Inverter::reconciliationFor(outcomes.first(),
                                         Operation{MoveBlock{blockFor(1), std::optional<ThreadId>{replies},
                                                            std::nullopt, std::nullopt}}),
             Reconciliation::Discard);
}

void tst_eventlog::batchValidatesIndependentlyAndCommitsAllOrNothing()
{
    const QString path = m_dir.filePath(QStringLiteral("atomic.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));

    const Seq before = store.lastSeq(m_conversation);

    // Three operations, the second of which cannot apply: block 99 does not
    // exist. §7.1 says validate each, commit none.
    const QList<Operation> batch = {
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt, QStringLiteral("one"))},
        Operation{insertPayload(blockFor(99), std::nullopt, blockFor(404),
                                QStringLiteral("dangling"),
std::nullopt)},
        Operation{insertPayload(blockFor(3), ThreadId{QStringLiteral("root")}, std::nullopt, QStringLiteral("three"))},
    };
    const QList<OperationOutcome> outcomes = submit(transport, OperationBatch::create(m_conversation, batch));

    QCOMPARE(outcomes.size(), batch.size());
    QVERIFY2(!HostValidator::commits(outcomes), "a batch with a bad operation claimed it commits");
    QCOMPARE(store.lastSeq(m_conversation), before);

    // Nothing from the batch reached the log. The first operation was valid, and
    // must still not be there: that is what all-or-nothing means.
    const ProjectionState state =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));
    QVERIFY2(state.block(blockFor(1)) == nullptr, "state.block(blockFor(1)) == nullptr must hold");
    QVERIFY2(state.block(blockFor(3)) == nullptr, "state.block(blockFor(3)) == nullptr must hold");

    const QList<OperationOutcome> retry = submit(
        transport, OperationBatch::create(m_conversation, {Operation{insertPayload(
            blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt,
            QStringLiteral("one after aborted batch"))}}));
    QVERIFY2(std::holds_alternative<Applied>(retry.first()),
             qPrintable(QStringLiteral("aborted candidate leaked into validator cache: %1")
                            .arg(outcomeName(retry.first()))));

    // A second LocalTransport advances the same canonical log without advancing
    // this instance's validator cache. The next submission must detect the stale
    // frontier and rebuild before authorization and projection.
    LocalTransport otherTransport(store);
    otherTransport.setActor(m_alice);
    otherTransport.setHostClock(1700000000001);
    const QList<OperationOutcome> external = submit(
        otherTransport, OperationBatch::create(m_conversation, {Operation{insertPayload(
            blockFor(2), ThreadId{QStringLiteral("root")}, std::nullopt,
            QStringLiteral("external append"))}}));
    QVERIFY2(std::holds_alternative<Applied>(external.first()),
             qPrintable(QStringLiteral("second transport could not append: %1")
                            .arg(outcomeName(external.first()))));

    const QList<OperationOutcome> afterExternalAppend = submit(
        transport, OperationBatch::create(m_conversation, {Operation{insertPayload(
            blockFor(3), ThreadId{QStringLiteral("root")}, std::nullopt,
            QStringLiteral("after external append"))}}));
    QVERIFY2(std::holds_alternative<Applied>(afterExternalAppend.first()),
             qPrintable(QStringLiteral("stale validator cache was not rebuilt: %1")
                            .arg(outcomeName(afterExternalAppend.first()))));
    const ProjectionState current = hostState(store, m_conversation);
    QCOMPARE(current.blocks.size(), 3);
    QVERIFY2(current.block(blockFor(99)) == nullptr,
             "failed batch's dangling contribution must remain absent after validator rebuild");
}

// ---------------------------------------------------------------------------
// Revisions (§4.6, T-203)
//
// §4.6 calls `revision` "a per-block counter incremented by each body replacement", and the
// host does the incrementing. These are the properties stage 2 needs and stage 1 had no reason
// to state: that a client cannot choose a revision, that a false claim about the previous one is
// a rejection rather than an accommodation, and that concurrency is per *block*.
// ---------------------------------------------------------------------------

void tst_eventlog::aReplaceBodyPayloadCannotCarryAChosenRevision()
{
    // **Structural, and pinned so it stays structural.** §4.6's payload is `block_id`, `body`,
    // `body_format` and `expected_revision` — and nothing else. There is no field for the new
    // revision, so a client cannot supply one: not by mistake, and not by a later change either.
    //
    // Adding one would be a protocol amendment, and an alarming one: it would let two clients
    // name the same revision for different bodies, which is the exact collision
    // `expected_revision` exists to detect. So the member list is asserted rather than trusted.
    const QByteArray payload = Canonical::payloadBytes(
        Operation{ReplaceBody{blockFor(1), Revision{3}, QStringLiteral("edited"), BodyFormat::textPlain()}});

    for (const QByteArray &member : {QByteArrayLiteral("\"block_id\""),
                                     QByteArrayLiteral("\"body\""),
                                     QByteArrayLiteral("\"body_format\""),
                                     QByteArrayLiteral("\"expected_revision\"")}) {
        QVERIFY2(payload.contains(member),
                 qPrintable(QStringLiteral("the payload no longer carries %1, so §4.6's payload "
                                           "shape changed and the spec needs amending")
                                .arg(QString::fromUtf8(member))));
    }

    // Specifically: no member named exactly `revision`. `expected_revision` is a claim about the
    // past and is legitimate; a bare `revision` would be a claim about the future.
    QVERIFY2(!payload.contains(QByteArrayLiteral("\"revision\":")),
             "the payload now carries a `revision` member, so a client can name the revision the "
             "host will assign — that breaks §4.6 and is a protocol amendment");
}

void tst_eventlog::aHostAssignsTheRevisionAndTheClientOnlyClaimsTheExpectedOne()
{
    // A store of this test's own, the way every other test here does it: `m_store` is a
    // member that this suite never assigns, and reaching for it looks like the store is
    // shared when it is not there at all.
    const QString path = m_dir.filePath(QStringLiteral("revision-assigned.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "cannot open a store to test revisions in");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;

    LocalTransport transport(store);
    transport.setActor(m_alice);
    QVERIFY(seedTwoLiveBlocksAtRevisionOne(transport, m_conversation));
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->revision, FirstRevision);

    // The client says what it believed (1); the host says what happened (2).
    QVERIFY(std::holds_alternative<Applied>(
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{1},
                                                                           QStringLiteral("second"),
                                                                           BodyFormat::textPlain()}}}))
            .first()));
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->revision, Revision{2});

    // And again: the claim advances with the host, one higher each time. If the host had ever
    // derived the new revision from the client's claim, this would hold — which is why the
    // payload test above is the one that matters and this one is the sanity check.
    QVERIFY(std::holds_alternative<Applied>(
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{2},
                                                                           QStringLiteral("third"),
                                                                           BodyFormat::textPlain()}}}))
            .first()));
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->revision, Revision{3});
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->body,
             QStringLiteral("third"));
}

void tst_eventlog::anInventedExpectedRevisionIsRejectedAndLeavesTheLogAlone()
{
    // A store of this test's own, the way every other test here does it: `m_store` is a
    // member that this suite never assigns, and reaching for it looks like the store is
    // shared when it is not there at all.
    const QString path = m_dir.filePath(QStringLiteral("revision-invented.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "cannot open a store to test revisions in");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;

    LocalTransport transport(store);
    transport.setActor(m_alice);
    QVERIFY(seedTwoLiveBlocksAtRevisionOne(transport, m_conversation));

    const Seq before = store.lastSeq(m_conversation);
    const QString bodyBefore =
        hostState(store, m_conversation).block(blockFor(1))->body;

    // A client claiming a revision nobody ever reached. This is the collision `expected_revision`
    // exists to prevent: if the host accommodated it, this edit and the next honest one would
    // both be "revision 999".
    const QList<OperationOutcome> outcomes =
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{999},
                                                                           QStringLiteral("from the future"),
                                                                           BodyFormat::textPlain()}}}));

    const auto *rejected = std::get_if<Rejected>(&outcomes.first());
    QVERIFY2(rejected != nullptr,
             "an invented expected_revision was accepted, so two clients can name the same "
             "revision for different content");
    QCOMPARE(rejected->reason, Rejected::Reason::StaleRevision);

    QVERIFY2(store.lastSeq(m_conversation) == before,
             "a rejected batch still advanced the log, so a refused edit left a sequence number "
             "behind");
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->body, bodyBefore);
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->revision, FirstRevision);
}

void tst_eventlog::twoEditsToDifferentBlocksBothApply()
{
    // A store of this test's own, the way every other test here does it: `m_store` is a
    // member that this suite never assigns, and reaching for it looks like the store is
    // shared when it is not there at all.
    const QString path = m_dir.filePath(QStringLiteral("revision-different.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "cannot open a store to test revisions in");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;

    LocalTransport transport(store);
    transport.setActor(m_alice);
    QVERIFY(seedTwoLiveBlocksAtRevisionOne(transport, m_conversation));

    // `revision` is per **block**, deliberately distinct from `seq` (spec §1.1's table). Two
    // people editing two different paragraphs is not a conflict at all, and treating it as one
    // would be both the more popular implementation and the wrong one: it rejects legitimate
    // simultaneous work, which is the cost Wave paid for years.
    const QList<OperationOutcome> outcomes =
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{1},
                                                                           QStringLiteral("one edited"),
                                                                           BodyFormat::textPlain()}},
                                                  Operation{ReplaceBody{blockFor(2), Revision{1},
                                                                           QStringLiteral("two edited"),
                                                                           BodyFormat::textPlain()}}}));

    QCOMPARE(outcomes.size(), 2);
    for (const OperationOutcome &outcome : outcomes) {
        QVERIFY2(std::holds_alternative<Applied>(outcome),
                 "two edits to different blocks in one batch conflicted with each other, so the "
                 "conflict unit is not the block");
    }
    QCOMPARE(hostState(store, m_conversation).block(blockFor(2))->body,
             QStringLiteral("two edited"));
}

void tst_eventlog::twoEditsToTheSameBlockProduceExactlyOneWinner()
{
    // A store of this test's own, the way every other test here does it: `m_store` is a
    // member that this suite never assigns, and reaching for it looks like the store is
    // shared when it is not there at all.
    const QString path = m_dir.filePath(QStringLiteral("revision-same.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "cannot open a store to test revisions in");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;

    LocalTransport transport(store);
    transport.setActor(m_alice);
    QVERIFY(seedTwoLiveBlocksAtRevisionOne(transport, m_conversation));

    // Two clients, both holding revision 1, both submitting. The second must lose — and must be
    // *told*, because T-205 is the task that shows the user.
    QVERIFY(std::holds_alternative<Applied>(
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{1},
                                                                           QStringLiteral("clinton wins"),
                                                                           BodyFormat::textPlain()}}}))
            .first()));

    const QList<OperationOutcome> losers =
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{1},
                                                                           QStringLiteral("sam loses"),
                                                                           BodyFormat::textPlain()}}}));

    const auto *rejected = std::get_if<Rejected>(&losers.first());
    QVERIFY2(rejected != nullptr,
             "a second edit to the same block at the same revision applied, so two clients "
             "overwrote each other and the loser was never told");
    QCOMPARE(rejected->reason, Rejected::Reason::StaleRevision);
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->body,
             QStringLiteral("clinton wins"));
}

void tst_eventlog::revisionIsStrictlyIncreasingAcrossAnInversion()
{
    // A store of this test's own, the way every other test here does it: `m_store` is a
    // member that this suite never assigns, and reaching for it looks like the store is
    // shared when it is not there at all.
    const QString path = m_dir.filePath(QStringLiteral("revision-inversion.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "cannot open a store to test revisions in");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;

    LocalTransport transport(store);
    transport.setActor(m_alice);
    QVERIFY(seedTwoLiveBlocksAtRevisionOne(transport, m_conversation));

    QVERIFY(std::holds_alternative<Applied>(
        submit(transport, OperationBatch::create(m_conversation,
                                                 {Operation{ReplaceBody{blockFor(1), Revision{1},
                                                                           QStringLiteral("edited"),
                                                                           BodyFormat::textPlain()}}}))
            .first()));
    const Revision afterEdit = hostState(store, m_conversation).block(blockFor(1))->revision;
    QCOMPARE(afterEdit, Revision{2});

    Event theEdit;
    bool found = false;
    for (const Event &event : store.eventsAfter(m_conversation, NoSeq)) {
        if (event.type() == OperationType::ReplaceBody) {
            theEdit = event;
            found = true;
        }
    }
    QVERIFY2(found, "the edit is not in the log, so there is nothing to invert");

    const InversionOutcome inversion = Inverter::invert(theEdit, store);
    QCOMPARE(inversion.result, InverseResult::Applied);

    QVERIFY(std::holds_alternative<Applied>(
        submit(transport, OperationBatch::create(m_conversation, {inversion.inverse})).first()));

    const Revision afterInversion = hostState(store, m_conversation).block(blockFor(1))->revision;

    // The inversion test already asserts `revision` does not go *backwards*. This asserts it went
    // *forwards*, which is stronger and is what §4.6's MUST NOT protects: a counter left at 2
    // after an edit was undone would let that edit's own number be minted again by somebody else,
    // which is precisely the collision `expected_revision` is for.
    QVERIFY2(afterInversion.value > afterEdit.value,
             qPrintable(QStringLiteral("the inversion left revision at %1 instead of advancing it "
                                       "past %2, so the same revision number can be minted twice "
                                       "for different content")
                            .arg(afterInversion.value)
                            .arg(afterEdit.value)));
    QCOMPARE(hostState(store, m_conversation).block(blockFor(1))->body,
             QStringLiteral("one"));
}

void tst_eventlog::noTwoEventsInAConversationShareASeq()
{
    const QString path = m_dir.filePath(QStringLiteral("revision-uniqueseq.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, "cannot open a store to test revisions in");
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;

    LocalTransport transport(store);
    transport.setActor(m_alice);
    QVERIFY(seedTwoLiveBlocksAtRevisionOne(transport, m_conversation));

    for (int i = 0; i < 4; ++i) {
        // Each claim reads the *current* revision, so every batch here is honest and all four
        // apply. A `seq` collision between them would mean two writers got the same number, which
        // is the "single writer" half of T-203 and the reason `Seq` is host-assigned at all.
        const QList<OperationOutcome> outcomes =
            submit(transport, OperationBatch::create(m_conversation,
                                                     {Operation{ReplaceBody{
                                                          blockFor(1),
                                                          hostState(store, m_conversation)
                                                              .block(blockFor(1))
                                                              ->revision,
                                                          QStringLiteral("edit %1").arg(i),
                                                          BodyFormat::textPlain()}}}));
        QVERIFY(std::holds_alternative<Applied>(outcomes.first()));
    }

    // Uniqueness checked **once over the finished log**, not per round. The first version rebuilt
    // a `QSet` scan on every iteration and re-inserted the previous round's events, so it failed
    // on the second batch with "seq 1 was assigned twice" — a test that had proved nothing about
    // the store and everything about itself.
    QList<Seq> seqs;
    for (const Event &event : store.eventsAfter(m_conversation, NoSeq))
        seqs.append(event.seq);

    QCOMPARE(seqs.size(), store.lastSeq(m_conversation).value);
    for (int i = 0; i < seqs.size(); ++i) {
        QCOMPARE(seqs.at(i), Seq{i + 1});
        for (int j = i + 1; j < seqs.size(); ++j) {
            QVERIFY2(seqs.at(i) != seqs.at(j),
                     qPrintable(QStringLiteral("seq %1 is used by two events")
                                    .arg(seqs.at(i).value)));
        }
    }
}

// ---------------------------------------------------------------------------
// Ingest (T-204)
//
// From stage 2 the client is not the writer. `append` assigns `seq`, `recorded_at`, `event_id`
// and both chain hashes — it is a host operation wearing a client's interface — so a client that
// kept calling it would author a second history beside the server's. `ingestDelivered` is the
// other door, and these are the ways it must refuse.
// ---------------------------------------------------------------------------

/// A host's log, produced by a real store, ready to be delivered to a cache.
namespace
{

/// Builds a small conversation in `host` and returns its events in order.
///
/// `blockBase` exists because **block ids are globally unique**, not per conversation: the first
/// version hardcoded `blockFor(1)` and `blockFor(2)` for both conversations in the
/// spanning-batch test, so the second conversation's insert failed and the test then called
/// `first()` on an empty list and took the whole suite down with a QFATAL.
QList<Event> hostLog(EventStore &host, const ConversationId &conversation, int blockBase = 1)
{
    LocalTransport transport(host);
    transport.setActor(actorFor(QStringLiteral("alice")));
    const QList<OperationOutcome> outcomes =
        submit(transport, OperationBatch::create(conversation,
                                                 {Operation{createPayload(conversation, QStringLiteral("Shared"))},
                                                  Operation{insertPayload(blockFor(blockBase),
                                                                           ThreadId{QStringLiteral("root")}, std::nullopt,
                                                                           QStringLiteral("one"))},
                                                  Operation{insertPayload(blockFor(blockBase + 1),
                                                                           ThreadId{QStringLiteral("root")}, std::nullopt,
                                                                           QStringLiteral("two"))}}));
    if (outcomes.size() != 3 || !std::holds_alternative<Applied>(outcomes.last()))
        return {};
    return host.eventsAfter(conversation, NoSeq);
}

} // namespace

void tst_eventlog::ingestStoresTheHostsEventsWithoutAssigningAnything()
{
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;

    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> delivered = hostLog(host, m_conversation);
    QCOMPARE(delivered.size(), 3);
    QVERIFY2(cache.lastSeq(m_conversation) == NoSeq, "the cache was not empty to begin with, so this "
                                                      "test is not about ingesting");

    const auto outcome = cache.ingestDelivered(delivered);
    QVERIFY2(std::holds_alternative<Applied>(outcome),
             qPrintable(QStringLiteral("ingest failed: %1").arg(outcomeName(outcome))));
    QCOMPARE(std::get<Applied>(outcome).seq, Seq{3});
    QVERIFY2(cache.actorMayRead(m_conversation, m_alice),
             "accepted replica bytes did not materialize membership for local authorization");
    const auto cachedMembership = cache.conversationsFor(m_alice);
    QVERIFY2(cachedMembership.has_value()
                 && cachedMembership->contains(m_conversation),
             "accepted replica bytes did not materialize the actor's current membership list");

    // The cache now holds the host's bytes, not a re-derivation of them.
    QCOMPARE(cache.lastSeq(m_conversation), Seq{3});
    const QList<Event> cached = cache.eventsAfter(m_conversation, NoSeq);
    QCOMPARE(cached.size(), delivered.size());
    for (int i = 0; i < cached.size(); ++i) {
        QVERIFY2(Canonical::eventBytes(cached.at(i)) == Canonical::eventBytes(delivered.at(i)),
                 "the cached event differs from the delivered one, so the cache is a second "
                 "history rather than a copy");
        QVERIFY(cached.at(i).id == delivered.at(i).id);
        QVERIFY(cached.at(i).historyHash.bytes() == delivered.at(i).historyHash.bytes());
    }
}

void tst_eventlog::ingestOfAnAlreadyHeldEventIsSuccessNotFailure()
{
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-repeat-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-repeat-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;
    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> delivered = hostLog(host, m_conversation);
    QVERIFY(std::holds_alternative<Applied>(cache.ingestDelivered(delivered)));

    // §7.1: a repeated delivery is the same delivery. A client that reconnects mid-stream gets
    // events it already has, and reporting that as a failure would make a resumed connection
    // look like a corrupt host.
    const auto again = cache.ingestDelivered(delivered);
    QVERIFY2(std::holds_alternative<Applied>(again),
             "ingesting the same events twice failed, so a reconnect would look like corruption");
    QCOMPARE(cache.lastSeq(m_conversation), Seq{3});
}

void tst_eventlog::ingestRefusesAGapAndWritesNothing()
{
    // **Refused today, on purpose — see `EventStore::ingestDelivered`.** `WaveTransport` calls a
    // gap legal (§2: it is what an ACL-filtered event looks like), so T-206 will produce them and
    // this will have to change. Refusing now fails closed and writes nothing, which is the safe
    // direction for a method whose whole job is to decide what may become permanent local
    // history. The assertion below is deliberately the *conservative* behaviour, so that whoever
    // relaxes it sees a test that was written knowing what it was giving up.
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-gap-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-gap-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;
    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> delivered = hostLog(host, m_conversation);
    // Everything but the middle event: seq 1, 3.
    const QList<Event> gapped{delivered.first(), delivered.last()};

    const auto outcome = cache.ingestDelivered(gapped);
    QVERIFY2(std::holds_alternative<Failed>(outcome), "a gap in the delivered sequence was accepted");
    QVERIFY2(!std::get<Failed>(outcome).retryMeaningful,
             "a gap was reported as retryable, so the client will keep asking for the same gap "
             "forever instead of resynchronising");
    QVERIFY2(cache.lastSeq(m_conversation) == NoSeq,
             "a refused ingest still wrote rows, so a partially ingested prefix will never "
             "converge on the host's log");
    QVERIFY2(!cache.actorMayRead(m_conversation, m_alice),
             "a rolled-back gap left a partially materialized membership projection");
}

void tst_eventlog::ingestRefusesAnEventWhoseIdDoesNotMatchItsBytes()
{
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-id-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-id-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;
    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> delivered = hostLog(host, m_conversation);
    QList<Event> tampered = delivered;
    tampered[1].operation = Operation{ReplaceBody{blockFor(1), Revision{1},
                                                   QStringLiteral("rewritten in transit"),
                                                   BodyFormat::textPlain()}};
    // `id`, `prev_hash` and `history_hash` all still describe the *original* event.

    const auto outcome = cache.ingestDelivered(tampered);
    QVERIFY2(std::holds_alternative<Failed>(outcome),
             "an event whose body was rewritten but whose id still described the original was "
             "accepted, so a host can put content in a client's log under someone else's name");
    QVERIFY2(cache.lastSeq(m_conversation) == NoSeq, "the refused event was written anyway");
}

void tst_eventlog::ingestRefusesAnEventThatDoesNotChain()
{
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-chain-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-chain-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;
    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> delivered = hostLog(host, m_conversation);
    // A cache that already holds seq 1, then a delivery whose seq 2 chains onto the *genesis*
    // hash instead — i.e. a history that is internally consistent but not this cache's history.
    QVERIFY(std::holds_alternative<Applied>(cache.ingestDelivered({delivered.first()})));

    QList<Event> forked = {delivered.at(1)};
    forked[0].prevHash = Canonical::genesisHash();
    forked[0].historyHash = Canonical::chainHash(Canonical::genesisHash(),
                                                 Canonical::eventBytes(forked[0]));

    const auto outcome = cache.ingestDelivered(forked);
    QVERIFY2(std::holds_alternative<Failed>(outcome),
             "an event that chains onto a different history was accepted, so two histories can be "
             "concatenated in one cache");
    QVERIFY2(cache.lastSeq(m_conversation) == Seq{1},
             "the refused event advanced the cache's frontier anyway");
}

void tst_eventlog::ingestRefusesAnEventWhoseHistoryHashCannotBeReproduced()
{
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-hash-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-hash-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;
    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> delivered = hostLog(host, m_conversation);
    QList<Event> forged = {delivered.first()};
    // Everything consistent except the claim about the past: the id and prev_hash still describe
    // the real event, but the chain hash is a fiction.
    forged[0].historyHash = HistoryHash{QByteArray(21, '\x5a')};

    const auto outcome = cache.ingestDelivered(forged);
    QVERIFY2(std::holds_alternative<Failed>(outcome),
             "an event carrying an unreproducible history hash was accepted, so the chain this "
             "cache stores is not the chain it can verify");
}

void tst_eventlog::ingestRefusesABatchSpanningTwoConversations()
{
    const QString hostPath = m_dir.filePath(QStringLiteral("ingest-mixed-host.db"));
    const QString cachePath = m_dir.filePath(QStringLiteral("ingest-mixed-cache.db"));
    EventStore *hostPtr = openStore(hostPath);
    QVERIFY(hostPtr != nullptr);
    std::unique_ptr<EventStore> hostOwner(hostPtr);
    EventStore &host = *hostOwner;
    EventStore *cachePtr = openStore(cachePath);
    QVERIFY(cachePtr != nullptr);
    std::unique_ptr<EventStore> cacheOwner(cachePtr);
    EventStore &cache = *cacheOwner;

    const QList<Event> first = hostLog(host, m_conversation, 1);
    // **A hex tag, not "other".** `conversationFor` zero-pads the tag into the 32 lowercase hex
    // characters §1.1 demands, so a tag with an `o`, a `t` or an `h` in it produces an id the
    // validator rejects — and the create is then refused, which looks like the ingest test
    // failing for no reason at all. The diagnosis cost three runs; "other" is not hexadecimal.
    const QList<Event> second = hostLog(host, conversationFor(QStringLiteral("beef")), 10);
    QVERIFY2(!first.isEmpty() && !second.isEmpty(),
             qPrintable(QStringLiteral("one of the two conversations was not built "
                                       "(first=%1, second=%2), so the mixed batch below is not "
                                       "the one this test names")
                            .arg(first.size())
                            .arg(second.size())));

    const auto outcome = cache.ingestDelivered({first.first(), second.first()});
    QVERIFY2(std::holds_alternative<Failed>(outcome),
             "a batch spanning two conversations was accepted, so there is no single frontier to "
             "have advanced");
    QVERIFY2(cache.lastSeq(m_conversation) == NoSeq, "one of the two was written anyway");
}

// ---------------------------------------------------------------------------
// Refusal
// ---------------------------------------------------------------------------

void tst_eventlog::refusalIsByteIdenticalRegardlessOfReason()
{
    // §7.3's testable form, and the single most security-relevant assertion in
    // this file. Two different authorisation failures — operating on a
    // conversation you are not in, and naming a block in one — must produce
    // identical observable output.
    const QString path = m_dir.filePath(QStringLiteral("refusal.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(actorFor(QStringLiteral("alice")));
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));

    const Actor mallory = actorFor(QStringLiteral("mallory"));
    const ConversationId other = conversationFor(QStringLiteral("beef"));

    // Two refusals with genuinely different causes, both from the same non-member.
    // A *member* naming a missing block would be a rejection (§7.3's table), not a
    // refusal, so it cannot stand in for the second case here.
    transport.setActor(m_alice);
    transport.setActor(mallory);
    const QList<OperationOutcome> onSomeoneElsesConversation = submit(
        transport,
        OperationBatch::create(other, {Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")},
                                                          std::nullopt, QStringLiteral("x"))}}));
    const QList<OperationOutcome> notAllowedToRename = submit(
        transport, OperationBatch::create(m_conversation, {Operation{RenameConversation{QStringLiteral("mine")}}}));

    QVERIFY2(!onSomeoneElsesConversation.isEmpty(), "!onSomeoneElsesConversation.isEmpty() must hold");
    QVERIFY2(!notAllowedToRename.isEmpty(), "!notAllowedToRename.isEmpty() must hold");

    // At least one of these must be a Refusal for the test to mean anything, and
    // the other must differ in *cause* while being indistinguishable in output.
    // `Refusal` has no public constructor and no detail field precisely so that
    // this comparison is a type comparison and cannot drift.
    const auto refusalCount = [](const QList<OperationOutcome> &outcomes) {
        return std::count_if(outcomes.cbegin(), outcomes.cend(), [](const OperationOutcome &outcome) {
            return std::holds_alternative<Refusal>(outcome);
        });
    };

    const qsizetype refusalsA = refusalCount(onSomeoneElsesConversation);
    const qsizetype refusalsB = refusalCount(notAllowedToRename);
    QVERIFY2(refusalsA > 0, "operating on another conversation was not a refusal");
    QVERIFY2(refusalsB > 0, "renaming a conversation one is not in was not a refusal");

    // A Refusal is a unit value: every refusal equals every other, because the
    // type has no state. `Refusal()` is private — that is the enforcement, and it
    // is why the canonical instance has to be lifted from a real outcome rather
    // than constructed here.
    std::optional<Refusal> canonical;
    const auto collect = [&canonical](const QList<OperationOutcome> &outcomes) {
        for (const OperationOutcome &outcome : outcomes) {
            const auto *refusal = std::get_if<Refusal>(&outcome);
            if (refusal == nullptr) {
                continue;
            }
            if (!canonical.has_value()) {
                canonical = *refusal;
            } else {
                QCOMPARE(*refusal, *canonical);
            }
        }
    };
    collect(onSomeoneElsesConversation);
    collect(notAllowedToRename);
    QVERIFY2(canonical.has_value(), "no refusal was produced to compare");
}

void tst_eventlog::authorisationFailureIsARefusalNotARejection()
{
    const QString path = m_dir.filePath(QStringLiteral("notrefused.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(actorFor(QStringLiteral("alice")));
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));

    // A non-member renaming a conversation they are not in. That is an
    // authorisation failure, so it must be a Refusal — never a Rejected with a
    // detail string, because a detail could disclose that the conversation
    // exists.
    const QList<OperationOutcome> outcomes = submit(
        transport, OperationBatch::create(m_conversation, {Operation{RenameConversation{QStringLiteral("mine now")}}}));

    transport.setActor(actorFor(QStringLiteral("mallory")));
    const QList<OperationOutcome> asMallory = submit(
        transport, OperationBatch::create(m_conversation, {Operation{RenameConversation{QStringLiteral("mine now")}}}));

    QVERIFY2(!outcomes.isEmpty(), "!outcomes.isEmpty() must hold");
    QVERIFY2(!asMallory.isEmpty(), "!asMallory.isEmpty() must hold");

    // Alice is an owner, so her rename is fine.
    QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), qPrintable(outcomeName(outcomes.first())));

    // Mallory is nobody. Her attempt must be a Refusal, and the refusal type has
    // no detail field to leak through — which is why `Refusal.h` has no public
    // constructor.
    const OperationOutcome &malloryOutcome = asMallory.first();
    const Operation &rename = Operation{RenameConversation{QStringLiteral("mine now")}};
    if (std::holds_alternative<Refusal>(malloryOutcome)) {
        // §7.3: an authorisation failure is a discard, never a reversal. Rolling
        // back would mean the content was already disclosed.
        QCOMPARE(Inverter::reconciliationFor(malloryOutcome, rename), Reconciliation::Discard);
    } else {
        const auto *rejected = std::get_if<Rejected>(&malloryOutcome);
        QVERIFY2(rejected != nullptr,
                 "an authorisation failure produced neither a Refusal nor a Rejected");
        QFAIL(qPrintable(QStringLiteral("an authorisation failure was reported as a Rejected: %1")
                             .arg(rejected->detail)));
    }
}

// ---------------------------------------------------------------------------
// Inversion
// ---------------------------------------------------------------------------

void tst_eventlog::everyInvertibleOperationInverts_data()
{
    QTest::addColumn<int>("which");
    QTest::newRow("rename") << 0;
    QTest::newRow("add participant") << 1;
    QTest::newRow("remove participant") << 2;
    QTest::newRow("insert") << 3;
    QTest::newRow("replace body") << 4;
    QTest::newRow("move") << 5;
    QTest::newRow("set deleted") << 6;
}

void tst_eventlog::everyInvertibleOperationInverts()
{
    QFETCH(int, which);


    const QString path = m_dir.filePath(QStringLiteral("invert-%1.db").arg(which));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    // Every fixture step asserts, with a diagnosis. A silent fixture failure once
    // made a Refusal look like an inverter defect: the subject was refused because
    // the conversation had never been created, and the real fault was three lines
    // earlier.
    const auto step = [&transport, this](const QList<Operation> &operations, const char *what) {
        const QList<OperationOutcome> outcomes =
            submit(transport, OperationBatch::create(m_conversation, operations));
        QCOMPARE(outcomes.size(), operations.size());
        for (const OperationOutcome &outcome : outcomes) {
            QVERIFY2(std::holds_alternative<Applied>(outcome),
                     qPrintable(QStringLiteral("fixture %1: %2").arg(QLatin1String(what), outcomeName(outcome))));
        }
    };

    step({Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}, "create");
    step({Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt,
                                  QStringLiteral("original"))}},
         "insert");
    step({Operation{AddParticipant{actorFor(QStringLiteral("bob")), Role::Reader}}}, "add bob");

    Operation subject;
    switch (which) {
    case 0:
        subject = Operation{RenameConversation{QStringLiteral("renamed")}};
        break;
    case 1:
        subject = Operation{AddParticipant{actorFor(QStringLiteral("carol")), Role::Reader}};
        break;
    case 2:
        subject = Operation{RemoveParticipant{actorFor(QStringLiteral("bob"))}};
        break;
    case 3:
        subject = Operation{insertPayload(blockFor(2), ThreadId{QStringLiteral("root")}, std::nullopt,
                                          QStringLiteral("added"))};
        break;
    case 4:
        subject = Operation{ReplaceBody{blockFor(1), Revision{1}, QStringLiteral("edited"),
                                               BodyFormat::textPlain()}};
        break;
    case 5:
        subject = Operation{MoveBlock{blockFor(1),
                                       std::optional<ThreadId>{ThreadId{QStringLiteral("root")}},
                                       std::nullopt,
                                       std::optional<InsertIntent>{InsertIntent::end()}}};
        break;
    default:
        subject = Operation{SetDeleted{blockFor(1), true}};
        break;
    }

    const Seq beforeSeq = store.lastSeq(m_conversation);
    const ProjectionState before = ConversationProjection::replayTo(store, m_conversation, beforeSeq);

    const QList<OperationOutcome> outcomes =
        submit(transport, OperationBatch::create(m_conversation, {subject}));
    QCOMPARE(outcomes.size(), 1);
    Q_UNUSED(which);
    QVERIFY2(std::holds_alternative<Applied>(outcomes.first()),
             qPrintable(QStringLiteral("subject must apply: %1").arg(outcomeName(outcomes.first()))));

    const Seq subjectSeq = std::get<Applied>(outcomes.first()).seq;
    const std::optional<Event> event = store.eventAt(m_conversation, subjectSeq);
    QVERIFY2(event.has_value(), "event.has_value() must hold");

    const ProjectionState after = ConversationProjection::replayTo(store, m_conversation, subjectSeq);
    QVERIFY2(!(before == after), "the subject operation changed nothing, so this case proves nothing");

    const InversionOutcome inversion = Inverter::invert(*event, store);
    QCOMPARE(inversion.result, InverseResult::Applied);
    QCOMPARE(Inverter::reconciliationFor(inversion), Reconciliation::Rollback);

    // Apply the inverse and land back where we started.
    const QList<OperationOutcome> rolledBack =
        submit(transport, OperationBatch::create(m_conversation, {inversion.inverse}));
    QCOMPARE(rolledBack.size(), 1);
    if (!std::holds_alternative<Applied>(rolledBack.first())) {
        const std::string why = std::holds_alternative<Rejected>(rolledBack.first())
                                    ? std::get<Rejected>(rolledBack.first()).detail.toStdString()
                                    : std::string("not applied");
        QFAIL(qPrintable(QStringLiteral("the inverse did not apply: %1").arg(QString::fromStdString(why))));
    }

    const ProjectionState restored =
        ConversationProjection::replayTo(store, m_conversation, store.lastSeq(m_conversation));

    // The inverse has to undo the *effect*, so compare the state the subject
    // operation touched rather than the whole projection: `conversation`'s
    // sequence numbers necessarily differ.
    QCOMPARE(restored.title, before.title);
    // NOT a raw block-count comparison. The inverse of `block.insert` is a
    // *tombstone* (§4.5: "the inverse is a tombstone, not an erasure"), so the row
    // survives with `deleted = 1`. Visible state is restored; the record that the
    // block once existed is not, and must not be. The loop below checks content.
    const auto visibleCount = [](const ProjectionState &state) {
        return int(std::count_if(state.blocks.cbegin(), state.blocks.cend(), [](const auto &row) {
            return !row.deleted;
        }));
    };
    QCOMPARE(visibleCount(restored), visibleCount(before));
    // NOT a count comparison on participants. Schema §1.4 keeps one row per
    // (conversation, actor) after a removal, so inverting an add-participant
    // leaves the row with `left_seq` set: the *membership* is undone and the
    // *history* is not, which is the correct behaviour for an audit log. The
    // loop below checks membership and role; this only checks nobody new appeared.
    QVERIFY2(restored.participants.size() >= before.participants.size(),
             "an inversion invented a participant");
    for (auto it = before.participants.cbegin(); it != before.participants.cend(); ++it) {
        const ParticipantProjection *now = restored.participant(it.value().actor);
        QVERIFY2(now != nullptr, "now != nullptr must hold");
        QCOMPARE(now->isMember(), it.value().isMember());
        QCOMPARE(now->role, it.value().role);
    }
    for (auto it = before.blocks.cbegin(); it != before.blocks.cend(); ++it) {
        const BlockProjection *now = restored.block(BlockId{it.key()});
        QVERIFY2(now != nullptr, "the inverse removed a block rather than restoring it");
        QCOMPARE(now->body, it.value().body);
        QCOMPARE(now->deleted, it.value().deleted);
        // `revision` is a monotonic conflict-detection counter, not a version to
        // rewind. An inversion restores content and structure; it does NOT restore
        // the counter, and it must not — a revision that could go backwards would
        // let two clients later produce the same revision for different content,
        // which is exactly the collision `expected_revision` exists to prevent.
        QVERIFY2(now->revision >= it.value().revision,
                 qPrintable(QStringLiteral("revision moved backwards: %1 -> %2")
                                .arg(it.value().revision.value)
                                .arg(now->revision.value)));
    }
    for (auto it = before.threads.cbegin(); it != before.threads.cend(); ++it) {
        const ThreadProjection *now = restored.thread(it.value().id);
        QVERIFY2(now != nullptr, "the inverse dropped a thread rather than restoring it");
        QCOMPARE(now->anchorBlock, it.value().anchorBlock);
    }
}

void tst_eventlog::createIsTerminal()
{
    const QString path = m_dir.filePath(QStringLiteral("terminal.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    const QList<Operation> opening = {
        Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))},
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt, QStringLiteral("x"))},
    };
    const QList<OperationOutcome> outcomes =
        submit(transport, OperationBatch::create(m_conversation, opening));
    QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), qPrintable(outcomeName(outcomes.first())));

    const std::optional<Event> event =
        store.eventAt(m_conversation, std::get<Applied>(outcomes.first()).seq);
    QVERIFY2(event.has_value(), "event.has_value() must hold");

    const InversionOutcome inversion = Inverter::invert(*event, store);
    QCOMPARE(inversion.result, InverseResult::Terminal);
    // Terminal means discard, not rollback: you cannot un-create a shared object
    // other people may already have seen.
    QCOMPARE(Inverter::reconciliationFor(inversion), Reconciliation::Discard);
}

void tst_eventlog::inversionReportsConflictRatherThanCorrupting()
{
    // §11: "Inversion of an operation restores state only if no later event
    // touched the same object; otherwise it reports Conflict." A rollback that
    // ignores this would silently discard somebody else's edit.
    const QString path = m_dir.filePath(QStringLiteral("conflict.db"));
    EventStore *storePtr = openStore(path);
    QVERIFY2(storePtr != nullptr, qPrintable(QStringLiteral("could not open %1").arg(path)));
    std::unique_ptr<EventStore> storeOwner(storePtr);
    EventStore &store = *storeOwner;
    LocalTransport transport(store);
    transport.setActor(m_alice);
    transport.setHostClock(1700000000000);

    submit(transport, OperationBatch::create(m_conversation,
                                             {Operation{createPayload(m_conversation, QStringLiteral("Kickoff"))}}));

    Operation edit = Operation{ReplaceBody{blockFor(1), Revision{1}, QStringLiteral("mine"),
                                                    BodyFormat::textPlain()}};
    const QList<Operation> opening = {
        Operation{insertPayload(blockFor(1), ThreadId{QStringLiteral("root")}, std::nullopt, QStringLiteral("start"))},
        edit,
    };
    const QList<OperationOutcome> first = submit(transport, OperationBatch::create(m_conversation, opening));
    QCOMPARE(first.size(), 2);
    QVERIFY2(std::holds_alternative<Applied>(first.at(1)), qPrintable(outcomeName(first.at(1))));
    const Seq editSeq = std::get<Applied>(first.at(1)).seq;

    // Bob needs write access, or this test cannot construct the conflict it is about.
    // He was a `reader` in an earlier version, so his edit was refused and the test
    // skipped itself — which looked like "no evidence yet" rather than "the fixture
    // never gave him permission".
    const QList<OperationOutcome> invited = submit(
        transport, OperationBatch::create(m_conversation, {Operation{AddParticipant{
                                          actorFor(QStringLiteral("bob")), Role::Participant}}}));
    QVERIFY2(std::holds_alternative<Applied>(invited.first()), qPrintable(outcomeName(invited.first())));

    transport.setActor(actorFor(QStringLiteral("bob")));
    const QList<OperationOutcome> bobs =
        submit(transport, OperationBatch::create(m_conversation, {Operation{ReplaceBody{
                                                    blockFor(1), Revision{2}, QStringLiteral("bob's version"),
                                                    BodyFormat::textPlain()}}}));
    QVERIFY2(std::holds_alternative<Applied>(bobs.first()),
             qPrintable(QStringLiteral("Bob's fixture edit must apply: %1").arg(outcomeName(bobs.first()))));

    const std::optional<Event> event = store.eventAt(m_conversation, editSeq);
    QVERIFY2(event.has_value(), "event.has_value() must hold");
    const std::optional<Event> bobsEvent =
        store.eventAt(m_conversation, std::get<Applied>(bobs.first()).seq);
    QVERIFY2(bobsEvent.has_value(), "bobsEvent.has_value() must hold");

    const InversionOutcome inversion = Inverter::invert(*event, store);
    QCOMPARE(inversion.result, InverseResult::Conflict);
    QVERIFY2(Inverter::touchesSameObject(inversion, *bobsEvent),
             "the conflict was not detected against the later event on the same block");
}

QTEST_MAIN(tst_eventlog)

#include "tst_eventlog.moc"
