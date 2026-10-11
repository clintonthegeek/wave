// SPDX-License-Identifier: GPL-3.0-or-later

#include "wave/Canonical.h"
#include "wave/EventStore.h"

#include <collabtext/ActorId.h>
#include <collabtext/CrdtEngine.h>
#include <collabtext/Serialization.h>

#include <QByteArray>
#include <QTest>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace {

using namespace Wave;
using namespace CollabText;

class ProjectionAllocator final : public Crdt::IdentityAllocator
{
public:
    explicit ProjectionAllocator(ActorId actor)
        : m_actor(std::move(actor))
    {
    }

    Result<std::uint64_t> reserve_run(std::uint64_t count) override
    {
        if (count == 0 || count > UINT64_MAX - m_next) {
            return Error(ErrorCode::counter_exhausted, "projection counter exhausted");
        }
        const auto first = m_next;
        m_next += count;
        return first;
    }

    void observe(std::uint64_t counter) override
    {
        if (counter >= m_next && counter != UINT64_MAX) {
            m_next = counter + 1;
        }
    }

    std::uint64_t peek() const noexcept override { return m_next; }
    const ActorId &actor() const noexcept override { return m_actor; }

private:
    ActorId m_actor;
    std::uint64_t m_next = 1;
};

const PositionScope streamScope{
    "00000000000000000000000000000001@example.test",
    "00000000-0000-4000-8000-000000000001",
    Primitive::text,
    1,
};

ActorId actorForEvent(const EventId &eventId)
{
    const QByteArray bytes = QByteArray::fromHex(eventId.value.toLatin1());
    std::array<std::uint8_t, ActorId::kBytes> actorBytes{};
    std::transform(bytes.cbegin(), bytes.cend(), actorBytes.begin(), [](char value) {
        return static_cast<std::uint8_t>(static_cast<unsigned char>(value));
    });
    return ActorId::from_bytes(actorBytes);
}

std::unique_ptr<CrdtEngine> makeEngine(const ActorId &actor)
{
    auto allocator = std::make_shared<ProjectionAllocator>(actor);
    auto result = CrdtEngine::create(allocator, streamScope);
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
    void canonicalEventIdsDriveDeterministicLegacyProjection()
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
        QVERIFY2(createId != replaceId, "different canonical events must derive distinct fixture actors");

        const ActorId createActor = actorForEvent(createId);
        const ActorId replaceActor = actorForEvent(replaceId);
        QVERIFY2(createActor.valid(), "block.insert event ID must derive a valid projection actor");
        QVERIFY2(replaceActor.valid(), "block.replace_body event ID must derive a valid projection actor");

        auto createA = makeEngine(createActor);
        auto createB = makeEngine(createActor);
        QVERIFY2(createA && createB, "both independent create-event projectors must initialize");

        const auto insertA = createA->try_insert(0, "legacy body");
        const auto insertB = createB->try_insert(0, "legacy body");
        QVERIFY2(insertA.ok() && insertB.ok(), "both projectors must translate the legacy insert body");
        const auto insertBytesA = Crdt::encode_operation(insertA.value());
        const auto insertBytesB = Crdt::encode_operation(insertB.value());
        QVERIFY2(insertBytesA.ok() && insertBytesB.ok(), "legacy insert transitions must encode");
        QCOMPARE(insertBytesA.value(), insertBytesB.value());
        QCOMPARE(Canonical::eventId(create), createId);

        auto replaceA = makeEngine(replaceActor);
        auto replaceB = makeEngine(replaceActor);
        QVERIFY2(replaceA && replaceB, "both independent replacement projectors must initialize");
        for (auto *engine : {replaceA.get(), replaceB.get()}) {
            const auto applied = engine->apply_remote(insertA.value());
            QCOMPARE(applied.kind(), ApplyOutcomeKind::applied);
        }

        const auto bodyA = replaceA->try_replace(0, replaceA->length(), "replacement body");
        const auto bodyB = replaceB->try_replace(0, replaceB->length(), "replacement body");
        QVERIFY2(bodyA.ok() && bodyB.ok(), "both projectors must translate the legacy replacement body");
        const auto replaceBytesA = Crdt::encode_operation(bodyA.value());
        const auto replaceBytesB = Crdt::encode_operation(bodyB.value());
        QVERIFY2(replaceBytesA.ok() && replaceBytesB.ok(), "legacy replacement transitions must encode");
        QCOMPARE(replaceBytesA.value(), replaceBytesB.value());
        QCOMPARE(Canonical::eventId(replace), replaceId);

        auto readerA = makeEngine(actorForEvent(EventId{QString(32, QLatin1Char('a'))}));
        auto readerB = makeEngine(actorForEvent(EventId{QString(32, QLatin1Char('b'))}));
        QVERIFY2(readerA && readerB, "fresh replay engines must initialize");
        for (auto *engine : {readerA.get(), readerB.get()}) {
            QCOMPARE(engine->apply_remote(insertA.value()).kind(), ApplyOutcomeKind::applied);
            QCOMPARE(engine->apply_remote(bodyA.value()).kind(), ApplyOutcomeKind::applied);
        }
        QCOMPARE(readerA->text(), std::string("replacement body"));
        QCOMPARE(readerB->text(), std::string("replacement body"));
        QCOMPARE(readerA->text(), readerB->text());
    }
};

QTEST_GUILESS_MAIN(CollabTextAdoptionTest)
#include "tst_collabtext_adoption.moc"
