// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/ConversationProjection.h"
#include "wave/EventStore.h"
#include "wave/LogCache.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/HostValidator.h"
#include "wave/Inverter.h"
#include "wave/StoreConversationSource.h"

#include <collabtext/Anchor.h>
#include <collabtext/Projection.h>

#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <memory>

using namespace Wave;
using namespace Wave::CollabTextAdapter;

namespace
{

const ConversationId kConversation{QStringLiteral("a1b2c3d4e5f60718293a4b5c6d7e8f90@example.net")};
const BlockId kBlock{QStringLiteral("9f3ab1c2-0000-4000-8000-000000000001")};

WriterIdentityFactory testWriter(const char *domain = "wave/test-writer")
{
    return [domain](const ConversationId &conversation, const BlockId &block, std::uint64_t epoch) {
        CollabText::PositionScope scope{conversation.value.toStdString(),
                                        block.value.toStdString(),
                                        CollabText::Primitive::text,
                                        epoch};
        auto allocator = CollabText::ProjectionAllocator::create(scope, domain, 1);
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
    void markerUpdateCarriesScopedIdentityAndReplays();
    void adjacentCharacterDeletionPreservesMarkerIdentity();
    void insertionBeforeMarkerPreservesIdentityAndScope();
    void markerUndoStateRestoresAfterDocumentRestart();
    void formattingSpansNormalizeTypedRunsByIdentity();
    void legacyReplacementRemainsRevisionChecked();
    void storeCacheAndPlaybackUseTheInjectedDocument();
    void hostTrialsDeltaBeforeAppendAndReplaysExactBytes();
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
    const auto producer = writer.producerIdentity(local.update);
    QVERIFY2(producer.has_value(), "a valid engine operation must expose its producer to host admission");
    QCOMPARE(producer->actorId.size(), 16);
    QVERIFY2(producer->counter > 0, "producer counter must be positive");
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
    QVERIFY2(unsupported.plainTextReplacementAllowed,
             "plain text may use the historical whole-body fallback when no delta writer exists");

    TypedNode futureNode;
    futureNode.kind = TypedNodeKind::Checklist;
    futureNode.checklist = ChecklistData{QStringLiteral("Tasks"),
        {ChecklistItem{QStringLiteral("11111111111111111111111111111111"),
                       QStringLiteral("review"), false}}};
    CollabTextDocument typedReadOnly(kConversation, 1);
    typedReadOnly.createBlock(kBlock, BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {futureNode}),
                              FirstRevision);
    const auto typedUnsupported = typedReadOnly.createTextUpdate(kBlock, 0, 0, QStringLiteral("x"));
    QCOMPARE(typedUnsupported.status, DocumentUpdateStatus::Unsupported);
    QVERIFY2(!typedUnsupported.plainTextReplacementAllowed,
             "structured content must never authorize a plain-text replacement fallback");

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

void TestCollabTextDocument::markerUpdateCarriesScopedIdentityAndReplays()
{
    auto nextCounter = std::make_shared<std::uint64_t>(1);
    WriterIdentityFactory identities = [nextCounter](const ConversationId &conversation,
                                                     const BlockId &block,
                                                     std::uint64_t epoch) {
        CollabText::PositionScope scope{conversation.value.toStdString(), block.value.toStdString(),
                                        CollabText::Primitive::text, epoch};
        auto allocator = CollabText::ProjectionAllocator::create(scope, "wave/marker-test", (*nextCounter)++);
        return allocator.ok() ? std::static_pointer_cast<CollabText::Crdt::IdentityAllocator>(allocator.value())
                              : CollabText::Crdt::SharedIdentityAllocator{};
    };
    CollabTextDocument document(kConversation, 1, identities);
    document.createBlock(kBlock, BlockBody::plainText(QStringLiteral("a😀b")), FirstRevision);
    const auto marker = document.createMarkerUpdate(kBlock, 3, AnchorAffinity::Right);
    QCOMPARE(marker.status, DocumentUpdateStatus::Applied);
    QVERIFY2(!marker.update.isEmpty(), "marker insertion must return the exact durable operation");
    QVERIFY2(!marker.position.isNull(), "marker insertion must return its scoped position identity");
    QVERIFY2(marker.position.token().startsWith("wpos2:"), "marker position must use the bound CTPT/2 wrapper");
    QCOMPARE(document.resolveAnchor(kBlock, marker.position), AnchorResolution{AnchorStatus::Detached});

    const auto applied = document.applyAcceptedUpdate(kBlock, marker.update);
    QCOMPARE(applied.status, DocumentUpdateStatus::Applied);
    document.rememberAnchorPosition(kBlock, marker.position);
    QCOMPARE(document.body(kBlock)->toPlainText(), QStringLiteral("a😀b"));
    const auto resolved = document.resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(resolved), "accepted marker identity must resolve");
    QCOMPARE(std::get<ResolvedOffset>(resolved).offset, 3);

    const auto removed = document.createMarkerCompensationUpdate(kBlock, marker.position, false);
    QCOMPARE(removed.status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyAcceptedUpdate(kBlock, removed.update).status, DocumentUpdateStatus::Applied);
    document.rememberAnchorPosition(kBlock, marker.position);
    QCOMPARE(document.resolveAnchor(kBlock, marker.position), AnchorResolution{AnchorStatus::Detached});
    const auto restored = document.createMarkerCompensationUpdate(kBlock, marker.position, true);
    QVERIFY2(restored.status == DocumentUpdateStatus::Applied, qPrintable(restored.detail));
    QCOMPARE(restored.position, marker.position);
    QCOMPARE(document.applyAcceptedUpdate(kBlock, restored.update).status, DocumentUpdateStatus::Applied);
    const auto restoredResolution = document.resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(restoredResolution),
             "marker compensation must restore the same marker identity");
    QCOMPARE(std::get<ResolvedOffset>(restoredResolution).offset, 3);

    const auto invalidOffset = document.createMarkerUpdate(kBlock, 2, AnchorAffinity::Left);
    QCOMPARE(invalidOffset.status, DocumentUpdateStatus::Rejected);
}

void TestCollabTextDocument::formattingSpansNormalizeTypedRunsByIdentity()
{
    CollabTextDocument document(kConversation, 1, testWriter());
    document.createBlock(kBlock, BlockBody::plainText(QStringLiteral("abcdef")), FirstRevision);
    auto bold = document.createFormatMutation(kBlock, 1, 4, InlineFormatKind::Bold, {},
        QStringLiteral("00000000-0000-4000-8000-000000000001"));
    auto italic = document.createFormatMutation(kBlock, 3, 5, InlineFormatKind::Italic, {},
        QStringLiteral("00000000-0000-4000-8000-000000000002"));
    auto link = document.createFormatMutation(kBlock, 2, 3, InlineFormatKind::Link, QStringLiteral("https://example.net/"),
        QStringLiteral("00000000-0000-4000-8000-000000000003"));
    QVERIFY2(bold && italic && link, "format endpoints must be minted from valid UTF-16 editor ranges");
    QCOMPARE(document.applyFormatMutation(kBlock, *bold).status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyFormatMutation(kBlock, *italic).status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyFormatMutation(kBlock, *link).status, DocumentUpdateStatus::Applied);
    auto earlierLink = document.createFormatMutation(kBlock, 2, 3, InlineFormatKind::Link,
        QStringLiteral("https://winner.example/"), QStringLiteral("00000000-0000-4000-8000-000000000000"));
    QVERIFY2(earlierLink.has_value(), "overlapping link span must be mintable");
    QCOMPARE(document.applyFormatMutation(kBlock, *earlierLink).status, DocumentUpdateStatus::Applied);
    const auto body = document.body(kBlock);
    QVERIFY2(body.has_value(), "formatted document must return a body");
    QCOMPARE(body->toPlainText(), QStringLiteral("abcdef"));
    QCOMPARE(body->format(), BodyFormat::waveBlocksJson());
    QCOMPARE(body->nodes().size(), 6);
    QCOMPARE(body->nodes().at(1).text, QStringLiteral("b"));
    QCOMPARE(body->nodes().at(1).bold, true);
    QVERIFY2(body->nodes().at(1).target.isEmpty(), "non-link segment must not carry a target");
    QCOMPARE(body->nodes().at(2).text, QStringLiteral("c"));
    QCOMPARE(body->nodes().at(2).bold, true);
    QCOMPARE(body->nodes().at(2).target, QStringLiteral("https://winner.example/"));
    QCOMPARE(body->nodes().at(3).text, QStringLiteral("d"));
    QCOMPARE(body->nodes().at(3).bold, true);
    QCOMPARE(body->nodes().at(3).italic, true);

    FormatMutation removeWinner = *earlierLink;
    removeWinner.action = FormatMutationAction::SetDeleted;
    removeWinner.deleted = true;
    QCOMPARE(document.applyFormatMutation(kBlock, removeWinner).status, DocumentUpdateStatus::Applied);
    const auto fallbackLink = document.body(kBlock);
    QVERIFY2(fallbackLink.has_value(), "deleting the winning link must leave a typed body");
    QCOMPARE(fallbackLink->nodes().at(2).target, QStringLiteral("https://example.net/"));

    FormatMutation remove = *bold;
    remove.action = FormatMutationAction::SetDeleted;
    remove.startBoundary.clear(); remove.endBoundary.clear(); remove.target.clear(); remove.deleted = true;
    QCOMPARE(document.applyFormatMutation(kBlock, remove).status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyFormatMutation(kBlock, remove).status, DocumentUpdateStatus::Rejected);
    const auto afterDelete = document.body(kBlock);
    QVERIFY2(afterDelete.has_value(), "tombstoning a span must keep the block readable");
    QCOMPARE(afterDelete->toPlainText(), QStringLiteral("abcdef"));
    QVERIFY2(!afterDelete->nodes().at(1).bold, "tombstoning one span must remove only that span's mark");
    QVERIFY2(afterDelete->nodes().at(2).italic, "removing bold must preserve overlapping italic formatting");
    remove.deleted = false;
    QCOMPARE(document.applyFormatMutation(kBlock, remove).status, DocumentUpdateStatus::Applied);
    const auto restored = document.body(kBlock);
    QVERIFY2(restored.has_value(), "restoring a span must keep the block readable");
    QVERIFY2(std::any_of(restored->nodes().cbegin(), restored->nodes().cend(),
                [](const TypedNode &node) { return node.bold && node.text.contains(QLatin1Char('b')); }),
             "restoring the same span identity must restore its original formatting");

    CollabTextDocument unicode(kConversation, 1, testWriter("wave/format-unicode"));
    unicode.createBlock(kBlock, BlockBody::plainText(QStringLiteral("A🙂B")), FirstRevision);
    QVERIFY2(!unicode.createFormatMutation(kBlock, 2, 3, InlineFormatKind::Bold, {},
                QStringLiteral("00000000-0000-4000-8000-000000000004")),
             "a formatting endpoint may not split a UTF-16 surrogate pair");
    const auto emoji = unicode.createFormatMutation(kBlock, 1, 3, InlineFormatKind::Bold, {},
        QStringLiteral("00000000-0000-4000-8000-000000000005"));
    QVERIFY2(emoji.has_value(), "a complete surrogate pair is a valid format range");
    QCOMPARE(unicode.applyFormatMutation(kBlock, *emoji).status, DocumentUpdateStatus::Applied);
    const auto unicodeBody = unicode.body(kBlock);
    QVERIFY2(unicodeBody.has_value(), "Unicode formatted body must remain readable");
    QCOMPARE(unicodeBody->toPlainText(), QStringLiteral("A🙂B"));
    QVERIFY2(unicodeBody->nodes().at(1).bold, "the complete emoji scalar must retain its mark");

    CollabTextDocument moving(kConversation, 1, testWriter("wave/format-affinity"));
    moving.createBlock(kBlock, BlockBody::plainText(QStringLiteral("abcdef")), FirstRevision);
    const auto bounded = moving.createFormatMutation(kBlock, 1, 4, InlineFormatKind::Bold, {},
        QStringLiteral("00000000-0000-4000-8000-000000000006"));
    QVERIFY2(bounded.has_value(), "text span endpoints must be mintable before edits");
    QCOMPARE(moving.applyFormatMutation(kBlock, *bounded).status, DocumentUpdateStatus::Applied);
    const auto insertAtStart = moving.createTextUpdate(kBlock, 1, 0, QStringLiteral("X"));
    QCOMPARE(insertAtStart.status, DocumentUpdateStatus::Applied);
    QCOMPARE(moving.applyAcceptedUpdate(kBlock, insertAtStart.update).status, DocumentUpdateStatus::Duplicate);
    const auto movedBody = moving.body(kBlock);
    QVERIFY2(movedBody.has_value(), "text insertion must retain a typed body");
    QCOMPARE(movedBody->toPlainText(), QStringLiteral("aXbcdef"));
    QVERIFY2(std::any_of(movedBody->nodes().cbegin(), movedBody->nodes().cend(),
                [](const TypedNode &node) { return node.bold && node.text.contains(QLatin1Char('X')); }),
             "left-affinity start must include insertion at the span's starting edge");
    const auto insertAtEnd = moving.createTextUpdate(kBlock, 5, 0, QStringLiteral("Y"));
    QCOMPARE(insertAtEnd.status, DocumentUpdateStatus::Applied);
    const auto endBody = moving.body(kBlock);
    QVERIFY2(endBody.has_value(), "end-edge insertion must retain a typed body");
    QVERIFY2(std::any_of(endBody->nodes().cbegin(), endBody->nodes().cend(),
                [](const TypedNode &node) { return node.bold && node.text.contains(QLatin1Char('Y')); }),
             "right-affinity end must include insertion at the span's ending edge");
    const auto insertInside = moving.createTextUpdate(kBlock, 3, 0, QStringLiteral("Z"));
    QCOMPARE(insertInside.status, DocumentUpdateStatus::Applied);
    const auto interiorBody = moving.body(kBlock);
    QVERIFY2(interiorBody.has_value(), "interior insertion must retain a typed body");
    QVERIFY2(std::any_of(interiorBody->nodes().cbegin(), interiorBody->nodes().cend(),
                [](const TypedNode &node) { return node.bold && node.text.contains(QLatin1Char('Z')); }),
             "identity-bounded spans must include interior insertions");

    CollabTextDocument textThenFormat(kConversation, 1, testWriter("wave/format-order-a"));
    CollabTextDocument formatThenText(kConversation, 1, testWriter("wave/format-order-b"));
    textThenFormat.createBlock(kBlock, BlockBody::plainText(QStringLiteral("abcdef")), FirstRevision);
    formatThenText.createBlock(kBlock, BlockBody::plainText(QStringLiteral("abcdef")), FirstRevision);
    const auto concurrentSpan = textThenFormat.createFormatMutation(kBlock, 1, 5, InlineFormatKind::Italic, {},
        QStringLiteral("00000000-0000-4000-8000-000000000007"));
    QVERIFY2(concurrentSpan.has_value(), "format span must be minted from the common prefix");
    const auto concurrentText = textThenFormat.createTextUpdate(kBlock, 3, 0, QStringLiteral("Q"));
    QCOMPARE(concurrentText.status, DocumentUpdateStatus::Applied);
    QCOMPARE(textThenFormat.applyFormatMutation(kBlock, *concurrentSpan).status, DocumentUpdateStatus::Applied);
    QCOMPARE(formatThenText.applyFormatMutation(kBlock, *concurrentSpan).status, DocumentUpdateStatus::Applied);
    const auto otherText = formatThenText.createTextUpdate(kBlock, 3, 0, QStringLiteral("Q"));
    QCOMPARE(otherText.status, DocumentUpdateStatus::Applied);
    const auto orderedA = textThenFormat.body(kBlock);
    const auto orderedB = formatThenText.body(kBlock);
    QVERIFY2(orderedA.has_value() && orderedB.has_value(), "both event orderings must produce typed bodies");
    QCOMPARE(orderedA->toPlainText(), orderedB->toPlainText());
    QCOMPARE(orderedA->nodes(), orderedB->nodes());

    CollabTextDocument collapsed(kConversation, 1, testWriter("wave/format-collapse"));
    collapsed.createBlock(kBlock, BlockBody::plainText(QStringLiteral("old")), FirstRevision);
    const auto oldSpan = collapsed.createFormatMutation(kBlock, 0, 3, InlineFormatKind::Bold, {},
        QStringLiteral("00000000-0000-4000-8000-000000000008"));
    QVERIFY2(oldSpan.has_value(), "deletion test span must be created");
    QCOMPARE(collapsed.applyFormatMutation(kBlock, *oldSpan).status, DocumentUpdateStatus::Applied);
    QCOMPARE(collapsed.createTextUpdate(kBlock, 0, 3, {}).status, DocumentUpdateStatus::Applied);
    const auto emptyBody = collapsed.body(kBlock);
    QVERIFY2(emptyBody.has_value(), "a deleted text range must leave a valid empty block projection");
    QCOMPARE(emptyBody->toPlainText(), QString());
    QCOMPARE(collapsed.createTextUpdate(kBlock, 0, 0, QStringLiteral("new")).status, DocumentUpdateStatus::Applied);
    const auto replacementText = collapsed.body(kBlock);
    QVERIFY2(replacementText.has_value(), "replacement text must remain in a typed body");
    QCOMPARE(replacementText->toPlainText(), QStringLiteral("new"));
    QVERIFY2(std::none_of(replacementText->nodes().cbegin(), replacementText->nodes().cend(),
                [](const TypedNode &node) { return node.bold; }),
             "new text must not inherit a span whose endpoint identities were removed");
}

void TestCollabTextDocument::markerUndoStateRestoresAfterDocumentRestart()
{
    WriterIdentityFactory identities = [](const ConversationId &conversation,
                                          const BlockId &block,
                                          std::uint64_t epoch) {
        CollabText::PositionScope scope{conversation.value.toStdString(), block.value.toStdString(),
                                        CollabText::Primitive::text, epoch};
        auto allocator = CollabText::ProjectionAllocator::create(scope, "wave/restart-undo-test", 1);
        return allocator.ok() ? std::static_pointer_cast<CollabText::Crdt::IdentityAllocator>(allocator.value())
                              : CollabText::Crdt::SharedIdentityAllocator{};
    };
    QTemporaryDir localDirectory;
    QVERIFY2(localDirectory.isValid(), "temporary local state directory must be available");
    auto localStore = std::make_unique<LocalStore>(localDirectory.path());
    const auto localOpen = localStore->open();
    QVERIFY2(!localOpen, localOpen ? qPrintable(localOpen->reason) : "local store must open");
    LocalHistoryLoad load = [&localStore](const ConversationId &conversation, const BlockId &block,
                                          std::uint64_t epoch, QByteArray &snapshot, QString &error) {
        const DocumentStream stream{conversation, block, DocumentPrimitive::Text, static_cast<qint64>(epoch)};
        auto result = localStore->documentLocalHistory(stream);
        if (const auto *failure = std::get_if<Failed>(&result)) {
            error = failure->reason;
            return false;
        }
        snapshot = std::get<QByteArray>(result);
        return true;
    };
    LocalHistorySave save = [&localStore](const ConversationId &conversation, const BlockId &block,
                                          std::uint64_t epoch, const QByteArray &snapshot, QString &error) {
        const DocumentStream stream{conversation, block, DocumentPrimitive::Text, static_cast<qint64>(epoch)};
        if (const auto failure = localStore->saveDocumentLocalHistory(stream, snapshot)) {
            error = failure->reason;
            return false;
        }
        return true;
    };

    CollabTextDocument first(kConversation, 1, identities, load, save);
    first.createBlock(kBlock, BlockBody::plainText(QStringLiteral("a😀b")), FirstRevision);
    const auto marker = first.createMarkerUpdate(kBlock, 3, AnchorAffinity::Right);
    QCOMPARE(marker.status, DocumentUpdateStatus::Applied);
    QCOMPARE(first.applyAcceptedUpdate(kBlock, marker.update).status, DocumentUpdateStatus::Applied);
    first.rememberAnchorPosition(kBlock, marker.position);
    const auto removed = first.createMarkerCompensationUpdate(kBlock, marker.position, false);
    QCOMPARE(removed.status, DocumentUpdateStatus::Applied);
    QCOMPARE(first.applyAcceptedUpdate(kBlock, removed.update).status, DocumentUpdateStatus::Applied);
    first.rememberAnchorPosition(kBlock, marker.position);
    const auto persisted = localStore->documentLocalHistory(
        DocumentStream{kConversation, kBlock, DocumentPrimitive::Text, 1});
    QVERIFY2(std::holds_alternative<QByteArray>(persisted) && !std::get<QByteArray>(persisted).isEmpty(),
             "accepted marker edits must persist actor-local undo metadata");
    localStore.reset();
    localStore = std::make_unique<LocalStore>(localDirectory.path());
    const auto reopenedLocal = localStore->open();
    QVERIFY2(!reopenedLocal, reopenedLocal ? qPrintable(reopenedLocal->reason) : "reopened local store must open");

    CollabTextDocument restarted(kConversation, 1, identities, load, save);
    restarted.createBlock(kBlock, BlockBody::plainText(QStringLiteral("a😀b")), FirstRevision);
    QCOMPARE(restarted.applyAcceptedUpdate(kBlock, marker.update).status, DocumentUpdateStatus::Applied);
    QCOMPARE(restarted.applyAcceptedUpdate(kBlock, removed.update).status, DocumentUpdateStatus::Applied);
    restarted.rememberAnchorPosition(kBlock, marker.position);
    QCOMPARE(restarted.resolveAnchor(kBlock, marker.position), AnchorResolution{AnchorStatus::Detached});
    const auto restored = restarted.createMarkerCompensationUpdate(kBlock, marker.position, true);
    QVERIFY2(restored.status == DocumentUpdateStatus::Applied, qPrintable(restored.detail));
    QCOMPARE(restored.position, marker.position);
    QCOMPARE(restarted.applyAcceptedUpdate(kBlock, restored.update).status, DocumentUpdateStatus::Applied);
    const auto resolution = restarted.resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(resolution),
             "restored local undo metadata must compensate marker removal after restart");
    QCOMPARE(std::get<ResolvedOffset>(resolution).offset, 3);
}

void TestCollabTextDocument::adjacentCharacterDeletionPreservesMarkerIdentity()
{
    CollabTextDocument document(kConversation, 1, testWriter("wave/adjacent-marker-test"));
    document.createBlock(kBlock, BlockBody::plainText(QStringLiteral("ab")), FirstRevision);
    const auto marker = document.createMarkerUpdate(kBlock, 1, AnchorAffinity::Right);
    QCOMPARE(marker.status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyAcceptedUpdate(kBlock, marker.update).status, DocumentUpdateStatus::Applied);
    document.rememberAnchorPosition(kBlock, marker.position);

    const auto backspace = document.createTextUpdate(kBlock, 0, 1, {});
    QCOMPARE(backspace.status, DocumentUpdateStatus::Applied);
    const auto acceptedBackspace = document.applyAcceptedUpdate(kBlock, backspace.update);
    QVERIFY2(acceptedBackspace.status == DocumentUpdateStatus::Applied
                 || acceptedBackspace.status == DocumentUpdateStatus::Duplicate,
             qPrintable(acceptedBackspace.detail));
    auto resolution = document.resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(resolution), "backspace must leave the marker resolvable");
    QCOMPARE(std::get<ResolvedOffset>(resolution).offset, 0);

    const auto deleteForward = document.createTextUpdate(kBlock, 0, 1, {});
    QCOMPARE(deleteForward.status, DocumentUpdateStatus::Applied);
    const auto acceptedDelete = document.applyAcceptedUpdate(kBlock, deleteForward.update);
    QVERIFY2(acceptedDelete.status == DocumentUpdateStatus::Applied
                 || acceptedDelete.status == DocumentUpdateStatus::Duplicate,
             qPrintable(acceptedDelete.detail));
    resolution = document.resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(resolution), "forward delete must leave the marker resolvable");
    QCOMPARE(std::get<ResolvedOffset>(resolution).offset, 0);
    QCOMPARE(document.body(kBlock)->toPlainText(), QString());
}

void TestCollabTextDocument::insertionBeforeMarkerPreservesIdentityAndScope()
{
    CollabTextDocument document(kConversation, 1, testWriter("wave/marker-move-test"));
    const BlockId otherBlock{QStringLiteral("9f3ab1c2-0000-4000-8000-000000000002")};
    document.createBlock(kBlock, BlockBody::plainText(QStringLiteral("ab")), FirstRevision);
    document.createBlock(otherBlock, BlockBody::plainText(QStringLiteral("other")), FirstRevision);
    const auto marker = document.createMarkerUpdate(kBlock, 1, AnchorAffinity::Right);
    QCOMPARE(marker.status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyAcceptedUpdate(kBlock, marker.update).status, DocumentUpdateStatus::Applied);
    document.rememberAnchorPosition(kBlock, marker.position);

    const auto insertion = document.createTextUpdate(kBlock, 0, 0, QStringLiteral("before"));
    QCOMPARE(insertion.status, DocumentUpdateStatus::Applied);
    QCOMPARE(document.applyAcceptedUpdate(kBlock, insertion.update).status, DocumentUpdateStatus::Duplicate);
    const auto moved = document.resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(moved), "insertion before a marker must preserve its identity");
    QCOMPARE(std::get<ResolvedOffset>(moved).offset, 7);
    QCOMPARE(document.resolveAnchor(otherBlock, marker.position), AnchorResolution{AnchorStatus::Stale});
    const auto wrongScope = document.createMarkerCompensationUpdate(otherBlock, marker.position, false);
    QCOMPARE(wrongScope.status, DocumentUpdateStatus::Rejected);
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

void TestCollabTextDocument::hostTrialsDeltaBeforeAppendAndReplaysExactBytes()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "temporary EventStore directory must be available");
    const QString path = directory.filePath(QStringLiteral("wave.db"));
    QByteArray nextUpdateFromClaimedProducer;
    {
    const Actor actor{QStringLiteral("ada@example.net")};
    EventStore store(path);
    store.setDocumentFactory([](const ConversationId &conversation) {
        return std::make_unique<CollabTextDocument>(conversation, 1, testWriter("wave/reply-device"));
    });
    store.setHostDocumentFactory([](const ConversationId &conversation) {
        return std::make_unique<CollabTextDocument>(conversation, 1, testWriter("wave/server-test"));
    });
    QVERIFY2(!store.open().has_value(), "EventStore with the adapter must open");
    LocalTransport transport(store);
    transport.setActor(actor);
    QList<OperationOutcome> lastOutcomes;
    connect(&transport, &WaveTransport::batchResolved, &transport,
            [&lastOutcomes](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
                lastOutcomes = outcomes;
            });

    transport.submit(OperationBatch::create(kConversation, {
        Operation{CreateConversation{kConversation, Host{QStringLiteral("example.net")},
                                     QStringLiteral("delta admission"), std::nullopt}},
        Operation{InsertBlock{kBlock, ThreadId{QStringLiteral("root")}, std::nullopt,
                              InsertIntent::end(), QStringLiteral("abc"), BodyFormat::textPlain(), {}}},
        Operation{AddParticipant{Actor{QStringLiteral("bob@example.net")}, Role::Participant}},
    }));
    QCOMPARE(lastOutcomes.size(), 3);
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.at(0)), "conversation setup must be accepted");
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.at(1)), "block setup must be accepted");
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.at(2)), "participant setup must be accepted");
    const auto unauthorized = HostValidator::validateEncoded(
        Actor{QStringLiteral("mallory@example.net")}, QStringLiteral("block.apply_delta"),
        QByteArrayLiteral("not-json"), transport.projectionFor(kConversation).state());
    QVERIFY2(std::holds_alternative<Refusal>(unauthorized),
             "an unauthorized delta must be refused before its malformed payload is inspected");

    CollabTextDocument writerA(kConversation, 1, testWriter("wave/device-a"));
    CollabTextDocument writerB(kConversation, 1, testWriter("wave/device-b"));
    writerA.createBlock(kBlock, BlockBody::plainText(QStringLiteral("abc")), FirstRevision);
    writerB.createBlock(kBlock, BlockBody::plainText(QStringLiteral("abc")), FirstRevision);
    const auto local = writerA.createTextUpdate(kBlock, 1, 0, QStringLiteral("X"));
    const auto concurrent = writerB.createTextUpdate(kBlock, 1, 0, QStringLiteral("Y"));
    QCOMPARE(local.status, DocumentUpdateStatus::Applied);
    QCOMPARE(concurrent.status, DocumentUpdateStatus::Applied);
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ApplyDelta{kBlock, 1, local.update}},
    }));
    QCOMPARE(lastOutcomes.size(), 1);
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()), "valid update must be trial-applied and admitted");
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ApplyDelta{kBlock, 1, concurrent.update}},
    }));
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()),
             "a concurrent update based on the common prefix must also be admitted");
    const auto deltaEvents = store.eventsAfter(kConversation, NoSeq);
    QCOMPARE(deltaEvents.size(), 5);
    const auto *accepted = std::get_if<ApplyDelta>(&deltaEvents.last().operation);
    QVERIFY2(accepted != nullptr, "accepted history must retain block.apply_delta");
    QCOMPARE(accepted->update, concurrent.update);
    const QString merged = transport.projectionFor(kConversation).document().body(kBlock)->toPlainText();
    QCOMPARE(merged.size(), 5);
    QVERIFY2(merged.contains(QLatin1Char('X')) && merged.contains(QLatin1Char('Y')),
             "concurrent insertions must both survive host admission and replay");
    QCOMPARE(transport.cache().projectionFor(kConversation).document().body(kBlock)->toPlainText(), merged);
    ConversationProjection playback(QSqlDatabase{}, ProjectionState{}, store.createDocument(kConversation));
    playback.applyAll(deltaEvents);
    QCOMPARE(playback.document().body(kBlock)->toPlainText(), merged);

    transport.setActor(actor);
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ReplaceBody{kBlock, Revision{3}, QStringLiteral("host replacement"), BodyFormat::textPlain()}},
    }));
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()),
             "a current ReplaceBody must be admitted after host conversion");
    const auto events = store.eventsAfter(kConversation, NoSeq);
    QCOMPARE(events.size(), 6);
    const auto *converted = std::get_if<ReplaceBody>(&events.last().operation);
    QVERIFY2(converted && converted->documentUpdate,
             "the accepted replacement event must carry the host's exact update bytes");
    ReplaceBody clientForged{ kBlock, Revision{4}, QStringLiteral("forged"), BodyFormat::textPlain() };
    clientForged.documentUpdate = converted->documentUpdate;
    const auto forgedReplacement = HostValidator::validate(
        Operation{clientForged}, actor, transport.projectionFor(kConversation).state());
    QVERIFY2(std::holds_alternative<Rejected>(forgedReplacement),
             "clients must not supply the event-only document_update field");
    QCOMPARE(transport.projectionFor(kConversation).document().body(kBlock)->toPlainText(),
             QStringLiteral("host replacement"));

    const auto forged = writerA.createTextUpdate(kBlock, 2, 0, QStringLiteral("Z"));
    QCOMPARE(forged.status, DocumentUpdateStatus::Applied);
    nextUpdateFromClaimedProducer = forged.update;
    const Actor bob{QStringLiteral("bob@example.net")};
    QVERIFY2(!store.documentProducerClaimAllowed(kConversation, kBlock, 1, bob, forged.update),
             "a producer claimed by Ada must not be rebound to Bob");
    transport.setActor(bob);
    const Seq beforeProducerRefusal = store.lastSeq(kConversation);
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ApplyDelta{kBlock, 1, forged.update}},
    }));
    QVERIFY2(std::holds_alternative<Refusal>(lastOutcomes.first()),
             "a previously claimed producer presented by another principal must be refused");
    QCOMPARE(store.lastSeq(kConversation), beforeProducerRefusal);

    const Seq beforeRejected = store.lastSeq(kConversation);
    transport.setActor(actor);
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ApplyDelta{kBlock, 1, QByteArrayLiteral("wdlt1:abc=")}},
    }));
    QVERIFY2(!HostValidator::commits(lastOutcomes), "malformed engine update must not be acknowledged");
    QCOMPARE(store.lastSeq(kConversation), beforeRejected);

    auto &clientDocument = transport.cache().projectionFor(kConversation).document();
    const auto bold = clientDocument.createFormatMutation(kBlock, 0, 2, InlineFormatKind::Bold, {},
        QStringLiteral("00000000-0000-4000-8000-000000000010"));
    QVERIFY2(bold.has_value(), "client must mint an identity-bounded format span from its editor range");
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ApplyDelta{kBlock, 1, {}, std::nullopt, *bold}},
    }));
    QVERIFY2(lastOutcomes.size() == 1 && std::holds_alternative<Applied>(lastOutcomes.first()),
             "host must trial-apply and append a valid format-only event without a CRDT producer claim");
    const auto formatted = transport.projectionFor(kConversation).document().body(kBlock);
    QVERIFY2(formatted.has_value(), "accepted format event must change the projected typed body");
    QVERIFY2(!formatted->nodes().isEmpty() && formatted->nodes().first().bold
                 && !formatted->nodes().last().bold,
             "bold coverage must survive transport and host replay without formatting adjacent text");
    auto acceptedFormatHistory = store.eventsAfter(kConversation, NoSeq);
    const Seq formatSequence = store.lastSeq(kConversation);
    const InversionOutcome undoFormat = Inverter::invert(acceptedFormatHistory.last(), store);
    QVERIFY2(undoFormat.result == InverseResult::Applied,
             "a newly created format span must have an identity-preserving inverse");
    const auto *undoDelta = std::get_if<ApplyDelta>(&undoFormat.inverse);
    QVERIFY2(undoDelta && undoDelta->format
                 && undoDelta->format->action == FormatMutationAction::SetDeleted
                 && undoDelta->format->deleted,
             "undo of span creation must tombstone that same span id");
    transport.submit(OperationBatch::create(kConversation, {undoFormat.inverse}));
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()), "format span undo must enter the canonical log");
    acceptedFormatHistory = store.eventsAfter(kConversation, NoSeq);
    const InversionOutcome redoFormat = Inverter::invert(acceptedFormatHistory.last(), store);
    const auto *redoDelta = std::get_if<ApplyDelta>(&redoFormat.inverse);
    QVERIFY2(redoDelta && redoDelta->format && !redoDelta->format->deleted,
             "undoing a span tombstone must restore the same identity");
    transport.submit(OperationBatch::create(kConversation, {redoFormat.inverse}));
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()), "format span restoration must be accepted");
    LogCache secondClientCache(store);
    const auto secondClientBody = secondClientCache.projectionFor(kConversation).document().body(kBlock);
    const auto firstClientBody = transport.projectionFor(kConversation).document().body(kBlock);
    QVERIFY2(secondClientBody && firstClientBody, "both client projections must reconstruct the accepted block");
    QCOMPARE(secondClientBody->nodes(), firstClientBody->nodes());
    const auto marker = clientDocument.createMarkerUpdate(kBlock, 4, AnchorAffinity::Right);
    QCOMPARE(marker.status, DocumentUpdateStatus::Applied);
    QVERIFY2(!marker.position.isNull(), "reply submission needs a scoped marker identity");
    ReplyMutation createReply;
    createReply.action = ReplyMutationAction::Create;
    createReply.block = BlockId{QStringLiteral("10000000-0000-4000-8000-000000000001")};
    createReply.anchorPosition = marker.position;
    createReply.body = QStringLiteral("inline reply");
    const Operation inlineReply{ApplyDelta{kBlock, 1, marker.update, createReply}};
    transport.submit(OperationBatch::create(kConversation, {inlineReply}));
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()),
             "marker insertion, position and reply block must commit as one event");
    const ThreadId inlineThread = ProjectionState::threadIdFor(std::nullopt, kBlock);
    QVERIFY2(store.hasRetainedAnchorPin(kConversation, inlineThread),
             "accepted canonical reply creation must persist its derived marker pin");
    const auto *replyThread = transport.projectionFor(kConversation).state().thread(inlineThread);
    QVERIFY2(replyThread != nullptr, "accepted inline reply must project its derived thread");
    QCOMPARE(replyThread->anchorPosition, marker.position);
    const BlockProjection *replyBlock = transport.projectionFor(kConversation).state().block(createReply.block);
    QVERIFY2(replyBlock && replyBlock->body == QStringLiteral("inline reply"),
             "reply content must enter the same projection event");
    const auto resolvedReply = transport.projectionFor(kConversation).document().resolveAnchor(kBlock, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(resolvedReply),
             "accepted marker identity must resolve in the live document");
    QCOMPARE(std::get<ResolvedOffset>(resolvedReply).offset, 4);
    LocalStore localState(directory.path());
    QVERIFY2(!localState.open().has_value(), "local read state must open for the thread source flow");
    StoreConversationSource source(store, &transport.cache(), &transport, localState);
    source.setActor(actor);
    const auto view = source.conversation(kConversation);
    QVERIFY2(view.has_value(), "conversation source must expose the accepted inline reply");
    const auto sourceBlock = std::find_if(view->threads.cbegin(), view->threads.cend(),
        [](const ThreadSummary &thread) { return !thread.blocks.isEmpty() && thread.blocks.first().id == kBlock; });
    QVERIFY2(sourceBlock != view->threads.cend(), "source must include the formatted block");
    QVERIFY2(!sourceBlock->blocks.first().formattedRuns.isEmpty()
                 && sourceBlock->blocks.first().formattedRuns.first().bold,
             "ConversationSource must expose typed formatting runs to consumers");
    const auto historicalFormatView = source.conversation(kConversation, formatSequence);
    QVERIFY2(historicalFormatView.has_value(), "historical source cut must replay the format event");
    const auto historicalFormatThread = std::find_if(historicalFormatView->threads.cbegin(), historicalFormatView->threads.cend(),
        [](const ThreadSummary &thread) { return !thread.blocks.isEmpty() && thread.blocks.first().id == kBlock; });
    QVERIFY2(historicalFormatThread != historicalFormatView->threads.cend()
                 && !historicalFormatThread->blocks.first().formattedRuns.isEmpty()
                 && historicalFormatThread->blocks.first().formattedRuns.first().bold,
             "historical playback must expose the same typed format state at its canonical cut");
    const auto sourceThread = std::find_if(view->threads.cbegin(), view->threads.cend(),
        [&inlineThread](const ThreadSummary &thread) { return thread.id == inlineThread; });
    QVERIFY2(sourceThread != view->threads.cend(), "inline reply thread must survive the source projection");
    QCOMPARE(sourceThread->anchorPosition, marker.position);
    QVERIFY2(std::holds_alternative<ResolvedOffset>(sourceThread->positionResolution),
             "source thread must include its resolved inline position");
    const auto detachMarker = clientDocument.createMarkerCompensationUpdate(kBlock, marker.position, false);
    QVERIFY2(detachMarker.status == DocumentUpdateStatus::Applied, qPrintable(detachMarker.detail));
    ReplyMutation deleteReply;
    deleteReply.action = ReplyMutationAction::SetDeleted;
    deleteReply.block = createReply.block;
    deleteReply.anchorPosition = marker.position;
    deleteReply.deleted = true;
    transport.submit(OperationBatch::create(kConversation, {
        Operation{ApplyDelta{kBlock, 1, detachMarker.update, deleteReply}},
    }));
    QVERIFY2(std::holds_alternative<Applied>(lastOutcomes.first()),
             "reply tombstone and marker detachment must commit together");
    QCOMPARE(transport.projectionFor(kConversation).document().resolveAnchor(kBlock, marker.position),
             AnchorResolution{AnchorStatus::Detached});
    const auto historyWithDetachment = store.eventsAfter(kConversation, NoSeq);
    ConversationProjection beforeDetachment(QSqlDatabase{}, ProjectionState{}, store.createDocument(kConversation));
    beforeDetachment.applyAll(historyWithDetachment.mid(0, historyWithDetachment.size() - 1));
    QVERIFY2(std::holds_alternative<ResolvedOffset>(
                 beforeDetachment.document().resolveAnchor(kBlock, marker.position)),
             "historical cut before removal must retain the resolved original position");
    ConversationProjection afterDetachment(QSqlDatabase{}, ProjectionState{}, store.createDocument(kConversation));
    afterDetachment.applyAll(historyWithDetachment);
    QCOMPARE(afterDetachment.document().resolveAnchor(kBlock, marker.position),
             AnchorResolution{AnchorStatus::Detached});
    }

    EventStore reopened(path);
    reopened.setDocumentFactory([](const ConversationId &conversation) {
        return std::make_unique<CollabTextDocument>(conversation, 1);
    });
    QVERIFY2(!reopened.open().has_value(), "producer claims must rebuild from accepted history on restart");
    QVERIFY2(reopened.hasRetainedAnchorPin(kConversation,
                                           ProjectionState::threadIdFor(std::nullopt, kBlock)),
             "retained reply marker pin must be rebuilt after restart");
    const ProjectionState replayed = ConversationProjection::replayTo(
        reopened, kConversation, reopened.lastSeq(kConversation));
    const ThreadProjection *replyThread = replayed.thread(ProjectionState::threadIdFor(std::nullopt, kBlock));
    QVERIFY2(replyThread && replyThread->anchorPosition.token().startsWith("wpos2:"),
             "reply marker identity must survive canonical history replay after restart");
    LogCache reopenedCache(reopened);
    ConversationProjection &reopenedProjection = reopenedCache.projectionFor(kConversation);
    const auto *reopenedThread = reopenedProjection.state().thread(
        ProjectionState::threadIdFor(std::nullopt, kBlock));
    QVERIFY2(reopenedThread && reopenedThread->anchorPosition == replyThread->anchorPosition,
             "SQL projection recovery must retain the exact inline thread position");
    const auto reopenedAnchor = reopenedProjection.document().resolveAnchor(kBlock, replyThread->anchorPosition);
    QCOMPARE(reopenedAnchor, AnchorResolution{AnchorStatus::Detached});
    const auto reopenedBody = reopenedProjection.document().body(kBlock);
    QVERIFY2(reopenedBody && !reopenedBody->nodes().isEmpty() && reopenedBody->nodes().first().bold,
             "format span state must be reconstructed from canonical events after store restart");
    const Actor ada{QStringLiteral("ada@example.net")};
    const Actor bob{QStringLiteral("bob@example.net")};
    QVERIFY2(reopened.documentProducerClaimAllowed(kConversation, kBlock, 1, ada,
                                                   nextUpdateFromClaimedProducer),
             "replay must restore Ada's stream claim and counter high-water mark");
    QVERIFY2(!reopened.documentProducerClaimAllowed(kConversation, kBlock, 1, bob,
                                                    nextUpdateFromClaimedProducer),
             "restart must not permit rebinding a retained producer to Bob");
}

QTEST_GUILESS_MAIN(TestCollabTextDocument)
#include "tst_collabtext_document.moc"
