// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"
#include "wave/LogCache.h"
#include "wave/LocalStore.h"
#include "wave/StoreConversationSource.h"

#include <collabtext/Anchor.h>
#include <collabtext/Projection.h>

#include <QTemporaryDir>
#include <QtTest>

using namespace Wave;
using namespace Wave::CollabTextAdapter;

namespace
{

const ConversationId kConversation{QStringLiteral("a1b2c3d4e5f60718293a4b5c6d7e8f90@example.net")};
const BlockId kBlock{QStringLiteral("9f3ab1c2-0000-4000-8000-000000000001")};

WriterIdentityFactory testWriter()
{
    return [](const ConversationId &conversation, const BlockId &block, std::uint64_t epoch) {
        CollabText::PositionScope scope{conversation.value.toStdString(),
                                        block.value.toStdString(),
                                        CollabText::Primitive::text,
                                        epoch};
        auto allocator = CollabText::ProjectionAllocator::create(scope, "wave/test-writer", 1);
        return allocator.ok() ? std::static_pointer_cast<CollabText::Crdt::IdentityAllocator>(allocator.value())
                              : CollabText::Crdt::SharedIdentityAllocator{};
    };
}

} // namespace

class TestCollabTextDocument : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void optimisticUtf16EditProducesOpaqueUpdate();
    void acceptedUpdateIsIdempotentAndScopeLocal();
    void deferredUpdateWaitsForItsCausalPrerequisite();
    void malformedAndUnsupportedUpdatesLeaveBodyUntouched();
    void legacyReplacementRemainsRevisionChecked();
    void storeCacheAndPlaybackUseTheInjectedDocument();
};

void TestCollabTextDocument::optimisticUtf16EditProducesOpaqueUpdate()
{
    CollabTextDocument document(kConversation, 1, testWriter());
    document.createBlock(kBlock, BlockBody::plainText(QStringLiteral("A🙂C")), FirstRevision);
    QCOMPARE(document.resolveAnchor(kBlock, Position::null()), AnchorResolution{ResolvedOffset{0}});
    QCOMPARE(document.resolveAnchor(kBlock, Position::fromToken(QByteArrayLiteral("wpos9:unknown"))),
             AnchorResolution{AnchorStatus::Stale});

    const auto update = document.createTextUpdate(kBlock, 3, 1, QStringLiteral("é"));
    QCOMPARE(update.status, DocumentUpdateStatus::Applied);
    QVERIFY2(update.update.startsWith("wdlt1:"), "local edit must return the versioned Wave wrapper");
    const auto body = document.body(kBlock);
    QVERIFY2(body.has_value(), "edited block must remain present in the document");
    QCOMPARE(body->toPlainText(), QStringLiteral("A🙂é"));
    QCOMPARE(document.revision(kBlock), Revision{2});
}

void TestCollabTextDocument::acceptedUpdateIsIdempotentAndScopeLocal()
{
    CollabTextDocument writer(kConversation, 1, testWriter());
    CollabTextDocument reader(kConversation, 1);
    writer.createBlock(kBlock, BlockBody::plainText(QStringLiteral("ab")), FirstRevision);
    reader.createBlock(kBlock, BlockBody::plainText(QStringLiteral("ab")), FirstRevision);

    const auto local = writer.createTextUpdate(kBlock, 1, 0, QStringLiteral("X"));
    QCOMPARE(local.status, DocumentUpdateStatus::Applied);
    const auto applied = reader.applyAcceptedUpdate(kBlock, local.update);
    QCOMPARE(applied.status, DocumentUpdateStatus::Applied);
    const auto afterApply = reader.body(kBlock);
    QVERIFY2(afterApply.has_value(), "accepted text update must preserve the block");
    QCOMPARE(afterApply->toPlainText(), QStringLiteral("aXb"));
    QCOMPARE(reader.revision(kBlock), Revision{2});

    const auto duplicate = reader.applyAcceptedUpdate(kBlock, local.update);
    QCOMPARE(duplicate.status, DocumentUpdateStatus::Duplicate);
    QCOMPARE(reader.revision(kBlock), Revision{2});
    const auto afterDuplicate = reader.body(kBlock);
    QVERIFY2(afterDuplicate.has_value(), "duplicate update must leave the block readable");
    QCOMPARE(afterDuplicate->toPlainText(), QStringLiteral("aXb"));

    const BlockId other{QStringLiteral("9f3ab1c2-0000-4000-8000-000000000002")};
    const auto foreign = reader.applyAcceptedUpdate(other, local.update);
    QCOMPARE(foreign.status, DocumentUpdateStatus::BlockMissing);
    QCOMPARE(reader.body(kBlock)->toPlainText(), QStringLiteral("aXb"));
}

void TestCollabTextDocument::deferredUpdateWaitsForItsCausalPrerequisite()
{
    CollabTextDocument writer(kConversation, 1, testWriter());
    CollabTextDocument reader(kConversation, 1);
    writer.createBlock(kBlock, BlockBody::plainText(QStringLiteral("ab")), FirstRevision);
    reader.createBlock(kBlock, BlockBody::plainText(QStringLiteral("ab")), FirstRevision);
    const auto first = writer.createTextUpdate(kBlock, 1, 0, QStringLiteral("X"));
    QCOMPARE(first.status, DocumentUpdateStatus::Applied);
    const auto second = writer.createTextUpdate(kBlock, 2, 0, QStringLiteral("Y"));
    QCOMPARE(second.status, DocumentUpdateStatus::Applied);

    const auto deferred = reader.applyAcceptedUpdate(kBlock, second.update);
    QCOMPARE(deferred.status, DocumentUpdateStatus::Deferred);
    const auto beforePrerequisite = reader.body(kBlock);
    QVERIFY2(beforePrerequisite.has_value(), "deferred update must leave the block present");
    QCOMPARE(beforePrerequisite->toPlainText(), QStringLiteral("ab"));
    QCOMPARE(reader.revision(kBlock), Revision{2});

    const auto prerequisite = reader.applyAcceptedUpdate(kBlock, first.update);
    QCOMPARE(prerequisite.status, DocumentUpdateStatus::Applied);
    const auto finalBody = reader.body(kBlock);
    QVERIFY2(finalBody.has_value(), "causal prerequisite must keep the block present");
    QCOMPARE(finalBody->toPlainText(), QStringLiteral("aXYb"));
    QCOMPARE(reader.revision(kBlock), Revision{3});
}

void TestCollabTextDocument::malformedAndUnsupportedUpdatesLeaveBodyUntouched()
{
    CollabTextDocument readOnly(kConversation, 1);
    readOnly.createBlock(kBlock, BlockBody::plainText(QStringLiteral("steady")), FirstRevision);
    const auto unsupported = readOnly.createTextUpdate(kBlock, 0, 0, QStringLiteral("x"));
    QCOMPARE(unsupported.status, DocumentUpdateStatus::Unsupported);

    const auto malformed = readOnly.applyAcceptedUpdate(kBlock, QByteArrayLiteral("wdlt1:abc="));
    QCOMPARE(malformed.status, DocumentUpdateStatus::Rejected);
    const auto body = readOnly.body(kBlock);
    QVERIFY2(body.has_value(), "malformed update must leave the block present");
    QCOMPARE(body->toPlainText(), QStringLiteral("steady"));
    QCOMPARE(readOnly.revision(kBlock), FirstRevision);

    CollabTextDocument writer(kConversation, 1, testWriter());
    writer.createBlock(kBlock, BlockBody::plainText(QStringLiteral("steady")), FirstRevision);
    const QString invalidUtf16(QChar(0xd800));
    const auto invalidText = writer.createTextUpdate(kBlock, 0, 0, invalidUtf16);
    QCOMPARE(invalidText.status, DocumentUpdateStatus::Rejected);
    const auto unchanged = writer.body(kBlock);
    QVERIFY2(unchanged.has_value(), "invalid UTF-16 must leave its block present");
    QCOMPARE(unchanged->toPlainText(), QStringLiteral("steady"));
}

void TestCollabTextDocument::legacyReplacementRemainsRevisionChecked()
{
    CollabTextDocument document(kConversation, 1);
    document.createBlock(kBlock, BlockBody::plainText(QStringLiteral("before")), FirstRevision);
    QCOMPARE(document.setBody(kBlock, Revision{9}, BlockBody::plainText(QStringLiteral("stale"))),
             BodyWriteResult::RevisionMismatch);
    QCOMPARE(document.setBody(kBlock, FirstRevision, BlockBody::plainText(QStringLiteral("after"))),
             BodyWriteResult::Written);
    const auto body = document.body(kBlock);
    QVERIFY2(body.has_value(), "accepted whole-body replacement must preserve the block");
    QCOMPARE(body->toPlainText(), QStringLiteral("after"));
    QCOMPARE(document.revision(kBlock), Revision{2});
}

void TestCollabTextDocument::storeCacheAndPlaybackUseTheInjectedDocument()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "temporary store directory must be available");
    const QString path = directory.filePath(QStringLiteral("wave.db"));
    const Actor actor{QStringLiteral("ada@example.net")};

    {
        EventStore store(path);
        QVERIFY2(!store.open().has_value(), "fresh canonical store must open");
        Event create;
        create.conversation = kConversation;
        create.actor = actor;
        create.operation = CreateConversation{kConversation, Host{QStringLiteral("example.net")},
                                              QStringLiteral("adapter test"), std::nullopt};
        const auto created = store.append(create);
        QVERIFY2(std::holds_alternative<Applied>(created), "conversation creation must enter the canonical log");

        InsertBlock insert;
        insert.block = kBlock;
        insert.parentThread = ThreadId{QStringLiteral("root")};
        insert.positionIntent = InsertIntent::end();
        insert.body = QStringLiteral("old body");
        Event inserted;
        inserted.conversation = kConversation;
        inserted.actor = actor;
        inserted.operation = insert;
        const auto appended = store.append(inserted);
        QVERIFY2(std::holds_alternative<Applied>(appended), "initial body must enter the canonical log");
    }

    int factoryCalls = 0;
    EventStore store(path);
    store.setDocumentFactory([&factoryCalls](const ConversationId &conversation) {
        ++factoryCalls;
        return std::make_unique<CollabTextDocument>(conversation, 1);
    });
    QVERIFY2(!store.open().has_value(), "restart must rebuild projections through the injected adapter");
    QVERIFY2(factoryCalls > 0, "startup recovery must request the configured Document implementation");
    const auto before = store.eventsAfter(kConversation, NoSeq);
    QCOMPARE(before.size(), 2);

    LogCache cache(store);
    const auto cachedBody = cache.projectionFor(kConversation).document().body(kBlock);
    QVERIFY2(cachedBody.has_value(), "cache projection must materialize the injected adapter body");
    QCOMPARE(cachedBody->toPlainText(), QStringLiteral("old body"));

    ConversationProjection playback(QSqlDatabase{}, ProjectionState{}, store.createDocument(kConversation));
    playback.applyAll(before);
    const auto playbackBody = playback.document().body(kBlock);
    QVERIFY2(playbackBody.has_value(), "historical cut must have its own injected Document projection");
    QCOMPARE(playbackBody->toPlainText(), QStringLiteral("old body"));

    LocalStore local(directory.path());
    QVERIFY2(!local.open().has_value(), "local state store must open for the ConversationSource read path");
    StoreConversationSource source(store, &cache, nullptr, local);
    source.setActor(actor);
    const auto head = source.conversation(kConversation);
    QVERIFY2(head.has_value(), "ConversationSource head read must find the committed conversation");
    QCOMPARE(head->threads.size(), 1);
    QCOMPARE(head->threads.first().blocks.size(), 1);
    QCOMPARE(head->threads.first().blocks.first().body, QStringLiteral("old body"));
    const auto historical = source.conversation(kConversation, Seq{2});
    QVERIFY2(historical.has_value(), "ConversationSource historical read must build a cut");
    QCOMPARE(historical->threads.size(), 1);
    QCOMPARE(historical->threads.first().blocks.size(), 1);
    QCOMPARE(historical->threads.first().blocks.first().body, QStringLiteral("old body"));

    const auto after = store.eventsAfter(kConversation, NoSeq);
    QCOMPARE(after.size(), before.size());
    for (qsizetype index = 0; index < before.size(); ++index) {
        QCOMPARE(after.at(index).id, before.at(index).id);
        QCOMPARE(after.at(index).historyHash, before.at(index).historyHash);
    }
}

QTEST_GUILESS_MAIN(TestCollabTextDocument)
#include "tst_collabtext_document.moc"
