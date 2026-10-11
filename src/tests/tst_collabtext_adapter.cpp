// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/LegacyBodyTranslator.h"
#include "wave/collabtext/DurableIdentityAllocator.h"

#include "wave/LocalStore.h"

#include <collabtext/CrdtEngine.h>

#include <QTest>
#include <QTemporaryDir>

using namespace Wave;
using namespace Wave::CollabTextAdapter;

namespace
{
const ConversationId Conversation{QStringLiteral("00000000000000000000000000000001@example.test")};
const BlockId Block{QStringLiteral("00000000-0000-4000-8000-000000000001")};
const Actor Alice{QStringLiteral("alice@example.test")};

std::shared_ptr<DurableIdentityAllocator> makeDurableAllocator(LocalStore &store,
                                                               const DocumentStream &stream,
                                                               QString &error)
{
    const auto identity = store.documentProducerIdentity(stream);
    if (const auto *failure = std::get_if<Failed>(&identity)) {
        error = failure->reason;
        return {};
    }
    const DocumentProducerIdentity state = std::get<DocumentProducerIdentity>(identity);
    const auto reserve = [&store, stream](std::uint64_t count) -> DurableReserveResult {
        const auto reservation = store.reserveDocumentProducer(stream, count);
        if (const auto *failure = std::get_if<Failed>(&reservation))
            return DurableAllocatorFailure{failure->reason};
        const ProducerReservation &range = std::get<ProducerReservation>(reservation);
        return DurableCounterRange{range.actorId, range.firstCounter, range.count};
    };
    const auto observe = [&store, stream, actorId = state.actorId](std::uint64_t counter)
        -> std::optional<QString> {
        const auto failure = store.observeDocumentProducerCounter(stream, actorId, counter);
        if (failure.has_value())
            return failure->reason;
        return std::nullopt;
    };
    return DurableIdentityAllocator::create(state.actorId, state.nextCounter, reserve, observe, error);
}

Event insertEvent()
{
    Event event;
    event.conversation = Conversation;
    event.seq = Seq{1};
    event.actor = Alice;
    InsertBlock insert;
    insert.block = Block;
    insert.parentThread = ThreadId{QStringLiteral("root")};
    insert.positionIntent = InsertIntent::end();
    insert.body = QStringLiteral("café 😀");
    event.operation = insert;
    return event;
}

Event replaceEvent()
{
    Event event;
    event.conversation = Conversation;
    event.seq = Seq{2};
    event.actor = Alice;
    event.operation = ReplaceBody{Block, Revision{1}, QStringLiteral("new body"), BodyFormat::textPlain()};
    return event;
}

Event emptyInsertEvent()
{
    Event event = insertEvent();
    std::get<InsertBlock>(event.operation).body.clear();
    return event;
}
} // namespace

class CollabTextAdapterTest final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void translatesTheCompleteLegacyPrefixDeterministically()
    {
        LegacyBodyTranslator first(Conversation, Block, 1);
        LegacyBodyTranslator second(Conversation, Block, 1);
        QVERIFY2(first.isValid(), qPrintable(first.error()));
        QVERIFY2(second.isValid(), qPrintable(second.error()));

        QByteArray firstInsert;
        QByteArray secondInsert;
        QVERIFY2(first.apply(insertEvent(), firstInsert), qPrintable(first.error()));
        QVERIFY2(second.apply(insertEvent(), secondInsert), qPrintable(second.error()));
        QVERIFY2(firstInsert.startsWith(QByteArrayLiteral("CTBO0002:")),
                 "legacy text writer must use the retained CTBO/0002 format");
        QCOMPARE(firstInsert, secondInsert);

        QByteArray firstReplace;
        QByteArray secondReplace;
        QVERIFY2(first.apply(replaceEvent(), firstReplace), qPrintable(first.error()));
        QVERIFY2(second.apply(replaceEvent(), secondReplace), qPrintable(second.error()));
        QVERIFY2(firstReplace.startsWith(QByteArrayLiteral("CTBO0002:")),
                 "legacy replacement writer must use the retained CTBO/0002 format");
        QCOMPARE(firstReplace, secondReplace);
        QCOMPARE(first.plainText(), QStringLiteral("new body"));
        QCOMPARE(second.plainText(), first.plainText());
    }

    void rejectsReplacementBeforeInsert()
    {
        LegacyBodyTranslator translator(Conversation, Block, 1);
        QByteArray encoded;
        QVERIFY2(!translator.apply(replaceEvent(), encoded),
                 "a whole-body replacement cannot be translated without its preceding insert");
        QVERIFY2(!translator.error().isEmpty(), "invalid legacy order must explain the refusal");
        QVERIFY2(encoded.isEmpty(), "a refused translation must not publish operation bytes");
    }

    void emptyAndUnchangedBodiesNeedNoCrdtOperation()
    {
        LegacyBodyTranslator translator(Conversation, Block, 1);
        QByteArray encoded;
        QVERIFY2(translator.apply(emptyInsertEvent(), encoded), qPrintable(translator.error()));
        QVERIFY2(encoded.isEmpty(), "an empty legacy insert does not create text identities");
        QVERIFY2(translator.apply(replaceEvent(), encoded), qPrintable(translator.error()));
        QVERIFY2(!encoded.isEmpty(), "a later nonempty replacement must produce a checked operation");
        QCOMPARE(translator.plainText(), QStringLiteral("new body"));

        Event unchanged = replaceEvent();
        std::get<ReplaceBody>(unchanged.operation).body = QStringLiteral("new body");
        QVERIFY2(translator.apply(unchanged, encoded), qPrintable(translator.error()));
        QVERIFY2(encoded.isEmpty(), "an unchanged legacy snapshot must not make a no-op CRDT operation");
    }

    void durableEngineWriterKeepsActorAndCountersAcrossRestart()
    {
        QTemporaryDir directory;
        QVERIFY2(directory.isValid(), "temporary local database directory must be available");
        const DocumentStream stream{Conversation, Block, DocumentPrimitive::Text, 1};
        const CollabText::PositionScope scope{Conversation.value.toStdString(),
                                              Block.value.toStdString(),
                                              CollabText::Primitive::text,
                                              1};
        QByteArray actorId;
        std::uint64_t firstNext = 0;
        CollabText::Crdt::Operation firstOperation;
        {
            LocalStore local(directory.path());
            const auto openFailure = local.open();
            QVERIFY2(!openFailure.has_value(), openFailure ? qPrintable(openFailure->reason)
                                                           : "local producer store must open");
            QString error;
            auto allocator = makeDurableAllocator(local, stream, error);
            QVERIFY2(allocator != nullptr, qPrintable(error));
            actorId = QByteArray(reinterpret_cast<const char *>(allocator->actor().bytes().data()),
                                 static_cast<qsizetype>(allocator->actor().bytes().size()));
            auto engine = CollabText::CrdtEngine::create(allocator, scope);
            QVERIFY2(engine.ok(), "Core engine must accept the Wave durable allocator");
            auto inserted = engine.value()->try_insert(0, "first");
            QVERIFY2(inserted.ok(), "Core must persist a producer range before emitting a local operation");
            firstOperation = inserted.value();
            QCOMPARE(CollabText::Crdt::op_identity(firstOperation).actor, allocator->actor());
            QCOMPARE(engine.value()->text(), std::string("first"));
            firstNext = allocator->peek();
            QVERIFY2(firstNext > CollabText::Crdt::op_identity(firstOperation).counter,
                     "reserved range must advance past every identity in the operation");
        }

        {
            LocalStore reopened(directory.path());
            const auto openFailure = reopened.open();
            QVERIFY2(!openFailure.has_value(), openFailure ? qPrintable(openFailure->reason)
                                                           : "local producer store must reopen");
            QString error;
            auto allocator = makeDurableAllocator(reopened, stream, error);
            QVERIFY2(allocator != nullptr, qPrintable(error));
            const QByteArray reopenedActor(reinterpret_cast<const char *>(allocator->actor().bytes().data()),
                                           static_cast<qsizetype>(allocator->actor().bytes().size()));
            QCOMPARE(reopenedActor, actorId);
            QCOMPARE(allocator->peek(), firstNext);

            auto engine = CollabText::CrdtEngine::create(allocator, scope);
            QVERIFY2(engine.ok(), "fresh Core engine must open with the persisted stream allocator");
            QCOMPARE(engine.value()->apply_remote(firstOperation).kind(), CollabText::ApplyOutcomeKind::applied);
            auto appended = engine.value()->try_insert(engine.value()->length(), "!");
            QVERIFY2(appended.ok(), "replayed writer must continue from its durable counter frontier");
            QCOMPARE(CollabText::Crdt::op_identity(appended.value()).actor, allocator->actor());
            QVERIFY2(CollabText::Crdt::op_identity(appended.value()).counter >= firstNext,
                     "restart must never reuse an identity from the earlier operation");
            QCOMPARE(engine.value()->text(), std::string("first!"));
        }
    }

    void independentAllocatorsUseDatabaseRanges()
    {
        QTemporaryDir directory;
        QVERIFY2(directory.isValid(), "temporary local database directory must be available");
        LocalStore local(directory.path());
        const auto openFailure = local.open();
        QVERIFY2(!openFailure.has_value(), openFailure ? qPrintable(openFailure->reason)
                                                       : "local producer store must open");
        const DocumentStream stream{Conversation, Block, DocumentPrimitive::Text, 1};
        QString firstError;
        QString secondError;
        auto first = makeDurableAllocator(local, stream, firstError);
        auto second = makeDurableAllocator(local, stream, secondError);
        QVERIFY2(first != nullptr, qPrintable(firstError));
        QVERIFY2(second != nullptr, qPrintable(secondError));

        const auto firstRange = first->reserve_run(3);
        QVERIFY2(firstRange.ok(), "first adapter allocator must reserve its durable range");
        QCOMPARE(firstRange.value(), std::uint64_t{1});
        const auto secondRange = second->reserve_run(3);
        QVERIFY2(secondRange.ok(), qPrintable(second->lastError()));
        QCOMPARE(secondRange.value(), std::uint64_t{4});
        QCOMPARE(first->actor(), second->actor());
    }
};

QTEST_GUILESS_MAIN(CollabTextAdapterTest)
#include "tst_collabtext_adapter.moc"
