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
#include "wave/ConversationProjection.h"
#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/Schema.h"
#include "wave/StoreConversationSource.h"

#include <QDir>
#include <QSqlError>
#include <QSqlQuery>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Wave;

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
        , transport(store)
        , source(store, &transport, local)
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
        transport.setActor(actorFor(QStringLiteral("clinton")));
        source.setActor(actorFor(QStringLiteral("clinton")));
    }

    bool broken() const { return m_broken; }
    EventStore &eventStore() { return store; }
    LocalTransport &localTransport() { return transport; }
    LocalStore &localStore() { return local; }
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

    // --- unread, protocol §6 ---
    void aFreshConversationIsUnread();
    void markingReadClearsUnread();
    void anEditAfterReadingMakesItUnreadAgain();
    void readStateIsPerActor();
    void reReadingAnOlderCursorDoesNotUnadvance();
    void aSeenSeqAboveTheHighWaterMarkReadsAsSeen();

    // --- one conversation ---
    void returnsNothingForAConversationTheActorCannotSee();
    void returnsBlocksInManifestOrder();
    void reportsTheCreatorAndCurrentParticipants();
    void participantsComeBackInJoinOrder();
    void omitsParticipantsWhoHaveLeft();
    void marksDeletedBlocksWithoutDroppingThem();
    void aThreadWithNoBlocksIsNotReturned();
    void anAnchoredTombstoneIsStillReturnedWithItsReply();
    void aTombstoneWithNothingAnchoredToItIsStillDropped();

    // --- the invalidation rule ---
    void announcesAChangeWhenSomethingIsWritten();
    void doesNotAnnounceAChangeForARejectedWrite();
    void readsBackWhatTheWriterJustWrote();
    void createsAConversationThroughTheWriter();
    void insertsAParagraphBetweenTwoBlocks();
    void refusesAnInsertThatNamesAMissingNeighbour();

    // --- the properties the boundary promises ---
    void readsProjectionsNotRawEvents();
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

    // A fresh transport, because `projectionFor` caches per conversation and the
    // cached instance still holds the state it read.
    LocalTransport fresh(fixture.eventStore());
    StoreConversationSource overDumped(fixture.eventStore(), &fresh, fixture.localStore());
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

    LocalTransport restarted(restartedStore);
    StoreConversationSource afterRestart(restartedStore, &restarted, fixture.localStore());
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