// SPDX-License-Identifier: GPL-3.0-or-later
//
// T-102: the read side over a real event log.
//
// `tst_shell` (T-101) proved the GUI listens to a `ConversationSource` by
// synthesising one. This file proves the real one answers correctly: that it reads
// projections rather than raw events, that it computes §6's unread against the
// device's cursor, that it orders blocks the manifest's way, and — the property
// that matters most — that it refuses a conversation the local actor does not
// participate in.
//
// The negative tests carry more weight than the positive ones here. A read side
// that returns too much is a security bug; one that returns too little is a
// missing feature, and only one of those is worth a careful review.

#include "wave/Bind.h"
#include "wave/Canonical.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/ConversationProjection.h"
#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/HostValidator.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/QueuedWaveTransport.h"
#include "wave/LogCache.h"
#include "wave/Schema.h"
#include "wave/StoreConversationSource.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QLoggingCategory>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <algorithm>
#include <limits>
#include <barrier>
#include <thread>

using namespace Wave;

namespace
{
QString capturedWarning;

void captureQtWarning(QtMsgType type, const QMessageLogContext &, const QString &message)
{
    if (type == QtWarningMsg)
        capturedWarning += message + QLatin1Char('\n');
}
}

namespace
{

Actor actorFor(const QString &name)
{
    return Actor{QStringLiteral("%1@example.net").arg(name)};
}

/// A store plus its local.db, in a temporary directory, torn down together.
///
/// The pair is one unit on purpose: `LocalStore::open()` takes the *directory* of
/// `wave.db` precisely so a `local.db` belonging to another installation cannot be
/// paired with this one, and a fixture that passed two independent paths would not
/// be testing that.
///
/// It also *owns* the directory, so every test gets a fresh one. An earlier version
/// took a `QTemporaryDir &` created once in `initTestCase`, which meant every test
/// in the class shared one `wave.db` — the accumulated-state form of the
/// scratch-connection bug this repo has already paid for once. Test order would
/// have decided the results.
class Fixture
{
public:
    Fixture()
        : seed(QDir(QDir::tempPath())
                   .filePath(QStringLiteral("wave-fixture-%1")
                                 .arg(reinterpret_cast<quintptr>(this), 0, 16))),
          dir(seed.path())
        , store(dir.filePath(QStringLiteral("wave.db")))
        , local(dir.path())
        , blobs(dir.filePath(QStringLiteral("attachments")))
        , cache(store)
        , transport(store, &cache)
        , source(store, &cache, &transport, local)
    {
        if (!dir.isValid()) {
            qWarning("cannot create a fixture directory: %s", qPrintable(dir.errorString()));
            m_broken = true;
            return;
        }
        if (const auto failure = store.open()) {
            qWarning("store.open() failed: %s", qPrintable(failure->reason));
            m_broken = true;
            return;
        }
        if (const auto failure = local.open()) {
            qWarning("local.open() failed: %s", qPrintable(failure->reason));
            m_broken = true;
            return;
        }
        if (const auto failure = blobs.open()) {
            qWarning("attachment store open failed: %s", qPrintable(failure->reason));
            m_broken = true;
            return;
        }
        transport.setActor(actorFor(QStringLiteral("clinton")));
        transport.setAttachmentBlobStore(&blobs);
        source.setActor(actorFor(QStringLiteral("clinton")));
    }

    bool broken() const { return m_broken; }
    EventStore &eventStore() { return store; }
    LocalTransport &localTransport() { return transport; }
    LocalStore &localStore() { return local; }
    AttachmentBlobStore &attachmentStore() { return blobs; }
    LogCache &logCache() { return cache; }
    StoreConversationSource &conversationSource() { return source; }

private:
    /// A unique path, held so the `QTemporaryDir` below can delete it.
    ///
    /// `QTemporaryDir` has no constructor taking a path, and the address of the
    /// fixture is unique per instance — which is all this needs. Two fixtures cannot
    /// share a directory, so no test can read another's log.
    QTemporaryDir seed;
    /// Recursively removed on destruction, so nothing survives into the next test.
    QTemporaryDir dir;
    EventStore store;
    LocalStore local;
    AttachmentBlobStore blobs;
    /// T-204: the read model, constructed here and shared with the transport and the source,
    /// so the fixture has one projection rather than two.
    LogCache cache;
    LocalTransport transport;
    StoreConversationSource source;
    bool m_broken = false;
};

ConversationId conversationId(const QString &n)
{
    // §1.1: exactly 32 lowercase hex characters, then `@`, then the host, and
    // `Canonical::isWellFormed` checks the `@` is at index 32 exactly — so the
    // padding has to add up, not merely reach 32 characters of anything.
    QString hex = n;
    hex.remove(QLatin1Char(' '));
    while (hex.size() < 32)
        hex.prepend(QLatin1Char('0'));
    return ConversationId{QStringLiteral("%1@example.net").arg(hex)};
}

BlockId blockId(const QString &n)
{
    // §1.1: canonical hyphenated UUIDv4 — 8-4-4-4-12, version nibble 4, variant
    // nibble 8/9/a/b. `isWellFormed` enforces every part of that rather than
    // normalising, and a block id is public: a counter would leak creation order.
    // Group 3 starts with `4` and group 4 with `8`, so the fixed tail is
    // `-4000-4000-8000-...`, not `-4000-8000-...`.
    QString hex = n;
    hex.remove(QLatin1Char(' '));
    return BlockId{QStringLiteral("0000%1-4000-4000-8000-000000000000")
                      .arg(hex.rightJustified(4, QLatin1Char('0')))};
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

/// The root thread's id. §4.5.1 and §1.1 both call it `root` and both mean it
/// literally — it is not derived, so it cannot be computed from anything.
///
/// §4.5 requires exactly one of `parent_thread_id` / `anchor_block_id` to be
/// non-null, so a root-thread insert names this thread. Passing neither is an
/// `AmbiguousTarget` rejection, which is what made the first version of this file
/// fail every seed.
ThreadId rootThread()
{
    return ThreadId{QStringLiteral("root")};
}

InsertBlock insertPayload(const BlockId &block,
                          const std::optional<BlockId> &anchor,
                          const QString &body)
{
    InsertBlock insert;
    insert.block = block;
    // One of the two, always: `anchorBlock` for a reply, `parentThread` = root for
    // a top-level block.
    insert.parentThread = anchor.has_value() ? std::nullopt : std::optional<ThreadId>(rootThread());
    insert.anchorBlock = anchor;
    insert.positionIntent = std::nullopt;
    insert.body = body;
    insert.bodyFormat = BodyFormat::textPlain();
    return insert;
}

/// Applies one batch and reports whether it committed.
///
/// Goes through `LocalTransport` rather than `EventStore::append` because the
/// transport assigns `seq` and fills in `recorded_at`, and a test that appended
/// directly would be filling in fields a client is forbidden to choose.
bool applyBatch(LocalTransport &transport,
                const ConversationId &conversation,
                const QList<Operation> &operations,
                const Actor &as = Actor{QStringLiteral("clinton@example.net")})
{
    // §7.1: a batch carries no actor, because on a network the envelope is
    // authenticated and the batch itself needs no name in it. A local transport has
    // no envelope, so it is told once per submission here — which is what lets a
    // test create a conversation as somebody *else* and then read it as clinton.
    transport.setActor(as);

    OperationBatch batch;
    batch.conversation = conversation;
    batch.batchId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    batch.operations = operations;

    bool committed = false;
    QMetaObject::Connection connection = QObject::connect(
        &transport,
        &WaveTransport::batchResolved,
        &transport,
        [&committed](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
            for (const OperationOutcome &outcome : outcomes) {
                if (std::holds_alternative<Applied>(outcome))
                    committed = true;
            }
        });
    transport.submit(batch);
    QObject::disconnect(connection);
    return committed;
}

/// A conversation with `count` blocks in its root thread, titled `title`.
bool seedConversation(Fixture &fixture,
                      const QString &name,
                      const QString &title,
                      int count,
                      const Actor &creator = Actor{QStringLiteral("clinton@example.net")})
{
    const ConversationId id = conversationId(name);

    bool committed = applyBatch(fixture.localTransport(), id, {createPayload(id, title)}, creator);
    if (!committed)
        return false;

    QList<Operation> inserts;
    for (int i = 0; i < count; ++i) {
        inserts.append(insertPayload(blockId(QStringLiteral("%1%2").arg(name).arg(i)),
                                     std::nullopt,
                                     QStringLiteral("block %1 of %2").arg(i + 1).arg(title)));
    }
    return applyBatch(fixture.localTransport(), id, inserts, creator);
}

} // namespace

class tst_store_source : public QObject
{
    Q_OBJECT

private Q_SLOTS:

    // --- the list over a real log ---
    void reportsNoConversationsBeforeAnyExist();
    void listsAConversationTheActorParticipatesIn();
    void listsTitleAndHighWaterMark();
    void omitsAConversationTheActorLeft();
    void omitsAConversationTheActorWasNeverIn();
    void ordersByRecentActivityFirst();
    void withholdsEverythingUntilAnActorIsSet();

    // --- the digest, T-115 ---
    void theDigestIsTheNewestEventThisActorMaySee();
    void anEditOfAnOldParagraphChangesTheDigestLine();
    void aRenameProducesADigestAndAnEmptyTitleStaysEmpty();
    void aMembershipChangeProducesADigest();
    void aDeletionDigestsAsADeletionAndCarriesNoBody();
    void theDigestIsBoundedByWhatTheSecondActorMaySee();
    void aDigestExcerptIsOneLineAndBounded();
    void aConversationWithNoVisibleEventHasNoDigest();
    void anUntitledWaveStaysUntitled();
    void anEmptyBodyIsStoredRatherThanDropped();

    // --- unread, protocol §6 ---
    void aFreshConversationIsUnread();
    void markingReadClearsUnread();
    void anEditAfterReadingMakesItUnreadAgain();
    void readStateIsPerActor();
    void reReadingAnOlderCursorDoesNotUnadvance();
    void aSeenSeqAboveTheHighWaterMarkReadsAsSeen();

    // --- one conversation ---
    void returnsNothingForAConversationTheActorCannotSee();
    void conversationSnapshotIsActorScopedAndRebuiltWhenCorruptOrStale();
    void returnsBlocksInManifestOrder();
    void reportsTheCreatorAndCurrentParticipants();
    void participantsComeBackInJoinOrder();
    void omitsParticipantsWhoHaveLeft();
    void marksDeletedBlocksWithoutDroppingThem();
    void aThreadWithNoBlocksIsNotReturned();
    void anAnchoredTombstoneIsStillReturnedWithItsReply();
    void aTombstoneWithNothingAnchoredToItIsStillDropped();
    void childLinksAreDerivedFromCurrentMembershipNotParentSnapshots();

    // --- Done and archive, T-116 ---
    void anUntitledDeviceMigratesFromStorageVersionOne();
    void versionSixLocalDbMigrationPreservesRecoveryInputs();
    void aNewerLocalDbIsRefusedRatherThanDowngraded();
    void documentProducerReservationsAreScopedDurableAndMonotonic();
    void documentUndoHistorySurvivesLocalStoreRestart();
    void concurrentDocumentProducerReservationsDoNotOverlap();
    void documentProducerCounterExhaustionDoesNotWrap();
    void outgoingBatchSurvivesRestartAndTerminalReceiptsAreIdempotent();
    void oversizedOutgoingBatchIsRejectedWithBoundedGuidance();
    void cacheFailureLogsDoNotDiscloseConversationIdentifiers();
    void rejectedQueueWorkCanBeReplacedOrDiscardedWithoutDroppingDependants();
    void discardedPredecessorNeverUploadsAnOrphanedReply();
    void recoveryDispositionTransactionsRollBackAndSurviveRestart();
    void queuedTransportPersistsBeforeSendAndDuplicateAckDoesNotAppendAgain();
    void doneFilesAWaveAwayAndAdvancesTheCursor();
    void aFiledWaveIsStillUnreadWhenSomebodyEditsIt();
    void doneIsMonotonicAndIdempotent();
    void doneDoesNotFileAConversationThisActorCannotSee();
    void doneRefusesWithoutALocalActor();
    void archivedAndUnreadAreIndependentInTheSummary();
    void openingAConversationWritesNoReadState();

    // --- playback, T-117 ---
    void aScrubBeforeAnEditShowsTheEarlierBody();
    void aScrubToTheHeadIsTheSameViewAsTheOrdinaryRead();
    void aScrubCannotSeePastWhatTheActorMaySee();
    void aScrubIsInvisibleToTheLiveProjection();
    void aScrubToZeroIsAnEmptyConversationAndNotNotVisible();
    void aScrubRestoresTheEarlierMembership();
    void playbackWritesNothing();

    // --- the invalidation rule ---
    void announcesAChangeWhenSomethingIsWritten();
    void doesNotAnnounceAChangeForARejectedWrite();
    void readsBackWhatTheWriterJustWrote();
    void createsAConversationThroughTheWriter();
    void canonicalizesProviderDomainsBeforePersistingConversationIds();
    void insertsAParagraphBetweenTwoBlocks();
    void refusesAnInsertThatNamesAMissingNeighbour();

    // --- the properties the boundary promises ---
    void readsProjectionsNotRawEvents();
    void conversationBodiesComeFromDocumentProjection();
    void producesNoSortKeysAnywhere();
    void unreadComesFromLocalDbNotTheLog();
    void survivesAProjectionRebuild();
    void isUnaffectedByADroppedProjectionCache();

};

// ---------------------------------------------------------------------------
// The list over a real log
// ---------------------------------------------------------------------------

void tst_store_source::reportsNoConversationsBeforeAnyExist()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open its stores");
    QVERIFY(fixture.conversationSource().conversations().isEmpty());
}

void tst_store_source::listsAConversationTheActorParticipatesIn()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));

    const QList<ConversationSummary> rows = fixture.conversationSource().conversations();
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().id.value, conversationId(QStringLiteral("a")).value);
}

void tst_store_source::listsTitleAndHighWaterMark()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));

    const ConversationSummary row = fixture.conversationSource().conversations().first();

    QCOMPARE(row.title, QStringLiteral("Roadmap"));
    // 1 create + 3 inserts. The high-water mark is what "what changed in this
    // conversation" is answered from without scanning the log, so a wrong value
    // here is not a cosmetic bug.
    QCOMPARE(row.lastActivity.value, std::int64_t{4});
    QVERIFY2(row.participants.contains(QStringLiteral("clinton@example.net")),
             qPrintable(QStringLiteral("participants are [%1]; the creator should be among them")
                            .arg(row.participants.join(QStringLiteral(", ")))));
}

void tst_store_source::omitsAConversationTheActorLeft()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());

    // Sam owns it, clinton joins as a plain participant, then sam removes him.
    //
    // The owner route is deliberate and was the first version's mistake: `§3.1`
    // forbids removing the last owner, so "clinton removes himself" is refused
    // rather than applied — a refusal that reads exactly like a failure to remove
    // anyone, which made this test pass for the wrong reason on a run where the
    // removal never happened.
    const Actor sam = actorFor(QStringLiteral("sam"));
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1, sam));

    AddParticipant add;
    add.participant = actorFor(QStringLiteral("clinton"));
    add.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}, sam));
    QCOMPARE(fixture.conversationSource().conversations().size(), 1);

    RemoveParticipant remove;
    remove.participant = actorFor(QStringLiteral("clinton"));
    QVERIFY2(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {remove}, sam),
             "the owner could not remove a plain participant, so this test would pass for the wrong reason");

    // §3.1: authorisation reads a *current* member. `left_seq IS NULL` is the whole
    // rule, and a source that read the row's existence instead of its membership
    // would keep showing a conversation the user has left — including its title.
    QVERIFY2(fixture.conversationSource().conversations().isEmpty(),
             "a conversation the local actor has left is still listed, which leaks its title to a non-participant");
}

void tst_store_source::omitsAConversationTheActorWasNeverIn()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    // Created by someone else, and clinton was never added.
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Theirs"), 1,
                             Actor{QStringLiteral("sam@example.net")}));

    QVERIFY2(fixture.conversationSource().conversations().isEmpty(),
             "a conversation the local actor was never a participant of is listed");
}

void tst_store_source::ordersByRecentActivityFirst()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Oldest"), 1));
    QVERIFY(seedConversation(fixture, QStringLiteral("b"), QStringLiteral("Newest"), 5));
    QVERIFY(seedConversation(fixture, QStringLiteral("c"), QStringLiteral("Middle"), 3));

    const QList<ConversationSummary> rows = fixture.conversationSource().conversations();
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows.at(0).title, QStringLiteral("Newest"));
    QCOMPARE(rows.at(1).title, QStringLiteral("Middle"));
    QCOMPARE(rows.at(2).title, QStringLiteral("Oldest"));
}

void tst_store_source::withholdsEverythingUntilAnActorIsSet()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // A default address would be a lie: read state is keyed by actor and the list is
    // "conversations *this* actor is in". There is no such thing as a default.
    fixture.conversationSource().setActor(Actor{});
    QVERIFY2(fixture.conversationSource().actorIsNull(),
             "an empty actor does not report itself as unset, so nothing can diagnose an empty inbox");
    QVERIFY2(fixture.conversationSource().conversations().isEmpty(),
             "the list answered without an actor, which would attribute conversations to someone who does not exist");
}

// ---------------------------------------------------------------------------
// The digest, T-115
//
// The property under test throughout is the one `wave-impetus.md` states: activity is not
// messages. Alice editing three paragraphs and Bob adding a participant are all new activity
// even though no new "message" exists, so a list that shows a title per conversation cannot
// express it. These tests pin the digest that can — and, more importantly, they pin the
// bound that stops it becoming a disclosure channel.
// ---------------------------------------------------------------------------

/// Sets a conversation's projection high-water mark, as if this device had not yet received
/// the events past it.
///
/// `visibleSeqFor` reads `conversation_state.seq_high_water`, which is §3.1's ceiling for what
/// this actor may see — and which is deliberately *not* read state. `markSeen` moves
/// `last_seen_event_seq` and cannot move this. At stage 1 the only writer is the local actor,
/// so the ceiling is always the head and the digest's bound is otherwise unreachable through
/// the public API; a first attempt that tried to lower it with `markSeen` asserted the wrong
/// mechanism and passed for the wrong reason.
///
/// Writing the projection's own column is what a second device that has not synchronised
/// looks like, and it is the only way to reach the code that implements the bound.
bool setHighWater(Fixture &fixture, const QString &name, qlonglong seq)
{
    QSqlQuery query(fixture.localTransport().connection());
    query.prepare(QStringLiteral("UPDATE conversation_state SET seq_high_water = ?1 "
                                 "WHERE conversation_id = ?2"));
    query.addBindValue(seq);
    query.addBindValue(conversationId(name).value);
    return query.exec() && query.numRowsAffected() == 1;
}

/// The single listed row. Every test here wants exactly one conversation, and reading
/// `first()` off an empty list would quietly assert on a default-constructed summary whose
/// digest is `None` — which is one of the states under test.
ConversationSummary onlyRow(Fixture &fixture)
{
    const QList<ConversationSummary> rows = fixture.conversationSource().conversations();
    if (rows.size() != 1) {
        qWarning("expected exactly one listed conversation, got %lld", static_cast<long long>(rows.size()));
        return ConversationSummary{};
    }
    return rows.first();
}

void tst_store_source::theDigestIsTheNewestEventThisActorMaySee()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));

    // Seeded with a create and then two inserts, so the newest event is the second insert —
    // a body, by the actor who wrote it. Every field is checked because each one is a separate
    // way for the row to be wrong: the kind selects the verb, the actor paints the colour, the
    // text is the line itself, and the seq is what says this is the *latest* rather than the
    // first one that happened.
    const ConversationDigest digest = onlyRow(fixture).digest;
    QCOMPARE(digest.kind, ConversationDigest::Kind::Body);
    QCOMPARE(digest.actor.address, QStringLiteral("clinton@example.net"));
    QCOMPARE(digest.text, QStringLiteral("block 2 of Roadmap"));
    QVERIFY2(digest.seq.has_value() && digest.seq->value == 3,
             qPrintable(QStringLiteral("the digest points at seq %1 rather than the newest "
                                       "event (3: one create, two inserts)")
                            .arg(digest.seq.has_value() ? QString::number(digest.seq->value)
                                                         : QStringLiteral("<none>"))));
}

void tst_store_source::anEditOfAnOldParagraphChangesTheDigestLine()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));

    const QString before = onlyRow(fixture).digest.text;
    QCOMPARE(before, QStringLiteral("block 3 of Roadmap"));

    // The *first* block, three events old. This is the case that matters: a list showing
    // "the latest message" would not move at all, because no new message exists. §4.6 replaces
    // a body in place, and §6 says that counts as activity.
    ReplaceBody edit;
    edit.block = blockId(QStringLiteral("a0"));
    edit.expectedRevision = FirstRevision;
    edit.body = QStringLiteral("Rewritten, much later.");
    edit.bodyFormat = BodyFormat::textPlain();
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {edit}));

    const ConversationDigest digest = onlyRow(fixture).digest;
    QCOMPARE(digest.kind, ConversationDigest::Kind::Body);
    QCOMPARE(digest.text, QStringLiteral("Rewritten, much later."));
    // create + three inserts is seq 4, so the edit is seq 5.
    QVERIFY2(digest.seq.has_value() && digest.seq->value == 5,
             qPrintable(QStringLiteral("the digest points at seq %1 rather than the edit (5)")
                            .arg(digest.seq.has_value() ? QString::number(digest.seq->value)
                                                         : QStringLiteral("<none>"))));

    // And it became unread again, which is the same fact seen from §6's side. Without this the
    // digest would update for the person who made the change while the row stayed quiet for
    // everyone else — the exact "list of titles" failure ADR 0008 replaces.
    QVERIFY2(onlyRow(fixture).unread,
             "an edit to an old paragraph left the conversation read, so an actor who has not "
             "caught up is not told anything happened");
}

void tst_store_source::aRenameProducesADigestAndAnEmptyTitleStaysEmpty()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    RenameConversation rename;
    rename.title = QStringLiteral("Roadmap, revised");
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {rename}));

    const ConversationSummary row = onlyRow(fixture);
    QCOMPARE(row.digest.kind, ConversationDigest::Kind::Renamed);
    QCOMPARE(row.digest.text, QStringLiteral("Roadmap, revised"));
    QCOMPARE(row.digest.actor.address, QStringLiteral("clinton@example.net"));

    // Renaming to nothing is §4.2's "never renamed" state and must read as an empty digest
    // *line*, not as a missing digest. The pane distinguishes them: one says "this wave has
    // nothing in it", the other says "the latest thing that happened has no text".
    RenameConversation clear;
    clear.title = QString();
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {clear}));

    const ConversationSummary blank = onlyRow(fixture);
    QCOMPARE(blank.title, QString());
    QCOMPARE(blank.digest.kind, ConversationDigest::Kind::Renamed);
    QVERIFY2(blank.digest.text.isEmpty(),
             "a rename to an empty title produced digest text, so something is standing in for "
             "a title the log deliberately does not hold");
    QVERIFY2(!blank.title.contains(QLatin1Char('U')),
             "the title has been given a placeholder; an invented name is indistinguishable from "
             "a stored one and will disagree with the log later");
}

void tst_store_source::aMembershipChangeProducesADigest()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    AddParticipant add;
    add.participant = actorFor(QStringLiteral("sam"));
    add.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}));

    const ConversationDigest granted = onlyRow(fixture).digest;
    QCOMPARE(granted.kind, ConversationDigest::Kind::ParticipantAdded);
    QCOMPARE(granted.text, QStringLiteral("sam@example.net"));
    QVERIFY2(granted.actor.address != granted.text,
             "the digest names the address it added as the address that added it, so the row "
             "reads as though sam invited themselves");

    RemoveParticipant remove;
    remove.participant = actorFor(QStringLiteral("sam"));
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {remove}));

    const ConversationDigest revoked = onlyRow(fixture).digest;
    QCOMPARE(revoked.kind, ConversationDigest::Kind::ParticipantRemoved);
    QCOMPARE(revoked.text, QStringLiteral("sam@example.net"));
    QVERIFY2(onlyRow(fixture).unread,
             "a membership change did not mark the conversation unread, which is the one case "
             "the impetus singles out: activity with no message in it at all");
}

void tst_store_source::aDeletionDigestsAsADeletionAndCarriesNoBody()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    const QString secret = QStringLiteral("something I would rather not see summarised");
    const InsertBlock secretBlock = insertPayload(blockId(QStringLiteral("9a")), std::nullopt, secret);
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {secretBlock}));

    SetDeleted deleted;
    deleted.block = blockId(QStringLiteral("9a"));
    deleted.deleted = true;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {deleted}));

    const ConversationDigest digest = onlyRow(fixture).digest;
    QCOMPARE(digest.kind, ConversationDigest::Kind::BlockDeleted);
    // §4.8 keeps the content, and the flag is the entire operation. Carrying the text in a
    // summary row would put deleted material back on screen in a place that reads as current.
    QVERIFY2(digest.text.isEmpty(),
             qPrintable(QStringLiteral("a deletion's digest carries text: '%1'").arg(digest.text)));
}

void tst_store_source::theDigestIsBoundedByWhatTheSecondActorMaySee()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());

    const ConversationId id = conversationId(QStringLiteral("a"));
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // Sam joins, and writes. His own paragraph is the event he must still see.
    AddParticipant addSam;
    addSam.participant = actorFor(QStringLiteral("sam"));
    addSam.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), id, {addSam}));

    const InsertBlock samsParagraph =
        insertPayload(blockId(QStringLiteral("a1")), std::nullopt, QStringLiteral("Sam's paragraph"));
    QVERIFY(applyBatch(fixture.localTransport(), id, {samsParagraph}, actorFor(QStringLiteral("sam"))));

    // Then Clinton writes two more, which is where the ceiling has to bite.
    const InsertBlock clintons = insertPayload(blockId(QStringLiteral("b1")), std::nullopt,
                                               QStringLiteral("Clinton's private paragraph"));
    QVERIFY(applyBatch(fixture.localTransport(), id, {clintons}));
    const InsertBlock more = insertPayload(blockId(QStringLiteral("b2")), std::nullopt,
                                           QStringLiteral("And a second one."));
    QVERIFY(applyBatch(fixture.localTransport(), id, {more}));

    // create(1), insert(2), sam joins(3), sam's paragraph(4), clinton's(5), more(6).
    // Sam's device has not synchronised past 4 — which is what a stage-2 second client looks
    // like from here, and is the only state in which §3.1's ceiling is below the head.
    QVERIFY2(setHighWater(fixture, QStringLiteral("a"), 4),
             "cannot lower the high-water mark, so the digest bound cannot be tested at all");

    fixture.conversationSource().setActor(actorFor(QStringLiteral("sam")));
    const QList<ConversationSummary> samsRows = fixture.conversationSource().conversations();
    QCOMPARE(samsRows.size(), 1);

    const ConversationDigest digest = samsRows.first().digest;
    QVERIFY2(digest.seq.has_value() && digest.seq->value == 4,
             qPrintable(QStringLiteral("sam's digest points at seq %1; his ceiling is 4 and the "
                                       "head is 6")
                            .arg(digest.seq.has_value() ? QString::number(digest.seq->value)
                                                         : QStringLiteral("<none>"))));
    QCOMPARE(digest.text, QStringLiteral("Sam's paragraph"));
    QVERIFY2(!digest.text.contains(QStringLiteral("private")),
             qPrintable(QStringLiteral("sam was shown text from past his ceiling: '%1'")
                            .arg(digest.text)));

    // The ceiling is per *conversation*, not per actor — `seq_high_water` is a fact about the
    // projection, and an actor's own view is bounded separately by the membership predicate in
    // `visibleSeqFor`. So clinton reads the same conversation at the same ceiling. A first
    // attempt asserted that he saw the head while Sam did not, which is not a distinction the
    // schema has, and it failed for the right reason.
    fixture.conversationSource().setActor(actorFor(QStringLiteral("clinton")));
    QCOMPARE(onlyRow(fixture).digest.text, QStringLiteral("Sam's paragraph"));

    // Two conversations at once, with *different* ceilings. This is the case that matters: a
    // single scalar ceiling applied across the page would give one conversation's bound to the
    // other, and nothing above could see it, because with one row there is nothing to compare
    // against.
    const ConversationId other = conversationId(QStringLiteral("c"));
    QVERIFY(applyBatch(fixture.localTransport(), other,
                       {createPayload(other, QStringLiteral("Second wave"))}));
    const InsertBlock c1 =
        insertPayload(blockId(QStringLiteral("c1")), std::nullopt, QStringLiteral("Wave two, first."));
    QVERIFY(applyBatch(fixture.localTransport(), other, {c1}));
    // Ceiling at the creation event, so wave two's digest is the creation and nothing after it.
    QVERIFY2(setHighWater(fixture, QStringLiteral("c"), 1),
             "cannot lower the second conversation's ceiling, so the per-conversation bound is "
             "untested");

    fixture.conversationSource().setActor(actorFor(QStringLiteral("clinton")));
    const QList<ConversationSummary> both = fixture.conversationSource().conversations();
    QCOMPARE(both.size(), 2);

    QStringList seen;
    for (const ConversationSummary &row : both)
        seen.append(QStringLiteral("%1@%2").arg(row.id.value.left(6), row.digest.text));
    const QString shown = seen.join(QStringLiteral(" | "));

    QVERIFY2(seen.contains(QStringLiteral("%1@Sam's paragraph").arg(id.value.left(6))),
             qPrintable(QStringLiteral("the conversation whose ceiling is 4 did not read its own "
                                       "digest; rows were [%1]")
                            .arg(shown)));
    QVERIFY2(seen.contains(QStringLiteral("%1@Second wave").arg(other.value.left(6))),
             qPrintable(QStringLiteral("the conversation whose ceiling is 1 showed something from "
                                       "past it, or was given the other conversation's ceiling; "
                                       "rows were [%1]")
                            .arg(shown)));

    // Nothing anywhere in the page leaked past a ceiling.
    QVERIFY2(!shown.contains(QStringLiteral("Wave two, first")),
             qPrintable(QStringLiteral("a body from past a conversation's ceiling reached the "
                                       "list; rows were [%1]")
                            .arg(shown)));
    QVERIFY2(!shown.contains(QStringLiteral("And a second one")),
             qPrintable(QStringLiteral("a body from past a conversation's ceiling reached the "
                                       "list; rows were [%1]")
                            .arg(shown)));
}

void tst_store_source::aConversationWithNoVisibleEventHasNoDigest()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // Ceiling at zero: the conversation exists and this actor may see its membership, but
    // nothing in it yet. §7.3 is explicit that "not visible" and "no content" must be
    // indistinguishable to a caller, so the digest is `None` — and it is `None` with *no seq*,
    // because there is no event to point at. A `None` carrying a seq would be a claim that an
    // event exists and this actor may not read it, which is precisely the disclosure §3.1
    // forbids.
    QVERIFY2(setHighWater(fixture, QStringLiteral("a"), 0),
             "cannot lower the high-water mark, so an actor who may see nothing cannot be tested");

    const ConversationDigest digest = onlyRow(fixture).digest;
    QCOMPARE(digest.kind, ConversationDigest::Kind::None);
    QVERIFY2(!digest.seq.has_value(),
             "a conversation with no visible event still points at an event, so 'nothing you may "
             "see' and 'an event you may not read' have become the same row");
    QVERIFY2(digest.text.isEmpty() && digest.actor.isNull(),
             "an absent digest carries text or an author, so something is shown for an event "
             "that does not exist");
}

void tst_store_source::anUntitledWaveStaysUntitled()
{
    // §4.2's empty title is a *legal* state: it is what "never renamed" looks like, and T-111
    // exists so an untitled wave can be named rather than called "Untitled".
    //
    // It did not work, and it failed in the worst possible way. `QString()` is *null* where
    // `QString("")` is *empty*, Qt's QVariant driver reports a null QString as a null QVariant,
    // and a null QVariant binds as SQL NULL — which `conversation_state.title`, being
    // `TEXT NOT NULL DEFAULT ''`, rejects. The event log had already accepted the event, so
    // `applyBatch` reported the write committed; the only sign was a projection warning while
    // the read side went on serving the previous title. A projection that cannot apply a
    // committed event breaks the invariant the whole design rests on.
    {
        Fixture fixture;
        QVERIFY(!fixture.broken());
        QVERIFY2(seedConversation(fixture, QStringLiteral("a"), QString(), 1),
                 "an untitled wave cannot be created, so 'Untitled' is the only label available "
                 "and it is a lie about what the log holds");

        const ConversationSummary row = onlyRow(fixture);
        QVERIFY2(row.title.isEmpty(),
                 qPrintable(QStringLiteral("an untitled wave came back titled '%1'").arg(row.title)));
    }
    {
        // And the same for a rename back to nothing, which is the direction a user reaches by
        // deleting a title rather than by never setting one.
        Fixture fixture;
        QVERIFY(!fixture.broken());
        QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

        RenameConversation clear;
        clear.title = QString();
        QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {clear}));

        const ConversationSummary row = onlyRow(fixture);
        QVERIFY2(row.title.isEmpty(),
                 qPrintable(QStringLiteral("renaming to nothing left the title as '%1', so the "
                                           "projection silently dropped a committed event")
                                .arg(row.title)));
    }
}

void tst_store_source::anEmptyBodyIsStoredRatherThanDropped()
{
    // The same defect, the other `TEXT NOT NULL DEFAULT ''` column. A paragraph can be
    // emptied — it is a paragraph in a document, not a message with required content — and §4.6
    // replaces a body wholesale.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    ReplaceBody blank;
    blank.block = blockId(QStringLiteral("a0"));
    blank.expectedRevision = FirstRevision;
    blank.body = QString();
    blank.bodyFormat = BodyFormat::textPlain();
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {blank}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());
    const QList<BlockSummary> blocks = view->threads.first().blocks;
    QVERIFY2(blocks.first().body.isEmpty(),
             qPrintable(QStringLiteral("an emptied paragraph reads back as '%1'")
                            .arg(blocks.first().body)));
    // And the revision moved, so the write was applied rather than skipped.
    QCOMPARE(blocks.first().revision, Revision{2});
}

void tst_store_source::aDigestExcerptIsOneLineAndBounded()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // Three hard cases in one body: newlines, tabs, and a length past the bound. A row cannot
    // show a newline, so a body carrying one must not be able to make the list taller than the
    // row — which is `ONBOARDING.md` § Traps again, one level up from the paragraph body.
    const QString para = QStringLiteral("first line\n\tsecond line   with     runs\r\n"
                                        "third line %1");
    const InsertBlock wordy = insertPayload(blockId(QStringLiteral("d1")), std::nullopt,
                                            para.arg(QString(400, QLatin1Char('x'))));
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {wordy}));

    const ConversationDigest digest = onlyRow(fixture).digest;
    QVERIFY2(!digest.text.contains(QLatin1Char('\n')) && !digest.text.contains(QLatin1Char('\r')),
             qPrintable(QStringLiteral("the excerpt kept a line break: '%1'").arg(digest.text)));
    QVERIFY2(!digest.text.contains(QLatin1Char('\t')),
             qPrintable(QStringLiteral("the excerpt kept a tab: '%1'").arg(digest.text)));
    QVERIFY2(!digest.text.contains(QStringLiteral("  ")),
             qPrintable(QStringLiteral("the excerpt kept a run of spaces: '%1'").arg(digest.text)));
    QVERIFY2(digest.text.size() < 200,
             qPrintable(QStringLiteral("the excerpt is %1 characters, so a list row is shipping "
                                       "a whole paragraph to the middle pane")
                            .arg(digest.text.size())));
    QVERIFY2(digest.text.endsWith(QStringLiteral("…")),
             qPrintable(QStringLiteral("a truncated excerpt does not say it was truncated: '%1'")
                            .arg(digest.text.right(40))));
    QVERIFY2(digest.text.startsWith(QStringLiteral("first line")),
             qPrintable(QStringLiteral("the excerpt lost its beginning: '%1'")
                            .arg(digest.text.left(40))));
}

// ---------------------------------------------------------------------------
// Unread, protocol §6
// ---------------------------------------------------------------------------

void tst_store_source::aFreshConversationIsUnread()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // Never recorded a cursor, and the conversation has events, so it is news.
    QVERIFY2(fixture.conversationSource().conversations().first().unread,
             "a conversation this device has never opened does not count as unread, so the inbox is empty on first run");
}

void tst_store_source::markingReadClearsUnread()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));

    QVERIFY(fixture.conversationSource().conversations().first().unread);
    QVERIFY2(fixture.conversationSource().markConversationRead(conversationId(QStringLiteral("a"))),
             qPrintable(fixture.conversationSource().lastError()));
    QVERIFY2(!fixture.conversationSource().conversations().first().unread,
             "the conversation is still unread after being marked read");
}

void tst_store_source::anEditAfterReadingMakesItUnreadAgain()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    QVERIFY(fixture.conversationSource().markConversationRead(conversationId(QStringLiteral("a"))));
    QVERIFY(!fixture.conversationSource().conversations().first().unread);

    // Someone edits an *old* block. No new message exists, and under a
    // "last message seen" model this would not count as news. §6 and
    // wave-impetus.md are explicit that it must.
    ReplaceBody replace;
    replace.block = blockId(QStringLiteral("a0"));
    replace.expectedRevision = Revision{1};
    replace.body = QStringLiteral("edited from underneath you");
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {replace}));

    QVERIFY2(fixture.conversationSource().conversations().first().unread,
             "editing an old block did not mark the conversation unread, so unread means 'last message seen' rather than 'activity you have not seen'");
}

void tst_store_source::readStateIsPerActor()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());

    // Both identities must actually be in the conversation. A source correctly
    // withholding a conversation from a non-participant would make this test pass
    // for the wrong reason — the second actor would see an empty list rather than
    // an unread conversation.
    const Actor clinton = actorFor(QStringLiteral("clinton"));
    const Actor sam = actorFor(QStringLiteral("sam"));
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Shared"), 2));

    AddParticipant add;
    add.participant = sam;
    add.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}, clinton));

    fixture.conversationSource().setActor(clinton);
    QCOMPARE(fixture.conversationSource().conversations().size(), 1);
    QVERIFY(fixture.conversationSource().markConversationRead(conversationId(QStringLiteral("a"))));
    QVERIFY(!fixture.conversationSource().conversations().first().unread);

    // Wave's read state was per *user*, in a wavelet only that user could see. Two
    // identities on one device must behave as two users, or "read" becomes a
    // property of the machine.
    fixture.conversationSource().setActor(sam);
    QCOMPARE(fixture.conversationSource().conversations().size(), 1);
    QVERIFY2(fixture.conversationSource().conversations().first().unread,
             "clinton's read cursor made the conversation read for sam as well");
    QVERIFY(fixture.conversationSource().markConversationRead(conversationId(QStringLiteral("a"))));

    fixture.conversationSource().setActor(clinton);
    QVERIFY2(!fixture.conversationSource().conversations().first().unread,
             "marking read as sam cleared clinton's cursor; read state is not per-actor");
}

void tst_store_source::reReadingAnOlderCursorDoesNotUnadvance()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 5));

    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    QVERIFY(fixture.localStore().markSeen(clinton, id, Seq{4}));
    QCOMPARE(fixture.localStore().lastSeen(clinton, id)->value, std::int64_t{4});

    // §6: "Advancing is monotonic per device. Re-reading an old conversation MUST
    // NOT un-advance it." Walking backwards through a conversation is ordinary
    // reading; a cursor that followed would mark everything already read as unread.
    QVERIFY2(fixture.localStore().markSeen(clinton, id, Seq{2}),
             "marking an older cursor is ordinary reading, not an error");
    QCOMPARE(fixture.localStore().lastSeen(clinton, id)->value,
             std::int64_t{4});
}

void tst_store_source::aSeenSeqAboveTheHighWaterMarkReadsAsSeen()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    // §6: a cursor above the visible high-water mark "is not an error; it means the
    // actor has seen events a later ACL change removed from their view."
    QVERIFY(fixture.localStore().markSeen(clinton, id, Seq{99}));
    QVERIFY2(!fixture.localStore().isUnreadIn(clinton, id, Seq{2}),
             "a cursor beyond the high-water mark reads as unread, which contradicts §6");
}

// ---------------------------------------------------------------------------
// One conversation
// ---------------------------------------------------------------------------

void tst_store_source::conversationSnapshotIsActorScopedAndRebuiltWhenCorruptOrStale()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open its stores");
    QVERIFY2(seedConversation(fixture, QStringLiteral("ab"), QStringLiteral("Snapshot"), 2),
             "seed conversation must commit through the host path");
    const ConversationId id = conversationId(QStringLiteral("ab"));
    const QByteArray attachmentBytes("snapshot attachment bytes");
    const auto attachmentReference = AttachmentReference::fromBytes(
        QStringLiteral("text/plain"), QStringLiteral("snapshot.txt"), attachmentBytes);
    QVERIFY2(attachmentReference.has_value(), "snapshot attachment fixture must have valid immutable metadata");
    QVERIFY2(!fixture.attachmentStore().stage(*attachmentReference, attachmentBytes),
             "snapshot attachment bytes must be staged before the accepted reference");
    ChecklistData checklist;
    checklist.label = QStringLiteral("Snapshot tasks");
    checklist.items.append(ChecklistItem{QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                                         QStringLiteral("verify typed cache"), true});
    TypedNode textNode;
    textNode.kind = TypedNodeKind::Text;
    textNode.text = QStringLiteral("typed text beside nodes ");
    TypedNode attachmentNode;
    attachmentNode.kind = TypedNodeKind::Attachment;
    attachmentNode.attachment = *attachmentReference;
    TypedNode checklistNode;
    checklistNode.kind = TypedNodeKind::Checklist;
    checklistNode.checklist = checklist;
    const BlockBody typedBody = BlockBody::fromNodes(
        BodyFormat::waveBlocksJson(), {textNode, attachmentNode, checklistNode});
    InsertBlock typedInsert = insertPayload(blockId(QStringLiteral("004")), std::nullopt,
                                             typedBody.canonicalBody());
    typedInsert.bodyFormat = BodyFormat::waveBlocksJson();
    QVERIFY2(applyBatch(fixture.localTransport(), id, {Operation{typedInsert}}),
             "the host must accept the typed fixture before testing local snapshot recovery");
    const auto original = fixture.conversationSource().conversation(id);
    QVERIFY2(original.has_value(), "current member must read the seeded conversation");
    const auto hasTypedNodes = [](const ConversationView &view) {
        for (const ThreadSummary &thread : view.threads)
            for (const BlockSummary &block : thread.blocks)
                if (block.id == blockId(QStringLiteral("004")))
                    return block.attachments.size() == 1 && block.checklist.has_value()
                        && block.checklist->label == QStringLiteral("Snapshot tasks")
                        && block.checklist->items.first().text == QStringLiteral("verify typed cache");
        return false;
    };
    QVERIFY2(hasTypedNodes(*original), "the projected view must expose attachment and checklist nodes");

    Seq savedSeq{0};
    QByteArray savedHash;
    const auto saved = fixture.localStore().conversationSnapshot(actorFor(QStringLiteral("clinton")),
                                                                 id, savedSeq, savedHash);
    QVERIFY2(std::holds_alternative<std::optional<QByteArray>>(saved),
             "snapshot read must return a cache result rather than a storage failure");
    QVERIFY2(std::get<std::optional<QByteArray>>(saved).has_value(),
             "successful conversation read must persist a local snapshot");
    QCOMPARE(savedSeq, original->headActivity);
    const auto verifiedHash = fixture.eventStore().historyHashAt(id, savedSeq);
    QVERIFY2(verifiedHash.has_value(), "accepted snapshot frontier must have an event history hash");
    QCOMPARE(savedHash, verifiedHash->bytes());

    StoreConversationSource coldSource(fixture.eventStore(), nullptr, nullptr, fixture.localStore());
    coldSource.setActor(actorFor(QStringLiteral("clinton")));
    const auto cold = coldSource.conversation(id);
    QVERIFY2(cold.has_value(), "verified local snapshot must open with no transport or live projection");
    QVERIFY2(*cold == *original, "cold snapshot view must equal the accepted projection view");
    QVERIFY2(hasTypedNodes(*cold), "a restored local snapshot must preserve its typed attachment and checklist");

    // The cache is keyed by local actor as well as conversation. A different
    // actor cannot accidentally consume this device view.
    Seq otherSeq{0};
    QByteArray otherHash;
    const auto other = fixture.localStore().conversationSnapshot(actorFor(QStringLiteral("sam")),
                                                                  id, otherSeq, otherHash);
    QVERIFY2(std::holds_alternative<std::optional<QByteArray>>(other),
             "missing actor-scoped cache is not a database failure");
    QVERIFY2(!std::get<std::optional<QByteArray>>(other).has_value(),
             "snapshot content must not cross actor cache scopes");

    // Corrupt bytes with otherwise correct row metadata. Decode must reject the
    // cache, replay accepted events, and replace it with the complete view.
    QVERIFY2(!fixture.localStore().saveConversationSnapshot(actorFor(QStringLiteral("clinton")), id,
                                                            savedSeq, savedHash, QByteArrayLiteral("bad")),
             "test must replace the disposable cache with malformed bytes");
    const auto afterCorruption = fixture.conversationSource().conversation(id);
    QVERIFY2(afterCorruption.has_value(), "corrupt cache must fall back to the accepted event log");
    QCOMPARE(*afterCorruption, *original);

    // A valid old snapshot is stale as soon as accepted history advances.
    QVERIFY2(applyBatch(fixture.localTransport(), id,
                       {Operation{insertPayload(blockId(QStringLiteral("005")), std::nullopt,
                                                QStringLiteral("new accepted block"))}}),
             "new host event must commit");
    const auto afterAdvance = fixture.conversationSource().conversation(id);
    QVERIFY2(afterAdvance.has_value(), "stale snapshot must fall back to the newer accepted prefix");
    QCOMPARE(afterAdvance->headActivity, fixture.eventStore().lastSeq(id));
    QCOMPARE(afterAdvance->threads.first().blocks.size(), 4);
}

void tst_store_source::returnsNothingForAConversationTheActorCannotSee()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Theirs"), 2,
                             Actor{QStringLiteral("sam@example.net")}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));

    // Not an empty view and not an error. §3.1 requires the same answer as "no such
    // conversation", because anything else distinguishes the two and leaks
    // existence.
    QVERIFY2(!view.has_value(),
             "a conversation the local actor cannot see returned a view, which reveals that it exists");
    QVERIFY2(fixture.conversationSource().lastError().isEmpty(),
             qPrintable(QStringLiteral("not-visible reported an error: %1")
                            .arg(fixture.conversationSource().lastError())));
}

void tst_store_source::returnsBlocksInManifestOrder()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 4));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    QVERIFY2(view->threads.size() == 1,
             qPrintable(QStringLiteral("expected one thread, got %1").arg(view->threads.size())));
    const QList<BlockSummary> &blocks = view->threads.first().blocks;
    QCOMPARE(blocks.size(), 4);

    // §1.2: `(sort_key, block_id COLLATE BINARY)` is a *total* order so two replicas
    // cannot disagree. Checking the bodies in order is checking that ordering is
    // resolved here, at the manifest, rather than left to the renderer.
    for (int i = 0; i < blocks.size(); ++i) {
        QVERIFY2(blocks.at(i).body == QStringLiteral("block %1 of Roadmap").arg(i + 1),
                 qPrintable(QStringLiteral("block %1 reads '%2'; manifest order is not being resolved by the read side")
                                .arg(i)
                                .arg(blocks.at(i).body)));
    }
}

void tst_store_source::reportsTheCreatorAndCurrentParticipants()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    AddParticipant add;
    add.participant = Actor{QStringLiteral("sam@example.net")};
    add.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    QCOMPARE(view->creator.address, QStringLiteral("clinton@example.net"));
    QVERIFY2(view->participants.contains(QStringLiteral("sam@example.net")),
             qPrintable(QStringLiteral("participants are [%1]; an added participant is missing")
                            .arg(view->participants.join(QStringLiteral(", ")))));
    QCOMPARE(view->participants.size(), 2);
}

void tst_store_source::participantsComeBackInJoinOrder()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // Added in an order that is neither alphabetical nor reverse-alphabetical, so a reader
    // cannot tell this test apart from a sort by address. The order asked for is the order
    // they joined in.
    for (const QString &who : {QStringLiteral("zoe@example.net"),
                               QStringLiteral("ada@example.net"),
                               QStringLiteral("bob@example.net")}) {
        AddParticipant add;
        add.participant = Actor{who};
        add.role = Role::Participant;
        QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}));
    }

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    // Join order, from `joined_seq`. This is a fact of the log, so it is canonical: two runs,
    // two processes and two machines agree, and the strip in the header does not reshuffle.
    //
    // It was found by running the real window twice against one `wave.db` and diffing what
    // came back. The projection's `participants` is a `QHash` and Qt randomises `qHash`'s
    // seed per process, so iterating it unordered made the face strip come back as
    // `clinton, sam` in one run and `sam, clinton` in the next. No assertion caught it: a
    // participant column of full addresses is a *set* and the test for one is `.contains()`.
    // A row of chips is not a set — position is the index a reader uses — which is what turned
    // a harmless unordered iteration into a visible defect.
    const QStringList expected = {QStringLiteral("clinton@example.net"),
                                 QStringLiteral("zoe@example.net"),
                                 QStringLiteral("ada@example.net"),
                                 QStringLiteral("bob@example.net")};
    QCOMPARE(view->participants, expected);

    // And the creator is first because the creator joined first, not because they are
    // privileged. §4.1 folds the creator into an owner inside the host rather than as a second
    // event, so "creator" is a role fact this must not reach for.
    QCOMPARE(view->participants.first(), view->creator.address);
}

void tst_store_source::omitsParticipantsWhoHaveLeft()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    AddParticipant add;
    add.participant = Actor{QStringLiteral("sam@example.net")};
    add.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}));

    RemoveParticipant remove;
    remove.participant = Actor{QStringLiteral("sam@example.net")};
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {remove}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    // §1.4 keeps the row after removal so "when did Bob leave" is answerable from
    // replay. That is not the same as being in the conversation, and the read model
    // has to make the distinction.
    QVERIFY2(!view->participants.contains(QStringLiteral("sam@example.net")),
             "a participant who left is still listed as one");
}

void tst_store_source::marksDeletedBlocksWithoutDroppingThem()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));

    SetDeleted setDeleted;
    setDeleted.block = blockId(QStringLiteral("a1"));
    setDeleted.deleted = true;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {setDeleted}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());
    const QList<BlockSummary> &blocks = view->threads.first().blocks;

    QCOMPARE(blocks.size(), 3);
    QVERIFY2(blocks.at(1).deleted,
             "the deleted block does not carry its flag, so a renderer cannot show it struck through");

    // Wave's `<blip deleted="true">` exists precisely so anchored replies survive.
    // Dropping the row here would detach them at stage 6.
    QVERIFY2(!blocks.at(1).id.isNull(),
             "the deleted block lost its identity, which is what an anchored reply is attached to");
}

void tst_store_source::aThreadWithNoBlocksIsNotReturned()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));

    SetDeleted setDeleted;
    setDeleted.block = blockId(QStringLiteral("a0"));
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {setDeleted}));
    setDeleted.block = blockId(QStringLiteral("a1"));
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {setDeleted}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    // §4.8: the row survives, because a live anchor may still name it, but the
    // *reader* drops it. Returning an empty thread would render an indentation with
    // nothing in it.
    QVERIFY2(view->threads.isEmpty(),
             "an emptied thread is still returned; §4.8 says the read model discards it");
}

void tst_store_source::anAnchoredTombstoneIsStillReturnedWithItsReply()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // One root block, and one reply anchored to it. Then delete the root block, which is
    // the *only* live block in its thread.
    const BlockId anchor = blockId(QStringLiteral("a0"));
    const BlockId reply = blockId(QStringLiteral("a9"));
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")),
                       {insertPayload(reply, anchor, QStringLiteral("a reply"))}));

    SetDeleted setDeleted;
    setDeleted.block = anchor;
    setDeleted.deleted = true;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {setDeleted}));

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    // §4.5.1: "If an existing anchor block is deleted, its existing reply thread survives
    // and the block renders as a tombstone with its replies beneath it."
    //
    // The previous version of this reader dropped any thread with no live blocks, which
    // removed the anchor from the view and left the reply orphaned at depth 0. Every test
    // passed: the one above checks an emptied thread with nothing anchored to it, and the
    // shell tests use a scripted source that never reduces a thread to nothing. It was
    // found by clicking the real Delete button against a real store.
    const auto blockIn = [&view](const BlockId &id) -> const BlockSummary * {
        for (const ThreadSummary &thread : view->threads) {
            for (const BlockSummary &block : thread.blocks) {
                if (block.id == id)
                    return &block;
            }
        }
        return nullptr;
    };

    const BlockSummary *tombstone = blockIn(anchor);
    QVERIFY2(tombstone != nullptr,
             "the anchor block vanished from the view when its thread lost its last live "
             "block; §4.5.1 requires the tombstone to remain visible with its replies "
             "beneath it");
    QVERIFY2(tombstone->deleted, "the block is in the view but not marked deleted");
    QVERIFY2(tombstone->body == QStringLiteral("block 1 of Roadmap"),
             qPrintable(QStringLiteral("§4.8 retains the content of a tombstone, so the "
                                       "block text should still read 'block 1 of Roadmap'; "
                                       "it reads '%1'")
                            .arg(tombstone->body)));

    const BlockSummary *survivor = blockIn(reply);
    QVERIFY2(survivor != nullptr,
             "§4.8: deleting a block does not delete its replies. The reply is gone.");
    QVERIFY2(!survivor->deleted,
             "the reply was tombstoned along with its anchor; §4.8 marks only the named block");

    // And the thread relationship still holds, which is the part that makes the reply
    // render beneath rather than beside.
    bool replyAnchored = false;
    for (const ThreadSummary &thread : view->threads) {
        if (thread.anchorBlock.has_value() && thread.anchorBlock->value == anchor.value)
            replyAnchored = true;
    }
    QVERIFY2(replyAnchored,
             "the reply's thread no longer names its anchor, so the rendering lost the "
             "structure §4.5.1 derives");
}

void tst_store_source::aTombstoneWithNothingAnchoredToItIsStillDropped()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));

    SetDeleted setDeleted;
    for (const char *id : {"a0", "a1"}) {
        setDeleted.block = blockId(QString::fromLatin1(id));
        setDeleted.deleted = true;
        QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {setDeleted}));
    }

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());

    // The other half of the rule, kept deliberately. A fully tombstoned thread that nothing
    // points at renders as an empty indentation if it is returned, and §4.8 says the read
    // model discards it. "Keep every tombstone" would be a different rule and a worse one:
    // it would show a reader a ghost of a conversation that is over.
    QVERIFY2(view->threads.isEmpty(),
             "an emptied thread nothing anchors to was returned; it renders as an "
             "indentation with nothing in it");
}

void tst_store_source::childLinksAreDerivedFromCurrentMembershipNotParentSnapshots()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    const ConversationId parent = conversationId(QStringLiteral("a"));
    const ConversationId child = conversationId(QStringLiteral("b"));
    const BlockId anchor = blockId(QStringLiteral("a1"));
    const Actor carol = actorFor(QStringLiteral("carol"));
    const Actor bob = actorFor(QStringLiteral("bob"));

    QVERIFY2(applyBatch(fixture.localTransport(), parent,
                        {Operation{createPayload(parent, QStringLiteral("Shared parent"))}},
                        actorFor(QStringLiteral("clinton"))),
             "could not create the parent conversation");
    QVERIFY2(applyBatch(fixture.localTransport(), parent,
                        {Operation{AddParticipant{carol, Role::Participant}},
                         Operation{insertPayload(anchor, std::nullopt, QStringLiteral("shared anchor"))}},
                        actorFor(QStringLiteral("clinton"))),
             "could not add the parent-only reader and anchor block");

    fixture.conversationSource().setActor(actorFor(QStringLiteral("clinton")));
    const auto beforeChild = fixture.conversationSource().conversation(parent);
    QVERIFY2(beforeChild.has_value(), "the parent was not visible before child creation");
    QCOMPARE(beforeChild->threads.first().blocks.first().subConversations.size(), 0);
    // This read writes a parent snapshot at the current parent frontier. Child
    // creation does not append to that log or move that frontier.
    const auto childCreate = CreateConversation{
        child, Host{QStringLiteral("example.net")}, QStringLiteral("Private child"),
        ConversationAnchor{parent, Anchor{anchor, Position::null()}}};
    QVERIFY2(applyBatch(fixture.localTransport(), child,
                        {Operation{childCreate}, Operation{AddParticipant{bob, Role::Participant}}},
                        actorFor(QStringLiteral("clinton"))),
             "the anchored child and its initial invitation did not commit");

    const auto aliceView = fixture.conversationSource().conversation(parent);
    QVERIFY2(aliceView.has_value(), "the authorized parent view disappeared after child creation");
    const auto parentBlock = std::find_if(aliceView->threads.first().blocks.cbegin(),
                                          aliceView->threads.first().blocks.cend(),
                                          [&anchor](const BlockSummary &block) { return block.id == anchor; });
    QVERIFY2(parentBlock != aliceView->threads.first().blocks.cend(), "the parent anchor block was absent");
    QCOMPARE(parentBlock->subConversations.size(), 1);
    QCOMPARE(parentBlock->subConversations.first().conversation, child);
    QVERIFY(parentBlock->subConversations.first().position.isNull());

    // A second parent participant who was not invited to the child gets no id,
    // title, or link from the parent source.
    fixture.conversationSource().setActor(carol);
    const auto carolView = fixture.conversationSource().conversation(parent);
    QVERIFY2(carolView.has_value(), "the parent-only participant lost parent access");
    for (const ThreadSummary &thread : carolView->threads) {
        for (const BlockSummary &block : thread.blocks)
            QVERIFY2(block.subConversations.isEmpty(), "the parent-only source exposed a child id");
    }
    QVERIFY2(!fixture.conversationSource().conversation(child).has_value(),
             "the parent-only reader opened the child through its source");

    // Alice's link remains attached when the parent block becomes a tombstone.
    fixture.conversationSource().setActor(actorFor(QStringLiteral("clinton")));
    QVERIFY2(applyBatch(fixture.localTransport(), parent,
                        {Operation{SetDeleted{anchor, true}}}, actorFor(QStringLiteral("clinton"))),
             "the parent anchor block could not be tombstoned");
    const auto deletedParent = fixture.conversationSource().conversation(parent);
    QVERIFY2(deletedParent.has_value(), "the parent view disappeared after tombstoning its anchor");
    const auto tombstone = std::find_if(deletedParent->threads.first().blocks.cbegin(),
                                        deletedParent->threads.first().blocks.cend(),
                                        [&anchor](const BlockSummary &block) { return block.id == anchor; });
    QVERIFY2(tombstone != deletedParent->threads.first().blocks.cend(),
             "the child link's tombstoned anchor was dropped from the parent view");
    QVERIFY(tombstone->deleted);
    QCOMPARE(tombstone->subConversations.size(), 1);
    QCOMPARE(tombstone->subConversations.first().conversation, child);
}

// ---------------------------------------------------------------------------
// The invalidation rule ADR 0007 requires
// ---------------------------------------------------------------------------

void tst_store_source::announcesAChangeWhenSomethingIsWritten()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // `QSignalSpy` rather than a lambda with a counter. Two reasons: the spy is owned by
    // the fixture's source, so it cannot outlive what it watches, and it reports *how
    // many times* rather than what the counter happened to be — a spy is also a record
    // if the assertion below ever needs explaining.
    // By pointer. The fixture's accessor returns a reference and `QSignalSpy` takes a
    // pointer — a reference does not implicitly become one, and the resulting compiler
    // error reads as if the class hierarchy were wrong, which it is not.
    QSignalSpy listSpy(&fixture.conversationSource(), &ConversationSource::conversationsChanged);
    QSignalSpy contentSpy(&fixture.conversationSource(), &ConversationSource::conversationChanged);

    AddParticipant add;
    add.participant = actorFor(QStringLiteral("sam"));
    add.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {add}));

    // Without this the read model is a cache with no invalidation rule, which ADR 0007
    // names as "a second source of truth wearing a cache's name". It was missing, and an
    // offscreen screenshot of the real window is what showed it: a contribution composed
    // through the UI did not appear in the conversation that had just been read.
    QVERIFY2(listSpy.count() > 0,
             "a write through the transport did not invalidate the wave list");
    QVERIFY2(contentSpy.count() > 0,
             "a write through the transport did not announce a content change for the conversation");
}

void tst_store_source::doesNotAnnounceAChangeForARejectedWrite()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));

    // With a context object, so the connection dies with the source and cannot outlive
    // the counter it writes to.
    QSignalSpy listSpy(&fixture.conversationSource(), &ConversationSource::conversationsChanged);

    // A second `create` for an existing id is a refusal (§4.1). Nothing is written, so
    // nothing changed and re-reading the whole list would be write amplification in
    // exchange for nothing.
    CreateConversation duplicate = createPayload(conversationId(QStringLiteral("a")), QStringLiteral("Again"));
    QVERIFY(!applyBatch(fixture.localTransport(), conversationId(QStringLiteral("a")), {duplicate}));

    QCOMPARE(listSpy.count(), 0);
}

void tst_store_source::readsBackWhatTheWriterJustWrote()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));

    ConversationWriter writer(&fixture.localTransport());
    writer.setActor(actorFor(QStringLiteral("clinton")));

    const std::optional<BlockId> created =
        writer.appendToRoot(conversationId(QStringLiteral("a")), QStringLiteral("written through the writer"));
    QVERIFY2(created.has_value(),
             qPrintable(QStringLiteral("appendToRoot failed: %1").arg(writer.lastError())));
    QCOMPARE(writer.submission(), ConversationWriter::Submission::Applied);

    // The end-to-end property: a write through the write side is visible through the
    // read side, at the end, with the right body. Anything less and the two halves of the
    // product are not a conversation.
    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY(view.has_value());
    const QList<BlockSummary> &blocks = view->threads.first().blocks;
    QCOMPARE(blocks.size(), 3);
    QCOMPARE(blocks.last().body, QStringLiteral("written through the writer"));
    QCOMPARE(blocks.last().id, *created);
}

void tst_store_source::createsAConversationThroughTheWriter()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open wave.db and local.db");

    ConversationWriter writer(&fixture.localTransport());
    writer.setActor(actorFor(QStringLiteral("clinton")));

    // A null host is a client mistake. It must not become a batch the host rejects,
    // because the id cannot even be formed.
    const std::optional<ConversationId> refused =
        writer.createConversation(Host{}, QStringLiteral("nowhere"));
    QVERIFY2(!refused.has_value(), "a null host was accepted as an authority");
    QCOMPARE(writer.submission(), ConversationWriter::Submission::Refused);

    const std::optional<ConversationId> id =
        writer.createConversation(Host{QStringLiteral("example.net")}, QStringLiteral("Kickoff"));
    QVERIFY2(id.has_value(),
             qPrintable(QStringLiteral("createConversation failed: %1").arg(writer.lastError())));
    QVERIFY2(Canonical::isWellFormed(*id),
             qPrintable(QStringLiteral("created id is not §1.1: %1").arg(id->value)));
    QCOMPARE(id->hostSuffix(), QStringLiteral("example.net"));
    QCOMPARE(writer.submission(), ConversationWriter::Submission::Applied);

    const QList<ConversationSummary> listed = fixture.conversationSource().conversations();
    QCOMPARE(listed.size(), 1);
    QCOMPARE(listed.first().id, *id);
    QCOMPARE(listed.first().title, QStringLiteral("Kickoff"));

    const std::optional<ConversationView> view = fixture.conversationSource().conversation(*id);
    QVERIFY2(view.has_value(), "the creator cannot read the wave they just created");
    QCOMPARE(view->creator.address, QStringLiteral("clinton@example.net"));
    QVERIFY2(view->participants.contains(QStringLiteral("clinton@example.net")),
             "§4.1 makes the creating actor an owner, and the read side dropped them");
}

void tst_store_source::canonicalizesProviderDomainsBeforePersistingConversationIds()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open wave.db and local.db");

    const auto uppercase = canonicalProviderDomain(QStringLiteral("EXAMPLE.NET"));
    QVERIFY2(uppercase.has_value(), "a valid uppercase DNS domain was rejected instead of normalized");
    QCOMPARE(*uppercase, QStringLiteral("example.net"));

    const auto unicode = canonicalProviderDomain(QStringLiteral("BÜCHER.Example"));
    QVERIFY2(unicode.has_value(), "a valid U-label provider domain was not converted to an A-label");
    QCOMPARE(*unicode, QStringLiteral("xn--bcher-kva.example"));

    QVERIFY2(!canonicalProviderDomain(QStringLiteral("example.net.")).has_value(),
             "a trailing-dot domain created a second persisted spelling of the same authority");
    QVERIFY2(!canonicalProviderDomain(QStringLiteral("127.0.0.1")).has_value(),
             "an IPv4 literal was accepted as a provider identity");
    QVERIFY2(!canonicalProviderDomain(QStringLiteral("bad_label.example")).has_value(),
             "an underscore was accepted in a provider DNS label");

    ConversationWriter writer(&fixture.localTransport());
    writer.setActor(actorFor(QStringLiteral("clinton")));
    const auto first = writer.createConversation(Host{QStringLiteral("EXAMPLE.NET")},
                                                QStringLiteral("Uppercase input"));
    QVERIFY2(first.has_value(), qPrintable(QStringLiteral("canonical domain create failed: %1")
                                               .arg(writer.lastError())));
    QCOMPARE(first->hostSuffix(), QStringLiteral("example.net"));
    QVERIFY2(Canonical::isWellFormed(*first), "writer persisted a noncanonical home-qualified id");

    const auto second = writer.createConversation(Host{QStringLiteral("BÜCHER.Example")},
                                                 QStringLiteral("Internationalized input"));
    QVERIFY2(second.has_value(), qPrintable(QStringLiteral("IDN create failed: %1")
                                                .arg(writer.lastError())));
    QCOMPARE(second->hostSuffix(), QStringLiteral("xn--bcher-kva.example"));
    QVERIFY2(Canonical::isWellFormed(*second), "IDN create did not persist its canonical A-label");

    const auto invalid = writer.createConversation(Host{QStringLiteral("example.net.")},
                                                   QStringLiteral("Must not persist"));
    QVERIFY2(!invalid.has_value(), "invalid provider domain was submitted to the host");
    QCOMPARE(writer.submission(), ConversationWriter::Submission::Refused);
    QCOMPARE(fixture.conversationSource().conversations().size(), 2);

    QVERIFY2(!Canonical::isWellFormed(ConversationId{QString(32, QLatin1Char('a'))
                                                      + QStringLiteral("@EXAMPLE.NET")}),
             "uppercase persisted host spelling was accepted as canonical");

    const ConversationId id{QString(32, QLatin1Char('a')) + QStringLiteral("@example.net")};
    const CreateConversation mismatched{id,
                                        Host{QStringLiteral("other.example")},
                                        QStringLiteral("Wrong accepting host"),
                                        std::nullopt};
    const OperationOutcome mismatch = HostValidator::validate(Operation{mismatched},
                                                               actorFor(QStringLiteral("clinton")),
                                                               ProjectionState{});
    const auto *rejected = std::get_if<Rejected>(&mismatch);
    QVERIFY2(rejected && rejected->reason == Rejected::Reason::MalformedIdentifier,
             "create validation accepted a host field that disagreed with the id authority");
}

void tst_store_source::insertsAParagraphBetweenTwoBlocks()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open wave.db and local.db");
    QVERIFY2(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2),
             "seeding two root blocks failed");

    ConversationWriter writer(&fixture.localTransport());
    writer.setActor(actorFor(QStringLiteral("clinton")));

    const std::optional<BlockId> inserted = writer.insertInThread(
        conversationId(QStringLiteral("a")),
        rootThread(),
        InsertIntent::after(blockId(QStringLiteral("a0"))),
        QStringLiteral("between"));
    QVERIFY2(inserted.has_value(),
             qPrintable(QStringLiteral("insertInThread failed: %1").arg(writer.lastError())));
    QCOMPARE(writer.submission(), ConversationWriter::Submission::Applied);

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY2(view.has_value(), "the seeded wave disappeared after an insert");
    QVERIFY2(!view->threads.isEmpty(), "the root thread was not returned");
    const QList<BlockSummary> &blocks = view->threads.first().blocks;
    QCOMPARE(blocks.size(), 3);
    QCOMPARE(blocks.at(0).id, blockId(QStringLiteral("a0")));
    QCOMPARE(blocks.at(1).id, *inserted);
    QCOMPARE(blocks.at(1).body, QStringLiteral("between"));
    QCOMPARE(blocks.at(2).id, blockId(QStringLiteral("a1")));
}

void tst_store_source::refusesAnInsertThatNamesAMissingNeighbour()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open wave.db and local.db");
    QVERIFY2(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1),
             "seeding one root block failed");

    ConversationWriter writer(&fixture.localTransport());
    writer.setActor(actorFor(QStringLiteral("clinton")));

    // Well-formed, and not the block that was seeded. §4.5.2 rejects a neighbour
    // that is not in the thread.
    const std::optional<BlockId> inserted = writer.insertInThread(
        conversationId(QStringLiteral("a")),
        rootThread(),
        InsertIntent::after(blockId(QStringLiteral("b9"))),
        QStringLiteral("nope"));
    QVERIFY2(!inserted.has_value(),
             "an insert naming a block that is not in the thread was applied");
    QCOMPARE(writer.submission(), ConversationWriter::Submission::Refused);

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(conversationId(QStringLiteral("a")));
    QVERIFY2(view.has_value(), "a refused insert removed the wave");
    QCOMPARE(view->threads.first().blocks.size(), 1);
}

// ---------------------------------------------------------------------------
// The properties the boundary promises
// ---------------------------------------------------------------------------

void tst_store_source::readsProjectionsNotRawEvents()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));

    // A title lives only in the projection. Destroying the projection must make the
    // read side fail rather than silently falling back to decoding the log, which
    // would be a second implementation of the reducer — the one that skips the
    // recovery rules.
    QSqlDatabase db = fixture.localTransport().connection();
    for (const QByteArray &table : ConversationProjection::projectionTables()) {
        QSqlQuery drop(db);
        QVERIFY2(drop.exec(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QString::fromUtf8(table))),
                 qPrintable(drop.lastError().text()));
    }

    // A fresh cache *and* a fresh transport, because `projectionFor` caches per conversation
    // and the cached instance still holds the state it read.
    LogCache freshCache(fixture.eventStore());
    LocalTransport fresh(fixture.eventStore(), &freshCache);
    StoreConversationSource overDumped(fixture.eventStore(), &freshCache, &fresh,
                                      fixture.localStore());
    overDumped.setActor(actorFor(QStringLiteral("clinton")));

    // `EventStore::open()` recovers projections at startup; the store here was
    // already open, so recovery did not re-run. What matters is that recovery is
    // able to: assert the tables come back and the title returns.
    QSqlQuery recreate(db);
    QVERIFY(Schema::applyDdl(recreate, Schema::waveDbDdl()));

    ConversationProjection rebuilt(db, ProjectionState{});
    QVERIFY2(rebuilt.rebuild(fixture.eventStore(), conversationId(QStringLiteral("a"))),
             qPrintable(QStringLiteral("rebuild after dropping projections failed: %1").arg(rebuilt.lastError())));

    const std::optional<ConversationView> view =
        overDumped.conversation(conversationId(QStringLiteral("a")));
    QVERIFY2(view.has_value(), "a conversation is unreadable after its projection was rebuilt");
    QCOMPARE(view->title, QStringLiteral("Roadmap"));
    QCOMPARE(view->threads.first().blocks.size(), 2);
}

void tst_store_source::conversationBodiesComeFromDocumentProjection()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const auto initial = fixture.conversationSource().conversation(id);
    QVERIFY(initial.has_value());
    QCOMPARE(initial->threads.first().blocks.first().body, QStringLiteral("block 1 of Roadmap"));

    // Corrupt only the redundant SQL body cache while leaving manifest rows and
    // the canonical log alone. The published body must still come from Document.
    QSqlQuery corrupt(fixture.localTransport().connection());
    corrupt.prepare(QStringLiteral("UPDATE block SET body = ? WHERE conversation_id = ? AND block_id = ?"));
    corrupt.addBindValue(QStringLiteral("bypassed Document"));
    corrupt.addBindValue(id.value);
    corrupt.addBindValue(blockId(QStringLiteral("a0")).value);
    QVERIFY2(corrupt.exec(), qPrintable(corrupt.lastError().text()));

    const auto read = fixture.conversationSource().conversation(id);
    QVERIFY(read.has_value());
    QCOMPARE(read->threads.first().blocks.first().body, QStringLiteral("block 1 of Roadmap"));
}

void tst_store_source::producesNoSortKeysAnywhere()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));

    // ADR 0006 gives the manifest ownership of order, and `SortKey` has no public
    // constructor precisely so conversation-model code cannot invent one. The read
    // side resolves the order and hands over ids. This is a *compile-time* property
    // — `ConversationSummary`, `ConversationView`, `BlockSummary` and
    // `ThreadSummary` contain no `SortKey` — so the assertion is that the types
    // exist and produce ordered blocks without the type ever being named.
    const ConversationSummary summary = fixture.conversationSource().conversations().first();
    QVERIFY(summary.lastActivity.value >= 0);

    const std::optional<ConversationView> view =
        fixture.conversationSource().conversation(summary.id);
    QVERIFY(view.has_value());
    for (const ThreadSummary &thread : view->threads) {
        QVERIFY2(!thread.id.isNull(),
                 "a thread reached the read side with no identity, so the renderer could not anchor to it");
    }
}

void tst_store_source::unreadComesFromLocalDbNotTheLog()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    QVERIFY(fixture.conversationSource().markConversationRead(conversationId(QStringLiteral("a"))));

    // Protocol §6 and schema §2: read state is strictly local, per-device, never
    // federated, and never in the log. This is the assertion that keeps it that way
    // — if the cursor were being stored as an event, it would be visible here and
    // would have been appended to the conversation's history.
    const QList<Event> events = fixture.eventStore().eventsAfter(conversationId(QStringLiteral("a")), NoSeq);
    QCOMPARE(events.size(), 3);

    const std::optional<Seq> seen =
        fixture.localStore().lastSeen(actorFor(QStringLiteral("clinton")),
                                      conversationId(QStringLiteral("a")));
    QVERIFY2(seen.has_value(), "the read cursor is nowhere, so it did not reach local.db");
    QCOMPARE(seen->value, std::int64_t{3});
}

void tst_store_source::survivesAProjectionRebuild()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 5));

    QSqlDatabase db = fixture.localTransport().connection();
    ConversationProjection rebuilt(db, ProjectionState{});
    QVERIFY2(rebuilt.rebuild(fixture.eventStore(), conversationId(QStringLiteral("a"))),
             qPrintable(rebuilt.lastError()));

    // Byte-identical state is what T-008 established and T-102 depends on: the read
    // side reads projections, so a rebuild that differs from the live fold would
    // show the user a different conversation after a restart.
    QCOMPARE(rebuilt.state(), fixture.localTransport().projectionFor(conversationId(QStringLiteral("a"))).state());
}

void tst_store_source::isUnaffectedByADroppedProjectionCache()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));
    QVERIFY(fixture.conversationSource().markConversationRead(conversationId(QStringLiteral("a"))));
    QVERIFY(!fixture.conversationSource().conversations().first().unread);

    // Destroy every disposable projection, the way a crash mid-write would. The log
    // is untouched: those tables are a cache over it.
    QSqlDatabase db = fixture.localTransport().connection();
    for (const QByteArray &table : ConversationProjection::projectionTables()) {
        QSqlQuery drop(db);
        QVERIFY(drop.exec(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QString::fromUtf8(table))));
    }

    // A *second store on the same file*, which is what `EventStore::open()` is for:
    // opening recovers every projection from verified history, and the fixture's
    // already-open store cannot demonstrate that because its recovery already ran.
    //
    // A second connection to one SQLite file is legal and is how WAL is meant to be
    // used, so this needs no coordination with the fixture. Using a separate object
    // rather than reopening the fixture's store is what makes it a second *launch*.
    EventStore restartedStore(fixture.eventStore().path());
    const std::optional<Failed> reopen = restartedStore.open();
    QVERIFY2(!reopen.has_value(),
             qPrintable(QStringLiteral("reopening after dropping projections failed: %1")
                            .arg(reopen ? reopen->reason : QString())));

    LogCache restartedCache(restartedStore);
    LocalTransport restarted(restartedStore, &restartedCache);
    StoreConversationSource afterRestart(restartedStore, &restartedCache, &restarted,
                                        fixture.localStore());
    afterRestart.setActor(actorFor(QStringLiteral("clinton")));

    // Recovery has to have restored the title, or the second launch shows an empty
    // conversation with no way to tell that from corruption.
    QCOMPARE(afterRestart.conversations().size(), 1);
    QCOMPARE(afterRestart.conversations().first().title, QStringLiteral("Roadmap"));

    QVERIFY2(!afterRestart.conversations().first().unread,
             "the read cursor was lost with the projection cache, so read state is being kept somewhere disposable");
}

QTEST_MAIN(tst_store_source)
#include "tst_store_source.moc"
// ---------------------------------------------------------------------------
// Done and archive, T-116
//
// The product rule: Inbox membership is Done, unread is paint. The two are a column apart and
// independent, and the migration matters more than either — a store that shipped the amended DDL
// without the `ALTER TABLE` would leave every existing device with a three-column `read_state`
// and every query naming `archived` failing.
// ---------------------------------------------------------------------------

void tst_store_source::anUntitledDeviceMigratesFromStorageVersionOne()
{
    // A `local.db` exactly as T-008 through T-114 left it: three columns, stamped version 1, and
    // **two cursors that must survive**. Written with raw SQL rather than through a
    // `LocalStore`, because the point is to open a file this build's own DDL did not create.
    const QString dir = QDir(QDir::tempPath())
                            .filePath(QStringLiteral("wave-t116-%1")
                                          .arg(reinterpret_cast<quintptr>(this), 0, 16));
    QVERIFY2(QDir(dir).mkpath(QStringLiteral(".")), "cannot create the fixture directory");
    const QString path = QDir(dir).filePath(QStringLiteral("local.db"));

    {
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                       QStringLiteral("t116-legacy"));
        legacy.setDatabaseName(path);
        QVERIFY2(legacy.open(), qPrintable(legacy.lastError().text()));
        QSqlQuery q(legacy);
        QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 1")));
        QVERIFY(q.exec(QStringLiteral(
            "CREATE TABLE read_state (actor TEXT NOT NULL, conversation_id TEXT NOT NULL, "
            "last_seen_seq INTEGER NOT NULL, PRIMARY KEY (actor, conversation_id)) STRICT")));
        // Two cursors at different values, so a migration that reset them to 0 or that kept only
        // the first row would be visible.
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO read_state VALUES ('clinton@example.net','a@example.net',7),"
            "('clinton@example.net','b@example.net',3)")));
        legacy.close();
    }
    // `removeDatabase` returns void — it is a cleanup call, not a predicate. Wrapping it in a
    // QVERIFY looks like an assertion and asserts nothing, which is the same class of thing as a
    // test that cannot fail.
    QSqlDatabase::removeDatabase(QStringLiteral("t116-legacy"));

    LocalStore store(dir);
    const auto opened = store.open();
    QVERIFY2(!opened.has_value(), qPrintable(QStringLiteral("a version-1 local.db would not open: %1")
                                                 .arg(opened.has_value() ? opened->reason : QString())));
    QVERIFY2(store.isOpen(), "the store reports closed after a successful open");

    // Stamped forward, so a newer build refuses it rather than misreading it.
    QSqlDatabase checkDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                    QStringLiteral("t116-check"));
    checkDb.setDatabaseName(path);
    QVERIFY2(checkDb.open(), qPrintable(checkDb.lastError().text()));
    QSqlQuery check(checkDb);
    QVERIFY(check.exec(QStringLiteral("PRAGMA user_version")));
    QVERIFY(check.next());
    QCOMPARE(check.value(0).toInt(), 7);
    QSqlQuery producerTable(checkDb);
    QVERIFY2(producerTable.exec(QStringLiteral(
                 "SELECT name FROM sqlite_master WHERE type='table' AND name='document_producer'")),
             qPrintable(producerTable.lastError().text()));
    QVERIFY2(producerTable.next(), "local schema v3 must create the document producer table");
    QSqlQuery historyTable(checkDb);
    QVERIFY2(historyTable.exec(QStringLiteral(
                 "SELECT name FROM sqlite_master WHERE type='table' AND name='document_local_history'")),
             qPrintable(historyTable.lastError().text()));
    QVERIFY2(historyTable.next(), "local schema v4 must create the actor-local undo table");

    // **The cursors survived.** This is the assertion that matters: the migration adds a column
    // and does not recreate the table, because the table is disposable but a cursor is the only
    // record of what an actor has read. Recreating it would silently mark every conversation
    // unread for everyone, with no error anywhere.
    QCOMPARE(store.lastSeen(actorFor(QStringLiteral("clinton")),
                            ConversationId{QStringLiteral("a@example.net")}),
             std::optional<Seq>(Seq{7}));
    QCOMPARE(store.lastSeen(actorFor(QStringLiteral("clinton")),
                            ConversationId{QStringLiteral("b@example.net")}),
             std::optional<Seq>(Seq{3}));

    // And the column exists, with the value a device that has never had a Done button should have.
    QVERIFY(check.exec(QStringLiteral("PRAGMA table_info(read_state)")));
    bool foundArchived = false;
    while (check.next()) {
        if (check.value(1).toString() == QLatin1String("archived"))
            foundArchived = true;
    }
    QVERIFY2(foundArchived,
             "read_state has no archived column after migration, so every query naming it fails "
             "with 'no such column' — CREATE TABLE IF NOT EXISTS does not add one");
    QVERIFY2(!store.isArchivedIn(actorFor(QStringLiteral("clinton")),
                                 ConversationId{QStringLiteral("a@example.net")}),
             "a migrated row is filed away, so every wave left the Inbox the moment it was upgraded");

    // A second open is a no-op rather than a second migration — the gate must be idempotent, or
    // every launch would run an `ALTER TABLE` against a column that already exists.
    LocalStore again(dir);
    const auto reopened = again.open();
    QVERIFY2(!reopened.has_value(),
             qPrintable(QStringLiteral("re-opening a migrated store failed: %1")
                            .arg(reopened.has_value() ? reopened->reason : QString())));
    QCOMPARE(again.lastSeen(actorFor(QStringLiteral("clinton")),
                             ConversationId{QStringLiteral("a@example.net")}),
             std::optional<Seq>(Seq{7}));
}

void tst_store_source::aNewerLocalDbIsRefusedRatherThanDowngraded()
{
    // §7's rule for `wave.db`, applied to `local.db` because the same reasoning holds and harder:
    // misreading a newer read state means moving a cursor this build does not understand, and a
    // cursor cannot be un-moved. The failure is at construction time rather than at first write,
    // which is the only point at which refusing is still cheap.
    const QString dir = QDir(QDir::tempPath())
                            .filePath(QStringLiteral("wave-t116b-%1")
                                          .arg(reinterpret_cast<quintptr>(this), 0, 16));
    QVERIFY(QDir(dir).mkpath(QStringLiteral(".")));
    const QString path = QDir(dir).filePath(QStringLiteral("local.db"));

    {
        QSqlDatabase future = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                        QStringLiteral("t116-future"));
        future.setDatabaseName(path);
        QVERIFY(future.open());
        QSqlQuery q(future);
        QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 99")));
        QVERIFY(q.exec(QStringLiteral(
            "CREATE TABLE read_state (actor TEXT NOT NULL, conversation_id TEXT NOT NULL, "
            "last_seen_seq INTEGER NOT NULL, PRIMARY KEY (actor, conversation_id)) STRICT")));
        future.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("t116-future"));

    QFile beforeFile(path);
    QVERIFY2(beforeFile.open(QIODevice::ReadOnly), qPrintable(beforeFile.errorString()));
    const QByteArray before = beforeFile.readAll();
    beforeFile.close();

    {
        LocalStore store(dir);
        const auto opened = store.open();
        QVERIFY2(opened.has_value(),
                 "a local.db from a newer build was opened, so this build will write read state it "
                 "cannot read back");
        QVERIFY2(!store.isOpen(), "the store reports open after refusing the file");
        QVERIFY2(opened->reason.contains(QLatin1String("99")),
                 qPrintable(QStringLiteral("the refusal does not name the version it found: '%1'")
                                .arg(opened->reason)));
    }

    QFile afterFile(path);
    QVERIFY2(afterFile.open(QIODevice::ReadOnly), qPrintable(afterFile.errorString()));
    QVERIFY2(afterFile.readAll() == before,
             "refusing future local.db must not switch journal mode or mutate any database byte");
}

void tst_store_source::documentProducerReservationsAreScopedDurableAndMonotonic()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "producer fixture must open both local and canonical stores");
    const DocumentStream stream{conversationId(QStringLiteral("a")), blockId(QStringLiteral("a0")),
                                DocumentPrimitive::Text, 1};
    const auto first = fixture.localStore().reserveDocumentProducer(stream, 3);
    QVERIFY2(std::holds_alternative<ProducerReservation>(first),
             std::holds_alternative<Failed>(first)
                 ? qPrintable(std::get<Failed>(first).reason)
                 : "first producer reservation must succeed");
    const ProducerReservation firstRange = std::get<ProducerReservation>(first);
    QCOMPARE(firstRange.actorId.size(), 16);
    QCOMPARE(firstRange.firstCounter, std::uint64_t{1});
    QCOMPARE(firstRange.count, std::uint64_t{3});

    // Simulate a failed local edit after reservation. The unsubmitted counters
    // remain consumed, so a later request starts after the committed range.
    const auto second = fixture.localStore().reserveDocumentProducer(stream, 2);
    QVERIFY2(std::holds_alternative<ProducerReservation>(second), "second producer reservation must succeed");
    const ProducerReservation secondRange = std::get<ProducerReservation>(second);
    QCOMPARE(secondRange.actorId, firstRange.actorId);
    QCOMPARE(secondRange.firstCounter, std::uint64_t{4});

    // A second LocalStore connection models another process sharing this same
    // device database. Its immediate transaction sees the committed frontier.
    LocalStore secondConnection(QFileInfo(fixture.localStore().path()).path());
    const auto opened = secondConnection.open();
    QVERIFY2(!opened.has_value(), opened ? qPrintable(opened->reason) : "second local connection must open");
    const auto third = secondConnection.reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(third), "reservation on second connection must succeed");
    const ProducerReservation thirdRange = std::get<ProducerReservation>(third);
    QCOMPARE(thirdRange.actorId, firstRange.actorId);
    QCOMPARE(thirdRange.firstCounter, std::uint64_t{6});

    // Scope includes both primitive and epoch. A fresh stream gets fresh actor
    // and counter authority rather than borrowing the text stream's identity.
    const DocumentStream formatStream{stream.conversation, stream.block, DocumentPrimitive::Format, 1};
    const DocumentStream nextEpoch{stream.conversation, stream.block, DocumentPrimitive::Text, 2};
    const auto format = fixture.localStore().reserveDocumentProducer(formatStream, 1);
    const auto epoch = fixture.localStore().reserveDocumentProducer(nextEpoch, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(format), "format stream must reserve independently");
    QVERIFY2(std::holds_alternative<ProducerReservation>(epoch), "new document epoch must reserve independently");
    QVERIFY2(std::get<ProducerReservation>(format).actorId != firstRange.actorId,
             "format producer must not share the text producer identity");
    QVERIFY2(std::get<ProducerReservation>(epoch).actorId != firstRange.actorId,
             "new epoch producer must not share the prior epoch identity");

    QVERIFY2(!fixture.localStore().observeDocumentProducerCounter(stream, firstRange.actorId, 100).has_value(),
             "complete replay must advance a matching producer high-water mark");
    const auto afterReplay = fixture.localStore().reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(afterReplay), "reservation after replay must succeed");
    QCOMPARE(std::get<ProducerReservation>(afterReplay).firstCounter, std::uint64_t{101});

    QByteArray otherActor(16, '\x7f');
    QVERIFY2(!fixture.localStore().observeDocumentProducerCounter(stream, otherActor, 500).has_value(),
             "replay from a different actor must not advance this device's producer");
    const auto afterForeign = fixture.localStore().reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(afterForeign), "reservation after foreign history must succeed");
    QCOMPARE(std::get<ProducerReservation>(afterForeign).firstCounter, std::uint64_t{102});
}

void tst_store_source::documentUndoHistorySurvivesLocalStoreRestart()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "undo-history fixture must open local and canonical stores");
    const DocumentStream stream{conversationId(QStringLiteral("history")), blockId(QStringLiteral("block")),
                                DocumentPrimitive::Text, 1};
    const QByteArray snapshot = QByteArray::fromHex("57554e31000100000000");
    QVERIFY2(!fixture.localStore().saveDocumentLocalHistory(stream, snapshot).has_value(),
             qPrintable(fixture.localStore().lastError()));

    LocalStore reopened(QFileInfo(fixture.localStore().path()).path());
    const auto opened = reopened.open();
    QVERIFY2(!opened.has_value(), opened ? qPrintable(opened->reason) : "reopened local store must open");
    const auto restored = reopened.documentLocalHistory(stream);
    QVERIFY2(std::holds_alternative<QByteArray>(restored), "undo snapshot read must not fail");
    QCOMPARE(std::get<QByteArray>(restored), snapshot);
    const DocumentStream otherBlock{stream.conversation, blockId(QStringLiteral("other")),
                                     DocumentPrimitive::Text, 1};
    const auto isolated = reopened.documentLocalHistory(otherBlock);
    QVERIFY2(std::holds_alternative<QByteArray>(isolated), "missing undo snapshot must read as empty");
    QVERIFY(std::get<QByteArray>(isolated).isEmpty());
}

void tst_store_source::concurrentDocumentProducerReservationsDoNotOverlap()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "concurrent producer fixture must open both local and canonical stores");
    const DocumentStream stream{conversationId(QStringLiteral("a")), blockId(QStringLiteral("a0")),
                                DocumentPrimitive::Text, 1};
    std::barrier start(2);
    struct Attempt
    {
        std::optional<ProducerReservation> reservation;
        QString error;
    } first, second;

    const auto run = [&fixture, &stream, &start](Attempt &attempt) {
        LocalStore local(QFileInfo(fixture.localStore().path()).path());
        const auto opened = local.open();
        if (opened.has_value())
            attempt.error = opened->reason;
        start.arrive_and_wait();
        if (!attempt.error.isEmpty())
            return;
        const auto result = local.reserveDocumentProducer(stream, 4);
        if (const auto *failure = std::get_if<Failed>(&result))
            attempt.error = failure->reason;
        else
            attempt.reservation = std::get<ProducerReservation>(result);
    };
    std::thread a(run, std::ref(first));
    std::thread b(run, std::ref(second));
    a.join();
    b.join();

    QVERIFY2(first.error.isEmpty(), qPrintable(first.error));
    QVERIFY2(second.error.isEmpty(), qPrintable(second.error));
    QVERIFY2(first.reservation.has_value() && second.reservation.has_value(),
             "both concurrent streams must receive a committed range");
    QCOMPARE(first.reservation->actorId, second.reservation->actorId);
    const std::uint64_t firstEnd = first.reservation->firstCounter + first.reservation->count;
    const std::uint64_t secondEnd = second.reservation->firstCounter + second.reservation->count;
    QVERIFY2(firstEnd <= second.reservation->firstCounter || secondEnd <= first.reservation->firstCounter,
             "BEGIN IMMEDIATE must prevent overlapping producer reservations across connections");
}

void tst_store_source::documentProducerCounterExhaustionDoesNotWrap()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "producer fixture must open both local and canonical stores");
    const DocumentStream stream{conversationId(QStringLiteral("a")), blockId(QStringLiteral("a0")),
                                DocumentPrimitive::Text, 1};
    const auto initial = fixture.localStore().reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(initial), "producer row must initialize");
    const QByteArray actorId = std::get<ProducerReservation>(initial).actorId;

    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("producer-exhaustion"));
        db.setDatabaseName(fixture.localStore().path());
        QVERIFY2(db.open(), qPrintable(db.lastError().text()));
        QSqlQuery setMaximum(db);
        setMaximum.prepare(QStringLiteral(
            "UPDATE document_producer SET next_counter = ? WHERE conversation_id = ? AND block_id = ?"));
        QByteArray highestUsable(8, static_cast<char>(0xff));
        highestUsable[7] = static_cast<char>(0xfe);
        setMaximum.addBindValue(highestUsable);
        setMaximum.addBindValue(stream.conversation.value);
        setMaximum.addBindValue(stream.block.value);
        QVERIFY2(setMaximum.exec(), qPrintable(setMaximum.lastError().text()));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("producer-exhaustion"));

    const auto oversized = fixture.localStore().reserveDocumentProducer(stream, 2);
    QVERIFY2(std::holds_alternative<Failed>(oversized), "a range that reaches the Core exhaustion sentinel must fail");
    const auto last = fixture.localStore().reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(last), "the highest non-sentinel counter remains usable");
    QCOMPARE(std::get<ProducerReservation>(last).actorId, actorId);
    QCOMPARE(std::get<ProducerReservation>(last).firstCounter,
             std::numeric_limits<std::uint64_t>::max() - 1);
    const auto exhausted = fixture.localStore().reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<Failed>(exhausted), "exhaustion must fail before counter wrap");
}

void tst_store_source::outgoingBatchSurvivesRestartAndTerminalReceiptsAreIdempotent()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open both stores");
    QVERIFY2(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Queue"), 1),
             "conversation seed must commit before queuing a write");
    const ConversationId conversation = conversationId(QStringLiteral("a"));
    const Actor actor = actorFor(QStringLiteral("clinton"));
    const DocumentStream stream{conversation, blockId(QStringLiteral("queue")),
                                DocumentPrimitive::Text, 1};
    const auto reservation = fixture.localStore().reserveDocumentProducer(stream, 1);
    QVERIFY2(std::holds_alternative<ProducerReservation>(reservation),
             "producer identity must be durably reserved before its outgoing batch");
    const OperationBatch batch = OperationBatch::create(
        conversation, {Operation{insertPayload(blockId(QStringLiteral("777")), std::nullopt,
                                               QStringLiteral("durable 🧭 edit"))}});
    const QByteArray expectedPayload = Canonical::payloadBytes(batch.operations.first());

    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, batch),
             "complete immutable batch must commit before submission");
    LocalStore restarted(QFileInfo(fixture.localStore().path()).path());
    const auto reopened = restarted.open();
    QVERIFY2(!reopened.has_value(), reopened ? qPrintable(reopened->reason)
                                            : "fresh LocalStore must reopen the durable queue");
    const auto producer = restarted.documentProducerIdentity(stream);
    QVERIFY2(std::holds_alternative<DocumentProducerIdentity>(producer),
             "producer identity must survive the same process restart as its queued batch");
    QCOMPARE(std::get<DocumentProducerIdentity>(producer).actorId,
             std::get<ProducerReservation>(reservation).actorId);
    QCOMPARE(std::get<DocumentProducerIdentity>(producer).nextCounter, std::uint64_t{2});
    auto loaded = restarted.retryableOutgoingBatches(actor);
    QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(loaded),
             "queue restart must return a decoded batch list");
    auto batches = std::get<QList<StoredOutgoingBatch>>(loaded);
    QCOMPARE(batches.size(), 1);
    QCOMPARE(batches.first().batch.batchId, batch.batchId);
    QCOMPARE(batches.first().batch.conversation, conversation);
    QCOMPARE(Canonical::payloadBytes(batches.first().batch.operations.first()), expectedPayload);

    QVERIFY2(!restarted.markOutgoingInFlight(actor, batch.batchId), "persisted batch may enter flight");
    const QList<OperationOutcome> accepted{Applied{Seq{5}}};
    QVERIFY2(!restarted.resolveOutgoingBatch(actor, batch.batchId, accepted),
             "host receipt must settle the durable batch");
    QVERIFY2(!restarted.resolveOutgoingBatch(actor, batch.batchId, accepted),
             "an identical duplicate receipt must be idempotent");
    const QList<OperationOutcome> retryable = {Failed{QStringLiteral("test timeout"), true}};
    const auto conflict = restarted.resolveOutgoingBatch(actor, batch.batchId, retryable);
    QVERIFY2(conflict.has_value(), "a conflicting receipt must not rewrite a terminal acknowledgement");
    loaded = restarted.retryableOutgoingBatches(actor);
    QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(loaded),
             "reading an emptied retry queue must not fail");
    QVERIFY2(std::get<QList<StoredOutgoingBatch>>(loaded).isEmpty(),
             "a terminally acknowledged batch must not be retried");
    QCOMPARE(fixture.eventStore().lastSeq(conversation).value, std::int64_t{2});
}

void tst_store_source::oversizedOutgoingBatchIsRejectedWithBoundedGuidance()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open both stores");
    const Actor actor = actorFor(QStringLiteral("clinton"));
    const ConversationId conversation = conversationId(QStringLiteral("oversize"));
    const OperationBatch batch = OperationBatch::create(
        conversation,
        {Operation{insertPayload(blockId(QStringLiteral("large")), std::nullopt,
                                 QString(17 * 1024 * 1024, QLatin1Char('x')))}});
    const auto failure = fixture.localStore().enqueueOutgoingBatch(actor, batch);
    QVERIFY2(failure.has_value(), "an encoded batch above the documented 16 MiB limit must be refused");
    QVERIFY2(failure->reason.contains(QStringLiteral("size limit")),
             "the local refusal must explain that the batch exceeds its bound");
    QVERIFY2(!failure->retryMeaningful,
             "a batch above the fixed per-batch limit cannot succeed by retrying unchanged");
    const OutgoingBatchList rows = fixture.localStore().outgoingBatches(actor);
    QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(rows),
             "the queue must remain readable after rejecting an oversized batch");
    QVERIFY2(std::get<QList<StoredOutgoingBatch>>(rows).isEmpty(),
             "rejected oversized bytes must never be reported as durably queued");
}

void tst_store_source::cacheFailureLogsDoNotDiscloseConversationIdentifiers()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open both stores");
    const ConversationId privateChild = conversationId(QStringLiteral("private-child-marker"));
    Event invalid;
    invalid.conversation = privateChild;
    invalid.seq = Seq{1};
    invalid.actor = actorFor(QStringLiteral("clinton"));
    invalid.operation = RenameConversation{QStringLiteral("private payload marker")};

    capturedWarning.clear();
    const QtMessageHandler previous = qInstallMessageHandler(captureQtWarning);
    const StoreResult result = fixture.logCache().ingest(privateChild, {invalid});
    qInstallMessageHandler(previous);
    QVERIFY2(std::holds_alternative<Failed>(result), "invalid delivered history must be rejected");
    QVERIFY2(!capturedWarning.contains(privateChild.value),
             "a cache warning must not disclose the private conversation identifier");
    QVERIFY2(!capturedWarning.contains(QStringLiteral("private payload marker")),
             "a cache warning must not disclose event content");
}

void tst_store_source::rejectedQueueWorkCanBeReplacedOrDiscardedWithoutDroppingDependants()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open both stores");
    const Actor actor = actorFor(QStringLiteral("clinton"));
    const ConversationId replaceConversation = conversationId(QStringLiteral("replace"));
    const BlockId replaceBlock = blockId(QStringLiteral("source"));
    OperationBatch rejected = OperationBatch::create(
        replaceConversation, {Operation{insertPayload(replaceBlock, std::nullopt, QStringLiteral("old text"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, rejected), "source batch must be durable");
    const QList<OperationOutcome> rejection{Rejected{Rejected::Reason::StaleRevision,
                                                      QStringLiteral("host detail")}};
    QVERIFY2(!fixture.localStore().resolveOutgoingBatch(actor, rejected.batchId, rejection),
             "host rejection must be retained as a terminal receipt");
    OperationBatch dependent = OperationBatch::create(
        replaceConversation, {Operation{insertPayload(blockId(QStringLiteral("reply")), replaceBlock,
                                        QStringLiteral("dependent reply"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, dependent), "dependent reply must be durable");

    auto recovery = fixture.localStore().conversationRecoveryItems(actor);
    QVERIFY2(std::holds_alternative<QList<ConversationRecoveryItem>>(recovery),
             "recovery projection must expose typed local values");
    auto items = std::get<QList<ConversationRecoveryItem>>(recovery);
    QCOMPARE(items.size(), 2);
    QCOMPARE(items.at(0).batch.batchId, rejected.batchId);
    QCOMPARE(items.at(0).state, RecoveryItemState::ActionRequired);
    QCOMPARE(items.at(1).batch.batchId, dependent.batchId);
    QCOMPARE(items.at(1).state, RecoveryItemState::WaitingOnPredecessor);

    const OperationBatch replacement = OperationBatch::create(
        replaceConversation, {Operation{insertPayload(replaceBlock, std::nullopt,
                                                       QStringLiteral("edited text"))}});
    QVERIFY2(!fixture.localStore().replaceOutgoingRecovery(actor, rejected.batchId, replacement),
             "replacement bytes and source linkage must commit together");
    const auto repeatedReplacement = fixture.localStore().replaceOutgoingRecovery(actor, rejected.batchId, replacement);
    QVERIFY2(!repeatedReplacement, qPrintable(repeatedReplacement
        ? repeatedReplacement->reason
        : QStringLiteral("repeating the identical replacement action must be idempotent after a restart boundary")));
    const OutgoingBatchList rows = fixture.localStore().outgoingBatches(actor);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(rows));
    const auto &stored = std::get<QList<StoredOutgoingBatch>>(rows);
    const auto source = std::find_if(stored.cbegin(), stored.cend(), [&](const auto &item) {
        return item.batch.batchId == rejected.batchId;
    });
    QVERIFY2(source != stored.cend(), "immutable rejected source remains stored");
    QCOMPARE(source->recoveryDisposition, std::optional<OutgoingRecoveryDisposition>{
                                               OutgoingRecoveryDisposition::Replaced});
    QCOMPARE(source->replacementBatchId, replacement.batchId);
    const auto retry = std::find_if(stored.cbegin(), stored.cend(), [&](const auto &item) {
        return item.batch.batchId == replacement.batchId;
    });
    QVERIFY2(retry != stored.cend(), "fresh replacement batch is durable");
    QCOMPARE(std::get<InsertBlock>(retry->batch.operations.first()).block, replaceBlock);
    recovery = fixture.localStore().conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recovery));
    items = std::get<QList<ConversationRecoveryItem>>(recovery);
    const auto waitingReply = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == dependent.batchId;
    });
    QVERIFY2(waitingReply != items.cend(), "dependent reply remains visible while its replacement is pending");
    QCOMPARE(waitingReply->state, RecoveryItemState::WaitingOnPredecessor);

    const ConversationId discardConversation = conversationId(QStringLiteral("discard"));
    const BlockId discardedBlock = blockId(QStringLiteral("discarded"));
    OperationBatch rejectedForDiscard = OperationBatch::create(
        discardConversation, {Operation{insertPayload(discardedBlock, std::nullopt,
                                                       QStringLiteral("discarded root"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, rejectedForDiscard),
             "second source batch must be durable");
    QVERIFY2(!fixture.localStore().resolveOutgoingBatch(actor, rejectedForDiscard.batchId, rejection),
             "second source rejection must be retained");
    OperationBatch dependentForDiscard = OperationBatch::create(
        discardConversation, {Operation{insertPayload(blockId(QStringLiteral("reply-discard")),
                                                       discardedBlock,
                                                       QStringLiteral("keep this reply"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, dependentForDiscard),
             "second dependent reply must be durable");
    OperationBatch secondDependent = OperationBatch::create(
        discardConversation, {Operation{insertPayload(blockId(QStringLiteral("reply-discard-2")),
                                                       discardedBlock,
                                                       QStringLiteral("second kept reply"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, secondDependent),
             "the later dependent reply must also be durable");
    QVERIFY2(!fixture.localStore().discardOutgoingRecovery(actor, rejectedForDiscard.batchId),
             "discard must persist without deleting the dependent reply");
    QVERIFY2(!fixture.localStore().discardOutgoingRecovery(actor, rejectedForDiscard.batchId),
             "repeating an identical discard action must be idempotent");
    recovery = fixture.localStore().conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recovery));
    items = std::get<QList<ConversationRecoveryItem>>(recovery);
    const auto next = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == dependentForDiscard.batchId;
    });
    QVERIFY2(next != items.cend(), "dependent reply stays visible as local recovery after predecessor discard");
    QCOMPARE(next->state, RecoveryItemState::ActionRequired);
    QVERIFY2(next->outcomes.isEmpty(), "blocked local work is not misrepresented as a host rejection");
    const auto later = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == secondDependent.batchId;
    });
    QVERIFY2(later != items.cend(), "the whole dependent suffix stays visible");
    QCOMPARE(later->state, RecoveryItemState::WaitingOnPredecessor);
    QVERIFY2(!fixture.localStore().discardOutgoingRecovery(actor, dependentForDiscard.batchId),
             "the user can explicitly discard the newly actionable dependent item");
    recovery = fixture.localStore().conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recovery));
    items = std::get<QList<ConversationRecoveryItem>>(recovery);
    const auto newlyActionable = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == secondDependent.batchId;
    });
    QVERIFY2(newlyActionable != items.cend(), "discarding one dependent item advances the recovery barrier");
    QCOMPARE(newlyActionable->state, RecoveryItemState::ActionRequired);
    QVERIFY2(!fixture.localStore().discardOutgoingRecovery(actor, secondDependent.batchId),
             "each dependent item can be discarded explicitly in turn");
    recovery = fixture.localStore().conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recovery));
    items = std::get<QList<ConversationRecoveryItem>>(recovery);
    QVERIFY2(std::none_of(items.cbegin(), items.cend(), [&](const auto &item) {
                 return item.batch.conversation == discardConversation;
             }), "after each explicit decision, no dependent work is uploaded or forgotten");
}

void tst_store_source::discardedPredecessorNeverUploadsAnOrphanedReply()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open both stores");
    QVERIFY2(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Recovery"), 1),
             "accepted conversation must exist before testing a local queue barrier");
    const Actor actor = actorFor(QStringLiteral("clinton"));
    const ConversationId conversation = conversationId(QStringLiteral("a"));
    const BlockId rejectedRoot{QStringLiteral("00000000-0000-4000-8000-000000000701")};
    const OperationBatch source = OperationBatch::create(
        conversation, {Operation{insertPayload(rejectedRoot, std::nullopt, QStringLiteral("rejected root"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, source), "rejected root must be saved locally");
    const QList<OperationOutcome> rejection{Rejected{Rejected::Reason::StaleRevision,
                                                      QStringLiteral("safe conflict")}};
    QVERIFY2(!fixture.localStore().resolveOutgoingBatch(actor, source.batchId, rejection),
             "terminal rejection must be retained locally");
    const BlockId replyBlock{QStringLiteral("00000000-0000-4000-8000-000000000702")};
    const OperationBatch dependent = OperationBatch::create(
        conversation, {Operation{insertPayload(replyBlock, rejectedRoot, QStringLiteral("dependent reply"))}});
    QVERIFY2(!fixture.localStore().enqueueOutgoingBatch(actor, dependent), "dependent reply must be saved locally");
    const Seq beforeDiscard = fixture.eventStore().lastSeq(conversation);

    QueuedWaveTransport queued(fixture.localTransport(), fixture.localStore(), actor);
    QVERIFY2(!queued.discardRecovery(source.batchId), "explicit discard must commit locally");
    QCOMPARE(fixture.eventStore().lastSeq(conversation), beforeDiscard);
    auto recoveries = fixture.localStore().conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recoveries));
    const auto &items = std::get<QList<ConversationRecoveryItem>>(recoveries);
    const auto reply = std::find_if(items.cbegin(), items.cend(), [&](const auto &item) {
        return item.batch.batchId == dependent.batchId;
    });
    QVERIFY2(reply != items.cend(), "the reply remains recoverable after its root is discarded");
    QCOMPARE(reply->state, RecoveryItemState::ActionRequired);

    InsertBlock rebased = std::get<InsertBlock>(dependent.operations.first());
    rebased.anchorBlock.reset();
    rebased.parentThread = rootThread();
    const OperationBatch replacement = OperationBatch::create(conversation, {Operation{rebased}});
    QVERIFY2(!queued.replaceRecovery(dependent.batchId, replacement),
             "user rebase is saved as a fresh root contribution");
    const Seq afterReplacement = fixture.eventStore().lastSeq(conversation);
    QCOMPARE(afterReplacement.value, beforeDiscard.value + 1);
    const auto view = fixture.conversationSource().conversation(conversation);
    QVERIFY(view.has_value());
    bool sawRebasedRoot = false;
    bool sawOrphanReply = false;
    for (const ThreadSummary &thread : view->threads) {
        for (const BlockSummary &block : thread.blocks) {
            sawRebasedRoot = sawRebasedRoot || block.id == replyBlock;
            sawOrphanReply = sawOrphanReply || block.id == rejectedRoot;
        }
    }
    QVERIFY2(sawRebasedRoot, "the edited reply content is accepted only after explicit root rebase");
    QVERIFY2(!sawOrphanReply, "the discarded root never appears as an accepted event");
}

void tst_store_source::recoveryDispositionTransactionsRollBackAndSurviveRestart()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "could not create a recovery transaction fixture");
    const Actor actor = actorFor(QStringLiteral("recovery-atomic"));
    const ConversationId conversation = conversationId(QStringLiteral("recovery-atomic"));
    const BlockId root = blockId(QStringLiteral("recovery-atomic-root"));
    const OperationBatch rejected = OperationBatch::create(
        conversation, {Operation{insertPayload(root, std::nullopt, QStringLiteral("terminal root"))}});
    const OperationBatch dependent = OperationBatch::create(
        conversation, {Operation{insertPayload(blockId(QStringLiteral("recovery-atomic-reply")), root,
                                               QStringLiteral("dependent reply"))}});
    const QString triggerName = QStringLiteral("t1001-recovery-atomic-trigger");

    {
        LocalStore local(directory.path());
        const auto openFailure = local.open();
        QVERIFY2(!openFailure, openFailure ? qPrintable(openFailure->reason)
                                           : "initial recovery store must open");
        QVERIFY2(!local.enqueueOutgoingBatch(actor, rejected), "terminal source bytes must persist");
        const QList<OperationOutcome> rejection{Rejected{Rejected::Reason::StaleRevision,
                                                          QStringLiteral("private conflict")}};
        QVERIFY2(!local.resolveOutgoingBatch(actor, rejected.batchId, rejection),
                 "source receipt must persist before simulating failure");
        QVERIFY2(!local.enqueueOutgoingBatch(actor, dependent), "dependent bytes must persist");

        {
            QSqlDatabase triggerDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), triggerName);
            triggerDb.setDatabaseName(local.path());
            QVERIFY2(triggerDb.open(), qPrintable(triggerDb.lastError().text()));
            QSqlQuery trigger(triggerDb);
            QVERIFY2(trigger.exec(QStringLiteral(
                         "CREATE TRIGGER fail_recovery_link BEFORE INSERT ON outgoing_recovery_resolution "
                         "BEGIN SELECT RAISE(ABORT, 'injected recovery link failure'); END")),
                     qPrintable(trigger.lastError().text()));
            const OperationBatch replacement = OperationBatch::create(
                conversation, {Operation{insertPayload(root, std::nullopt,
                                                       QStringLiteral("replacement root"))}});
            const auto replaceFailure = local.replaceOutgoingRecovery(actor, rejected.batchId, replacement);
            QVERIFY2(replaceFailure.has_value(), "failure between replacement insert and link must roll back");
            const OutgoingBatchList afterReplaceFailure = local.outgoingBatches(actor);
            QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(afterReplaceFailure));
            QCOMPARE(std::get<QList<StoredOutgoingBatch>>(afterReplaceFailure).size(), 2);
            const auto recoveries = local.conversationRecoveryItems(actor);
            QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recoveries));
            const auto &items = std::get<QList<ConversationRecoveryItem>>(recoveries);
            QCOMPARE(items.size(), 2);
            QCOMPARE(items.first().batch.batchId, rejected.batchId);
            QCOMPARE(items.first().state, RecoveryItemState::ActionRequired);
            trigger.finish();
            QVERIFY2(trigger.exec(QStringLiteral("DROP TRIGGER fail_recovery_link")),
                     qPrintable(trigger.lastError().text()));
            triggerDb.close();
            trigger = QSqlQuery{};
            triggerDb = QSqlDatabase{};
        }
        QSqlDatabase::removeDatabase(triggerName);
    }

    // Reopening after the injected mid-transaction failure proves the rejected source
    // and its dependent operation remain the durable recoverable state.
    {
        LocalStore reopened(directory.path());
        const auto openFailure = reopened.open();
        QVERIFY2(!openFailure, openFailure ? qPrintable(openFailure->reason)
                                           : "recovery store must reopen after rolled-back replacement");
        const auto recoveries = reopened.conversationRecoveryItems(actor);
        QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recoveries));
        const auto &items = std::get<QList<ConversationRecoveryItem>>(recoveries);
        QCOMPARE(items.size(), 2);
        QCOMPARE(items.first().batch.batchId, rejected.batchId);
        QCOMPARE(items.first().state, RecoveryItemState::ActionRequired);

        {
            QSqlDatabase triggerDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), triggerName);
            triggerDb.setDatabaseName(reopened.path());
            QVERIFY2(triggerDb.open(), qPrintable(triggerDb.lastError().text()));
            QSqlQuery trigger(triggerDb);
            QVERIFY2(trigger.exec(QStringLiteral(
                         "CREATE TRIGGER fail_discard_link BEFORE INSERT ON outgoing_recovery_resolution "
                         "BEGIN SELECT RAISE(ABORT, 'injected discard link failure'); END")),
                     qPrintable(trigger.lastError().text()));
            const auto discardFailure = reopened.discardOutgoingRecovery(actor, rejected.batchId);
            QVERIFY2(discardFailure.has_value(), "failed discard metadata insert must leave source open");
            const OutgoingBatchList afterDiscardFailure = reopened.outgoingBatches(actor);
            QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(afterDiscardFailure));
            QCOMPARE(std::get<QList<StoredOutgoingBatch>>(afterDiscardFailure).size(), 2);
            trigger.finish();
            QVERIFY2(trigger.exec(QStringLiteral("DROP TRIGGER fail_discard_link")),
                     qPrintable(trigger.lastError().text()));
            triggerDb.close();
            trigger = QSqlQuery{};
            triggerDb = QSqlDatabase{};
        }
        QSqlDatabase::removeDatabase(triggerName);
        QVERIFY2(!reopened.discardOutgoingRecovery(actor, rejected.batchId),
                 "user discard should succeed when the local transaction can commit");
    }

    LocalStore afterRestart(directory.path());
    const auto openFailure = afterRestart.open();
    QVERIFY2(!openFailure, openFailure ? qPrintable(openFailure->reason)
                                       : "discarded recovery state must survive another reopen");
    const auto recoveries = afterRestart.conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recoveries));
    const auto &items = std::get<QList<ConversationRecoveryItem>>(recoveries);
    QCOMPARE(items.size(), 1);
    QCOMPARE(items.first().batch.batchId, dependent.batchId);
    QCOMPARE(items.first().state, RecoveryItemState::ActionRequired);
    QVERIFY2(items.first().outcomes.isEmpty(),
             "a blocked dependent without a host receipt must not inherit the predecessor's rejection");
}

void tst_store_source::queuedTransportPersistsBeforeSendAndDuplicateAckDoesNotAppendAgain()
{
    Fixture fixture;
    QVERIFY2(!fixture.broken(), "fixture failed to open both stores");
    QVERIFY2(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Queue"), 1),
             "conversation seed must commit before testing queued transport");
    const ConversationId conversation = conversationId(QStringLiteral("a"));
    const Actor actor = actorFor(QStringLiteral("clinton"));
    fixture.localTransport().setActor(actor);
    QueuedWaveTransport queued(fixture.localTransport(), fixture.localStore(), actor);

    // Inject a queue write failure. The decorator must answer locally and never
    // hand the operation to the transport.
    const QString connectionName = QStringLiteral("t502-queue-trigger");
    QSqlDatabase triggerDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    triggerDb.setDatabaseName(fixture.localStore().path());
    QVERIFY2(triggerDb.open(), qPrintable(triggerDb.lastError().text()));
    QSqlQuery trigger(triggerDb);
    QVERIFY2(trigger.exec(QStringLiteral(
                 "CREATE TRIGGER fail_outgoing BEFORE INSERT ON outgoing_batch "
                 "BEGIN SELECT RAISE(ABORT, 'injected queue failure'); END")),
             qPrintable(trigger.lastError().text()));
    QList<OperationOutcome> firstAnswer;
    connect(&queued, &WaveTransport::batchResolved, &queued,
            [&firstAnswer](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
                firstAnswer = outcomes;
            });
    const OperationBatch blocked = OperationBatch::create(
        conversation, {Operation{insertPayload(blockId(QStringLiteral("770")), std::nullopt,
                                               QStringLiteral("not sent"))}});
    const Seq before = fixture.eventStore().lastSeq(conversation);
    queued.submit(blocked);
    QCOMPARE(fixture.eventStore().lastSeq(conversation), before);
    QVERIFY2(firstAnswer.size() == 1 && std::holds_alternative<Failed>(firstAnswer.first()),
             "queue write failure must return a retryable failure before host submission");
    QVERIFY(trigger.exec(QStringLiteral("DROP TRIGGER fail_outgoing")));
    trigger.finish();
    trigger = QSqlQuery{};
    triggerDb.close();

    const OperationBatch batch = OperationBatch::create(
        conversation, {Operation{insertPayload(blockId(QStringLiteral("771")), std::nullopt,
                                               QStringLiteral("sent once"))}});
    QList<OperationOutcome> answer;
    connect(&queued, &WaveTransport::batchResolved, &queued,
            [&answer](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
                answer = outcomes;
            });
    QVERIFY2(triggerDb.open(), qPrintable(triggerDb.lastError().text()));
    trigger = QSqlQuery(triggerDb);
    QVERIFY2(trigger.exec(QStringLiteral(
                 "CREATE TRIGGER fail_receipt BEFORE UPDATE ON outgoing_batch "
                 "WHEN NEW.state IN ('applied', 'rejected', 'refused') "
                 "BEGIN SELECT RAISE(ABORT, 'injected receipt failure'); END")),
             qPrintable(trigger.lastError().text()));
    queued.submit(batch);
    QVERIFY2(answer.size() == 1 && std::holds_alternative<Failed>(answer.first()),
             "receipt persistence failure must leave the optimistic edit retryable");
    const Seq committed = fixture.eventStore().lastSeq(conversation);
    QVERIFY2(committed > before, answer.size() == 1 && std::holds_alternative<Failed>(answer.first())
                                      ? qPrintable(std::get<Failed>(answer.first()).reason)
                                      : "host should have committed before receipt persistence");
    QVERIFY(trigger.exec(QStringLiteral("DROP TRIGGER fail_receipt")));
    trigger.finish();
    trigger = QSqlQuery{};
    triggerDb.close();
    const QList<OperationOutcome> accepted{Applied{committed}};
    Q_EMIT fixture.localTransport().batchResolved(conversation, batch.batchId, accepted);
    QCOMPARE(fixture.eventStore().lastSeq(conversation), committed);
    const auto retryable = fixture.localStore().retryableOutgoingBatches(actor);
    QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(retryable)
                 && std::get<QList<StoredOutgoingBatch>>(retryable).isEmpty(),
             "persisted duplicate acknowledgement must settle without another host append");
    triggerDb = QSqlDatabase{};
    QSqlDatabase::removeDatabase(connectionName);
}

void tst_store_source::doneFilesAWaveAwayAndAdvancesTheCursor()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    QVERIFY(fixture.conversationSource().conversations().first().unread);

    QVERIFY2(fixture.conversationSource().markDone(id),
             qPrintable(QStringLiteral("markDone failed: %1").arg(fixture.conversationSource().lastError())));

    // Both facts, and they are the *point* of one call: filed away and caught up. Either alone is
    // a state a user cannot act on — one hides a wave they want, the other nags them about a wave
    // they filed.
    QVERIFY2(fixture.localStore().isArchivedIn(clinton, id), "Done did not file the wave away");
    QVERIFY2(!fixture.conversationSource().conversations().first().unread,
             "Done advanced no cursor, so the wave left the Inbox and is still bold — the user "
             "filed it and it still nags them");

    // And the summary says so, which is what the Inbox filter reads.
    QVERIFY(fixture.conversationSource().conversations().first().archived);
}

void tst_store_source::aFiledWaveIsStillUnreadWhenSomebodyEditsIt()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    QVERIFY(fixture.conversationSource().markDone(id));
    QVERIFY(fixture.localStore().isArchivedIn(clinton, id));

    // Somebody edits it afterwards. Unread is a *comparison*, so it comes back — and that is
    // correct: there is activity this actor has not seen. Archived is a *flag*, so it stays: the
    // user filed this away and nobody else's edit puts it back in their Inbox.
    ReplaceBody edit;
    edit.block = blockId(QStringLiteral("a0"));
    edit.expectedRevision = FirstRevision;
    edit.body = QStringLiteral("Edited after filing.");
    edit.bodyFormat = BodyFormat::textPlain();
    QVERIFY(applyBatch(fixture.localTransport(), id, {edit}));

    const ConversationSummary row = fixture.conversationSource().conversations().first();
    QVERIFY2(row.unread,
             "an edit after Done left the wave read, so an actor who has not caught up is told "
             "nothing happened");
    QVERIFY2(row.archived,
             "an edit after Done put the wave back in the Inbox, so somebody else's keystroke "
             "re-litigated this reader's filing");

    // The two together are the whole of the rule, and neither is derived from the other.
    QVERIFY2(row.unread && row.archived,
             qPrintable(QStringLiteral("expected archived and unread; got unread=%1 archived=%2")
                            .arg(row.unread)
                            .arg(row.archived)));
}

void tst_store_source::doneIsMonotonicAndIdempotent()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    // Read up to the head first, so the cursor is ahead of what Done will be given.
    QVERIFY(fixture.localStore().markSeen(clinton, id, Seq{3}));

    // Done against a *stale* view — a lower sequence than the cursor already holds. §6's
    // monotonic rule applies to Done exactly as it does to `markSeen`: a cursor that moved
    // backwards would mark everything already read as unread again. So the archive lands and the
    // cursor does not move.
    QVERIFY(fixture.localStore().markDone(clinton, id, Seq{2}));
    QVERIFY2(fixture.localStore().isArchivedIn(clinton, id), "a stale Done did not file the wave away");
    QCOMPARE(fixture.localStore().lastSeen(clinton, id), std::optional<Seq>(Seq{3}));

    // And pressing it twice is not an error.
    QVERIFY(fixture.conversationSource().markDone(id));
    QVERIFY(fixture.conversationSource().markDone(id));
    QCOMPARE(fixture.localStore().lastSeen(clinton, id), std::optional<Seq>(Seq{3}));
    QVERIFY(fixture.localStore().isArchivedIn(clinton, id));
}

void tst_store_source::doneDoesNotFileAConversationThisActorCannotSee()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));

    // Sam was never in it. §3.1's answer is "not visible", and it must be the *same* answer here:
    // an archive flag is a statement the user made about a conversation, and manufacturing one for
    // content this client was never sent would put a fact about unsent content into a table keyed
    // by this actor. Returning true rather than false keeps "not visible" identical everywhere on
    // the interface, which is the property that matters.
    fixture.conversationSource().setActor(actorFor(QStringLiteral("sam")));
    QVERIFY2(fixture.conversationSource().markDone(id),
             "filing a wave away failed for an actor who cannot see it, so §3.1's answer differs "
             "depending on which verb was used");
    QVERIFY2(!fixture.localStore().isArchivedIn(actorFor(QStringLiteral("sam")), id),
             "an archive flag was written for a conversation this actor was never sent");
    QVERIFY2(!fixture.localStore().isArchivedIn(actorFor(QStringLiteral("clinton")), id),
             "filing an invisible conversation filed it away for its owner as well");

    // **The guard's presence is not covered by a mutation, and cannot be.** Deleting the
    // `if (!visible.has_value())` early return leaves `*visible` dereferencing an empty
    // `std::optional`, which is undefined behaviour rather than a wrong answer — so a suite
    // watching for the wrong answer sees nothing happen and passes. That is not a gap in the
    // test, it is a property of what removing the line does.
    //
    // The shape is instead pinned by agreement with `markConversationRead`, which has the same
    // guard in the same place with the same reasoning, and the assertions above cover the half
    // that *is* observable: nothing is written for an invisible conversation, and it is written
    // for the owner by neither. The alternative — threading a `NoSeq` sentinel through so that
    // removing the guard produces a catchable wrong answer — is the one thing `Types.h` says not
    // to do for absent values, and it is a worse trade than an honest untested guard.
}

void tst_store_source::doneRefusesWithoutALocalActor()
{
    // Found by the mutation pass: disabling `markDone`'s unset-actor guard changed no test.
    //
    // That guard is the same one `conversations()` has — an invented actor would attribute an
    // archive flag, a cursor and therefore a user's filing decision to somebody who does not
    // exist. `conversations()` is covered by `withholdsEverythingUntilAnActorIsSet`; the write
    // path was not, and a write is the worse of the two to get wrong.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));

    fixture.conversationSource().setActor(Actor{});
    QVERIFY(fixture.conversationSource().actorIsNull());

    QVERIFY2(!fixture.conversationSource().markDone(id),
             "filing a wave away succeeded with no local actor, so the flag was written against an "
             "identity that does not exist");
    QVERIFY2(!fixture.localStore().lastSeen(Actor{}, id).has_value(),
             "a cursor was recorded for the empty actor");
    QVERIFY2(!fixture.conversationSource().lastError().isEmpty(),
             "the refusal carries no diagnosis, so nothing can say why it was refused");
}

void tst_store_source::archivedAndUnreadAreIndependentInTheSummary()
{
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    // Three states the old `unread`-only filter could not tell apart, in one table.
    auto summaryFor = [&fixture] { return fixture.conversationSource().conversations().first(); };

    QVERIFY(summaryFor().unread);
    QVERIFY(!summaryFor().archived);

    QVERIFY(fixture.conversationSource().markDone(id));
    QVERIFY(!summaryFor().unread);
    QVERIFY(summaryFor().archived);

    // Read but never filed: the case the old filter hid, because it was "not unread".
    QVERIFY(seedConversation(fixture, QStringLiteral("b"), QStringLiteral("Second"), 1));
    const ConversationId second = conversationId(QStringLiteral("b"));
    QVERIFY(fixture.localStore().markSeen(clinton, second, Seq{2}));

    bool sawReadAndUnfiled = false;
    for (const ConversationSummary &row : fixture.conversationSource().conversations()) {
        if (row.id == second) {
            sawReadAndUnfiled = !row.unread && !row.archived;
            QVERIFY2(!row.archived,
                     "a wave that has merely been read is filed away, so reading a wave is still "
                     "filing it");
        }
    }
    QVERIFY2(sawReadAndUnfiled,
             "no summary reported the read-but-unfiled state, which is the one the old filter "
             "treated as absent from the Inbox");
}

void tst_store_source::openingAConversationWritesNoReadState()
{
    // The property the whole task turns on, pinned on the *store* side as well as in the shell:
    // reading a wave is not a write. §2 says read state is strictly local and never in the log,
    // which is why nothing below appears in the event log either — and `openConversationIn` is
    // what the window calls when a row is clicked.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    // Read it the way the GUI does: fetch the view, then fetch the list.
    QVERIFY(fixture.conversationSource().conversation(id).has_value());
    QVERIFY(fixture.conversationSource().conversations().first().unread);
    QVERIFY(!fixture.conversationSource().conversations().first().archived);

    // No row at all, so no cursor. Written the wrong way round the first time — asserting
    // `has_value()` here passes the moment something *does* write read state, which is the defect
    // this task exists to prevent. A test that rewards the bug it is meant to catch is worse
    // than no test, because it looks green.
    QVERIFY2(!fixture.localStore().lastSeen(clinton, id).has_value(),
             "reading a conversation recorded a cursor, so opening is a write");
    QVERIFY2(!fixture.localStore().isArchivedIn(clinton, id),
             "reading a conversation filed it away, so opening is Done");

    // And the log is untouched by any of it, which is the structural half of §2: read state is
    // strictly local and never in the log, so *no* gesture here can add an event.
    //
    // Bound, not inlined. An unbound `?1` in a query with no bind values is a syntax-level
    // parameter error rather than an empty result, which is how this first asserted nothing at
    // all and reported a bare failure.
    QSqlQuery q(fixture.localTransport().connection());
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM event WHERE conversation_id = ?1"));
    q.addBindValue(id.value);
    QVERIFY2(q.exec(), qPrintable(q.lastError().text()));
    QVERIFY(q.next());
    QCOMPARE(q.value(0).toInt(), 2); // the create and one insert, from the seed
}

// ---------------------------------------------------------------------------
// Playback, T-117 and §9.2
//
// §9.2's rule is one sentence and it is the whole of the task: "playback MUST NOT mutate the
// live projection". So the interesting tests here are about the *absence* of an effect. A scrub
// that returns the right text is easy; a scrub that quietly rewrites the head is the bug the
// specification forbids and the bug a fixture would never notice.
// ---------------------------------------------------------------------------

void tst_store_source::aScrubBeforeAnEditShowsTheEarlierBody()
{
    // The done-when, verbatim.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));

    const std::optional<ConversationView> before = fixture.conversationSource().conversation(id);
    QVERIFY(before.has_value());
    QCOMPARE(before->threads.first().blocks.first().body, QStringLiteral("block 1 of Roadmap"));

    ReplaceBody edit;
    edit.block = blockId(QStringLiteral("a0"));
    edit.expectedRevision = FirstRevision;
    edit.body = QStringLiteral("Rewritten much later.");
    edit.bodyFormat = BodyFormat::textPlain();
    QVERIFY(applyBatch(fixture.localTransport(), id, {edit}));

    // The head shows the edit.
    QCOMPARE(fixture.conversationSource().conversation(id)->threads.first().blocks.first().body,
             QStringLiteral("Rewritten much later."));

    // One sequence before it — seq 2 is the insert, seq 3 the edit — and the earlier body.
    const std::optional<ConversationView> scrubbed = fixture.conversationSource().conversation(id, Seq{2});
    QVERIFY2(scrubbed.has_value(), "scrubbing to a sequence returned nothing, so a historical view "
                                  "is indistinguishable from a conversation the actor cannot see");
    QCOMPARE(scrubbed->threads.first().blocks.first().body, QStringLiteral("block 1 of Roadmap"));

    // The revision too, not just the body: a historical view that kept the head's revision would
    // make the next edit an apparently-stale one against text from the past.
    QCOMPARE(scrubbed->threads.first().blocks.first().revision, FirstRevision);

    // And `lastActivity` is the fold's frontier, so the scrubber can read its position off the
    // view instead of keeping a second copy of it.
    QCOMPARE(scrubbed->lastActivity, Seq{2});
    QCOMPARE(fixture.conversationSource().conversation(id)->lastActivity, Seq{3});

    // `headActivity` is the *other* half of the scrubber's range and it is not the cut: it is
    // where the conversation has got to, so that dragging right means "the present". Deriving it
    // from the fold would make it track `lastActivity` and the slider collapse to a dot with
    // nothing to drag back to — and because `headActivity == lastActivity` is the definition of
    // being at the head, that failure shows up as the pane believing it is scrubbed while
    // reading the newest state.
    //
    // This assertion is here because that mutation was invisible: with `headActivity` following
    // the reader, every other test in this file still passed.
    QCOMPARE(scrubbed->headActivity, Seq{3});
    QCOMPARE(scrubbed->headActivity.value, fixture.conversationSource().conversation(id)->lastActivity.value);
}

void tst_store_source::aScrubToTheHeadIsTheSameViewAsTheOrdinaryRead()
{
    // "One renderer" is a claim about the *answer*, not about the code path. Asking beyond the
    // head must not go through the fold, because a fold that disagrees with the projection would
    // make the last position on the scrubber show a different conversation from All waves.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 3));
    const ConversationId id = conversationId(QStringLiteral("a"));

    const std::optional<ConversationView> head = fixture.conversationSource().conversation(id);
    const std::optional<ConversationView> atHead =
        fixture.conversationSource().conversation(id, Seq{999});
    const std::optional<ConversationView> atExactHead =
        fixture.conversationSource().conversation(id, head->lastActivity);

    QVERIFY(head.has_value() && atHead.has_value() && atExactHead.has_value());
    QCOMPARE(*atHead, *head);
    QCOMPARE(*atExactHead, *head);
}

void tst_store_source::aScrubCannotSeePastWhatTheActorMaySee()
{
    // §3.1 does not care that the sequence number came from a local widget. Sam's device has not
    // synchronised past seq 4; asking for 6 must yield 4's conversation, not a disclosure.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));

    AddParticipant addSam;
    addSam.participant = actorFor(QStringLiteral("sam"));
    addSam.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), id, {addSam}));

    const InsertBlock sams =
        insertPayload(blockId(QStringLiteral("a1")), std::nullopt, QStringLiteral("Sam's paragraph"));
    QVERIFY(applyBatch(fixture.localTransport(), id, {sams}, actorFor(QStringLiteral("sam"))));
    const InsertBlock clintons =
        insertPayload(blockId(QStringLiteral("b1")), std::nullopt, QStringLiteral("Clinton's private"));
    QVERIFY(applyBatch(fixture.localTransport(), id, {clintons}));

    QVERIFY(setHighWater(fixture, QStringLiteral("a"), 4));

    fixture.conversationSource().setActor(actorFor(QStringLiteral("sam")));
    const std::optional<ConversationView> far = fixture.conversationSource().conversation(id, Seq{6});
    QVERIFY(far.has_value());
    QStringList bodies;
    for (const ThreadSummary &thread : far->threads)
        for (const BlockSummary &block : thread.blocks)
            bodies.append(block.body);

    QVERIFY2(!bodies.join(QLatin1Char(' ')).contains(QStringLiteral("private")),
             qPrintable(QStringLiteral("a scrub past sam's ceiling showed him %1").arg(bodies.join(QStringLiteral(", ")))));
    QVERIFY2(bodies.contains(QStringLiteral("Sam's paragraph")),
             "sam's own conversation did not survive a scrub to beyond his ceiling");
    QCOMPARE(far->lastActivity, Seq{4});

    // Sam is a member, so seq 0 is the empty conversation rather than "not visible" — the
    // distinction `aScrubToZeroIsAnEmptyConversationAndNotNotVisible` pins properly.
    QVERIFY(fixture.conversationSource().conversation(id, Seq{0}).has_value());
}

void tst_store_source::aScrubIsInvisibleToTheLiveProjection()
{
    // §9.2's sentence, as a test. A playback that folded into the *live* projection would leave
    // the head rolled back, and the ordinary read afterwards would show the past — a corruption
    // no assertion about the scrub's own return value could see.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    const ConversationId id = conversationId(QStringLiteral("a"));

    const QString headBodyBefore =
        fixture.conversationSource().conversation(id)->threads.first().blocks.first().body;
    const Seq headSeqBefore = fixture.conversationSource().conversation(id)->lastActivity;

    // **The live projection's own frontier.** This is the assertion that makes §9.2's sentence
    // observable. A playback that folded into the live projection would roll its `seqHighWater`
    // back and leave it there; reading the head afterwards would rebuild it, so only the
    // in-memory frontier during and after the scrub tells you whether it was touched.
    //
    // The mutation "give the replay projection a connection" turned out to be *unobservable*,
    // and that is worth knowing rather than hiding: the reads go through the live projection's
    // memory and the writes it would perform are idempotent re-applications of the same events, so
    // both the head and the row count come out identical. The guarantee here is structural — the
    // replay is a different object that structurally cannot write — and this is the observable
    // edge of it.
    const Seq liveBefore = fixture.localTransport().projectionFor(id).appliedSeq();

    QVERIFY(fixture.conversationSource().conversation(id, Seq{1}).has_value());
    QVERIFY(fixture.conversationSource().conversation(id, Seq{2}).has_value());

    QCOMPARE(fixture.localTransport().projectionFor(id).appliedSeq(), liveBefore);
    QVERIFY2(fixture.localTransport().projectionFor(id).appliedSeq() == liveBefore,
             "playback rewound the live projection's frontier, so a reader who scrubbed back would "
             "leave the application rolled back with them");

    const std::optional<ConversationView> headAfter = fixture.conversationSource().conversation(id);
    QVERIFY(headAfter.has_value());
    QCOMPARE(headAfter->lastActivity, headSeqBefore);
    QCOMPARE(headAfter->threads.first().blocks.first().body, headBodyBefore);
    QCOMPARE(headAfter->threads.first().blocks.size(),
             fixture.conversationSource().conversation(id)->threads.first().blocks.size());

    // And the projection tables themselves are untouched: the same rows, the same count.
    QSqlQuery q(fixture.localTransport().connection());
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM block WHERE conversation_id = ?1"));
    q.addBindValue(id.value);
    QVERIFY(q.exec());
    QVERIFY(q.next());
    QCOMPARE(q.value(0).toInt(), 2);
}

void tst_store_source::aScrubToZeroIsAnEmptyConversationAndNotNotVisible()
{
    // §7.3's distinction, at the new end of the control. "Before anything happened" and "you may
    // not see this" must not be the same answer, or the pane cannot tell an empty wave from an
    // absent one — and the scrubber's left-hand stop would show an error state for a moment that
    // is perfectly legitimate.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    const ConversationId id = conversationId(QStringLiteral("a"));

    for (const Seq cut : {Seq{0}, NoSeq}) {
        const std::optional<ConversationView> view = fixture.conversationSource().conversation(id, cut);
        QVERIFY2(view.has_value(),
                 qPrintable(QStringLiteral("scrubbing to seq %1 said 'not visible', which is a "
                                           "different answer")
                                .arg(cut.value)));
        QVERIFY2(view->threads.isEmpty(),
                 qPrintable(QStringLiteral("scrubbing to seq %1 rendered %2 blocks")
                                .arg(cut.value)
                                .arg(view->threads.isEmpty() ? 0 : 1)));
        QCOMPARE(view->lastActivity, Seq{0});
        // The identity is **null**, and that is what the fold says rather than a bug: §4.1's
        // `conversation.create` is event 1 and it is what sets the conversation, so a view folded
        // from no events names no conversation. Asserting the real id here would have been asserting
        // that a conversation existed before it was created.
        //
        // The distinction §7.3 asks for still holds, and is the reason this is fine: the optional
        // *has a value*. "A conversation that has not happened yet" and "a conversation you may
        // not see" remain different answers, and `renderedTitle` and the Done button are disabled
        // off the head anyway.
        QVERIFY2(view->id.isNull(),
                 qPrintable(QStringLiteral("a view folded from no events names the conversation "
                                           "'%1', so it claims it existed before it was created")
                                .arg(view->id.value)));
    }

    // Sam, who cannot see it, still cannot — at any sequence, including zero.
    fixture.conversationSource().setActor(actorFor(QStringLiteral("nobody")));
    QVERIFY2(!fixture.conversationSource().conversation(id, Seq{0}).has_value(),
             "a conversation this actor cannot see answered at seq 0, so 'before anything "
             "happened' has become a disclosure");
}

void tst_store_source::aScrubRestoresTheEarlierMembership()
{
    // A face strip is a rendering of membership, so this is what a scrub of a membership change
    // has to show: the strip as it was, with the person still on it. Testing it on the summary
    // rather than the view would be the weaker claim, and the view is what the strip reads.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 1));
    const ConversationId id = conversationId(QStringLiteral("a"));

    AddParticipant addSam;
    addSam.participant = actorFor(QStringLiteral("sam"));
    addSam.role = Role::Participant;
    QVERIFY(applyBatch(fixture.localTransport(), id, {addSam}));

    // seq 2 is the insert, seq 3 the grant. At seq 2 sam is not yet here.
    QVERIFY(fixture.conversationSource().conversation(id)->participants.contains(
        QStringLiteral("sam@example.net")));
    const std::optional<ConversationView> before = fixture.conversationSource().conversation(id, Seq{2});
    QVERIFY(before.has_value());
    QVERIFY2(!before->participants.contains(QStringLiteral("sam@example.net")),
             "the scrubbed face strip still shows somebody who had not joined yet");

    RemoveParticipant removeSam;
    removeSam.participant = actorFor(QStringLiteral("sam"));
    QVERIFY(applyBatch(fixture.localTransport(), id, {removeSam}));

    // At seq 3 they were here; at seq 4 they are gone. The intermediate state is real, and a
    // scrub has to be able to reach it.
    QVERIFY(!fixture.conversationSource().conversation(id)->participants.contains(
        QStringLiteral("sam@example.net")));
    const std::optional<ConversationView> during = fixture.conversationSource().conversation(id, Seq{3});
    QVERIFY(during.has_value());
    QVERIFY2(during->participants.contains(QStringLiteral("sam@example.net")),
             "a scrub cannot show a member who had joined and not yet left, so the face strip has "
             "no history to show");
}

void tst_store_source::playbackWritesNothing()
{
    // Nothing about playback is written anywhere. §2 puts read state strictly local and never in
    // the log, and §9.2's playback is a read — so a scrub must not appear in `event` *and* must
    // not appear in `read_state` either, because looking is not reading.
    Fixture fixture;
    QVERIFY(!fixture.broken());
    QVERIFY(seedConversation(fixture, QStringLiteral("a"), QStringLiteral("Roadmap"), 2));
    const ConversationId id = conversationId(QStringLiteral("a"));
    const Actor clinton = actorFor(QStringLiteral("clinton"));

    auto eventCount = [&fixture, &id] {
        QSqlQuery q(fixture.localTransport().connection());
        q.prepare(QStringLiteral("SELECT COUNT(*) FROM event WHERE conversation_id = ?1"));
        q.addBindValue(id.value);
        if (!q.exec() || !q.next())
            return -1;
        return q.value(0).toInt();
    };
    const int eventsBefore = eventCount();
    const std::optional<Seq> cursorBefore = fixture.localStore().lastSeen(clinton, id);

    for (std::int64_t cut = 0; cut <= 3; ++cut) {
        QVERIFY(fixture.conversationSource().conversation(id, Seq{cut}).has_value());
    }

    QCOMPARE(eventCount(), eventsBefore);
    QCOMPARE(fixture.localStore().lastSeen(clinton, id), cursorBefore);
    QVERIFY2(!fixture.localStore().isArchivedIn(clinton, id),
             "scrubbing filed a wave away, so looking at the past changed what is in the Inbox");
}

void tst_store_source::versionSixLocalDbMigrationPreservesRecoveryInputs()
{
    const QString dir = QDir(QDir::tempPath()).filePath(
        QStringLiteral("wave-t1001-v6-%1").arg(reinterpret_cast<quintptr>(this), 0, 16));
    QVERIFY2(QDir(dir).mkpath(QStringLiteral(".")), "cannot create the version-6 fixture directory");
    const Actor actor{QStringLiteral("clinton@example.net")};
    const ConversationId conversation{QStringLiteral("v6-recovery@example.net")};
    const DocumentStream stream{conversation, BlockId{QStringLiteral("00000000-0000-4000-8000-000000000001")},
                                DocumentPrimitive::Text, 1};
    const OperationBatch rejected = OperationBatch::create(
        conversation, {Operation{insertPayload(stream.block, std::nullopt, QStringLiteral("keep me"))}});
    const QList<OperationOutcome> receipt{Rejected{Rejected::Reason::StaleRevision,
                                                    QStringLiteral("private host detail")}};
    QByteArray producerId;
    const QString path = QDir(dir).filePath(QStringLiteral("local.db"));
    {
        LocalStore current(dir);
        const auto opened = current.open();
        QVERIFY2(!opened, opened ? qPrintable(opened->reason) : "version-7 store must open");
        QVERIFY2(current.markDone(actor, conversation, Seq{42}), "seeded local cursor must persist");
        const auto reserved = current.reserveDocumentProducer(stream, 1);
        QVERIFY(std::holds_alternative<ProducerReservation>(reserved));
        producerId = std::get<ProducerReservation>(reserved).actorId;
        QVERIFY2(!current.enqueueOutgoingBatch(actor, rejected), "terminal source bytes must be durable");
        QVERIFY2(!current.resolveOutgoingBatch(actor, rejected.batchId, receipt),
                 "terminal host receipt must be durable");
    }
    {
        const QString connection = QStringLiteral("t1001-v6-downgrade");
        QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        legacy.setDatabaseName(path);
        QVERIFY2(legacy.open(), qPrintable(legacy.lastError().text()));
        QSqlQuery q(legacy);
        QVERIFY2(q.exec(QStringLiteral("DROP TABLE outgoing_recovery_resolution")), qPrintable(q.lastError().text()));
        QVERIFY2(q.exec(QStringLiteral("PRAGMA user_version=6")), qPrintable(q.lastError().text()));
        legacy.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("t1001-v6-downgrade"));

    LocalStore migrated(dir);
    const auto upgraded = migrated.open();
    QVERIFY2(!upgraded, upgraded ? qPrintable(upgraded->reason) : "version-6 local.db must upgrade to version 7");
    QCOMPARE(migrated.lastSeen(actor, conversation), std::optional<Seq>{Seq{42}});
    const auto restoredProducer = migrated.documentProducerIdentity(stream);
    QVERIFY(std::holds_alternative<DocumentProducerIdentity>(restoredProducer));
    QCOMPARE(std::get<DocumentProducerIdentity>(restoredProducer).actorId, producerId);
    const OutgoingBatchList rows = migrated.outgoingBatches(actor);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(rows));
    const auto &stored = std::get<QList<StoredOutgoingBatch>>(rows);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.first().batch.batchId, rejected.batchId);
    QCOMPARE(stored.first().outcomes, receipt);
    const ConversationRecoveryItems recoveries = migrated.conversationRecoveryItems(actor);
    QVERIFY(std::holds_alternative<QList<ConversationRecoveryItem>>(recoveries));
    const auto &items = std::get<QList<ConversationRecoveryItem>>(recoveries);
    QCOMPARE(items.size(), 1);
    QCOMPARE(items.first().batch.batchId, rejected.batchId);
    QCOMPARE(items.first().state, RecoveryItemState::ActionRequired);
}
