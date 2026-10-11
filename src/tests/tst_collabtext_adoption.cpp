// SPDX-License-Identifier: GPL-3.0-or-later

#include "wave/Canonical.h"
#include "wave/EventStore.h"
#include "wave/collabtext/LegacyBodyTranslator.h"

#include <collabtext/CrdtEngine.h>
#include <collabtext/Projection.h>
#include <collabtext/Serialization.h>

#include <QTest>
#include <QTemporaryDir>

#include <cstdint>
#include <memory>
#include <string>

namespace {

using namespace Wave;
using namespace CollabText;

const PositionScope streamScope{
    "00000000000000000000000000000001@example.test",
    "00000000-0000-4000-8000-000000000001",
    Primitive::text,
    1,
};

std::unique_ptr<CrdtEngine> makeProjectionEngine()
{
    auto allocator = CollabText::ProjectionAllocator::create(streamScope, "wave/legacy-body", 1);
    if (!allocator.ok()) {
        return {};
    }
    auto result = CrdtEngine::create(allocator.value(), streamScope);
    if (!result.ok()) {
        return {};
    }
    return std::move(result.value());
}

Event createEvent()
{
    Event event;
    event.conversation = ConversationId{"00000000000000000000000000000001@example.test"};
    event.seq = Seq{1};
    event.actor = Actor{"ada@example.test"};
    event.occurredAt = 100;
    event.recordedAt = 101;

    InsertBlock insert;
    insert.block = BlockId{"00000000-0000-4000-8000-000000000001"};
    insert.parentThread = ThreadId{"root"};
    insert.positionIntent = InsertIntent::end();
    insert.body = QStringLiteral("legacy body");
    event.operation = std::move(insert);
    return event;
}

Event replacementEvent()
{
    Event event;
    event.conversation = ConversationId{"00000000000000000000000000000001@example.test"};
    event.seq = Seq{2};
    event.actor = Actor{"ada@example.test"};
    event.occurredAt = 200;
    event.recordedAt = 201;

    event.operation = ReplaceBody{
        BlockId{"00000000-0000-4000-8000-000000000001"},
        Revision{1},
        QStringLiteral("replacement body"),
        BodyFormat::textPlain(),
    };
    return event;
}

Event conversationEvent()
{
    Event event;
    event.conversation = ConversationId{"00000000000000000000000000000001@example.test"};
    event.actor = Actor{"ada@example.test"};
    event.occurredAt = 50;
    event.recordedAt = 51;
    event.operation = CreateConversation{
        event.conversation, Host{"example.test"}, QStringLiteral("Legacy projection fixture"), std::nullopt};
    return event;
}

} // namespace

class CollabTextAdoptionTest final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stableProjectionAllocatorReplaysLegacyEventPrefix()
    {
        QTemporaryDir directory;
        QVERIFY2(directory.isValid(), "temporary event-log directory must be available");
        const QString storePath = directory.filePath(QStringLiteral("legacy-log.db"));
        QList<Event> events;
        {
            EventStore store(storePath);
            const auto openFailure = store.open();
            QVERIFY2(!openFailure.has_value(), openFailure ? qPrintable(openFailure->reason)
                                                           : "event store must open");

            const Event create = createEvent();
            QVERIFY2(std::holds_alternative<Applied>(store.append(conversationEvent())),
                     "fixture conversation must exist before its legacy events");
            QVERIFY2(std::holds_alternative<Applied>(store.append(create)),
                     "legacy block.insert must be appended to the canonical event log");
            QVERIFY2(std::holds_alternative<Applied>(store.append(replacementEvent())),
                     "legacy block.replace_body must be appended to the canonical event log");
            events = store.eventsAfter(create.conversation, NoSeq);
        }
        QCOMPARE(events.size(), 3);
        Event create = events.at(1);
        Event replace = events.at(2);
        const EventId createId = create.id;
        const EventId replaceId = replace.id;

        EventStore reopenedStore(storePath);
        const auto reopenFailure = reopenedStore.open();
        QVERIFY2(!reopenFailure.has_value(), reopenFailure ? qPrintable(reopenFailure->reason)
                                                           : "event store must reopen after restart");
        const QList<Event> replayedEvents = reopenedStore.eventsAfter(create.conversation, NoSeq);
        QCOMPARE(replayedEvents.size(), events.size());
        for (qsizetype index = 0; index < events.size(); ++index) {
            QCOMPARE(replayedEvents.at(index).id, events.at(index).id);
            QCOMPARE(replayedEvents.at(index).historyHash, events.at(index).historyHash);
        }

        QVERIFY2(!createId.isNull(), "canonical block.insert event ID must be available");
        QVERIFY2(!replaceId.isNull(), "canonical block.replace_body event ID must be available");
        QVERIFY2(createId != replaceId, "distinct canonical transitions must retain distinct event identities");

        const BlockId streamBlock = std::get<InsertBlock>(create.operation).block;
        Wave::CollabTextAdapter::LegacyBodyTranslator translatorA(create.conversation, streamBlock, 1);
        Wave::CollabTextAdapter::LegacyBodyTranslator translatorB(create.conversation, streamBlock, 1);
        QVERIFY2(translatorA.isValid(), qPrintable(translatorA.error()));
        QVERIFY2(translatorB.isValid(), qPrintable(translatorB.error()));
        QList<QByteArray> translatedA;
        QList<QByteArray> translatedB;
        for (const Event &event : replayedEvents) {
            QByteArray bytesA;
            QByteArray bytesB;
            QVERIFY2(translatorA.apply(event, bytesA), qPrintable(translatorA.error()));
            QVERIFY2(translatorB.apply(event, bytesB), qPrintable(translatorB.error()));
            if (!bytesA.isEmpty()) translatedA.append(bytesA);
            if (!bytesB.isEmpty()) translatedB.append(bytesB);
        }
        QCOMPARE(translatedA.size(), 2);
        QCOMPARE(translatedB, translatedA);
        QVERIFY2(translatedA.at(0).startsWith(QByteArrayLiteral("CTBO0002:")),
                 "legacy block.insert must use the retained CTBO/0002 reader format");
        QVERIFY2(translatedA.at(1).startsWith(QByteArrayLiteral("CTBO0002:")),
                 "legacy block.replace_body must use the retained CTBO/0002 reader format");
        QCOMPARE(Canonical::eventId(create), createId);
        QCOMPARE(Canonical::eventId(replace), replaceId);

        const auto insertOperation = Crdt::decode_operation(translatedA.at(0).toStdString());
        const auto replaceOperation = Crdt::decode_operation(translatedA.at(1).toStdString());
        QVERIFY2(insertOperation.ok() && replaceOperation.ok(),
                 "translated operations must pass the installed retained reader");
        auto readerA = makeProjectionEngine();
        auto readerB = makeProjectionEngine();
        QVERIFY2(readerA && readerB, "fresh replay engines must initialize");
        for (auto *engine : {readerA.get(), readerB.get()}) {
            QCOMPARE(engine->apply_remote(insertOperation.value()).kind(), ApplyOutcomeKind::applied);
            QCOMPARE(engine->apply_remote(replaceOperation.value()).kind(), ApplyOutcomeKind::applied);
        }
        QCOMPARE(readerA->text(), std::string("replacement body"));
        QCOMPARE(readerB->text(), std::string("replacement body"));
        QCOMPARE(readerA->text(), readerB->text());
    }
};

QTEST_GUILESS_MAIN(CollabTextAdoptionTest)
#include "tst_collabtext_adoption.moc"
