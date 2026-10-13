// SPDX-License-Identifier: GPL-3.0-or-later

#include "wave/EventSearchIndex.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/LocalTransport.h"

#include <QTemporaryDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace Wave;

namespace
{

bool submit(LocalTransport &transport, const ConversationId &conversation,
            const QList<Operation> &operations)
{
    QList<OperationOutcome> outcomes;
    const auto connection = QObject::connect(
        &transport, &WaveTransport::batchResolved, &transport,
        [&outcomes](const ConversationId &, const QString &,
                    const QList<OperationOutcome> &resolved) { outcomes = resolved; });
    transport.submit(OperationBatch::create(conversation, operations));
    QObject::disconnect(connection);
    bool applied = outcomes.size() == operations.size();
    for (qsizetype i = 0; i < outcomes.size(); ++i) {
        if (const auto *rejected = std::get_if<Rejected>(&outcomes.at(i))) {
            qWarning("operation %lld rejected: %s", static_cast<long long>(i + 1),
                     qPrintable(rejected->detail));
            applied = false;
        } else if (const auto *failed = std::get_if<Failed>(&outcomes.at(i))) {
            qWarning("operation %lld failed: %s", static_cast<long long>(i + 1),
                     qPrintable(failed->reason));
            applied = false;
        } else if (!std::holds_alternative<Applied>(outcomes.at(i))) {
            qWarning("operation %lld was refused", static_cast<long long>(i + 1));
            applied = false;
        }
    }
    return applied;
}

InsertBlock insert(const QString &id, const QString &body)
{
    InsertBlock operation;
    operation.block = BlockId{id};
    operation.parentThread = ThreadId{QStringLiteral("root")};
    operation.positionIntent = InsertIntent::end();
    operation.body = body;
    return operation;
}

QList<SearchResult> search(EventSearchIndex &index, const QString &query,
                           SearchScope scope = SearchScope::Both, int limit = 50,
                           QString cursor = {})
{
    QList<SearchResult> results;
    std::optional<SearchPage> page;
    QString error;
    index.search(SearchRequest{query, scope, limit, std::move(cursor)},
        [&results, &page, &error](std::optional<SearchPage> response, QString failure) {
            page = std::move(response);
            error = std::move(failure);
            if (page)
                results = page->results;
        });
    if (!error.isEmpty())
        qWarning("search error: %s", qPrintable(error));
    return results;
}

} // namespace

class SearchTests final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stageEightNormalizationVectorsAreExecutable()
    {
        QFile file(QString::fromUtf8(WAVE_STAGE8_FIXTURE_PATH));
        QVERIFY2(file.open(QIODevice::ReadOnly), "the Stage-8 fixture must be readable");
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
        QVERIFY2(parseError.error == QJsonParseError::NoError && document.isObject(),
                 "the Stage-8 fixture must be valid JSON");
        const QJsonArray vectors = document.object().value(QStringLiteral("search"))
                                       .toObject().value(QStringLiteral("normalization")).toArray();
        QVERIFY2(!vectors.isEmpty(), "the Stage-8 fixture must contain normalization vectors");
        for (const QJsonValue &value : vectors) {
            const QJsonObject vector = value.toObject();
            QCOMPARE(normalizeSearchText(vector.value(QStringLiteral("input")).toString()),
                     vector.value(QStringLiteral("normalized")).toString());
        }
    }

    void incrementalAndRebuiltIndexesAgreeAcrossCurrentAndHistory()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "search test needs an isolated event database");
        EventStore store(temporary.filePath(QStringLiteral("wave.db")));
        QVERIFY2(!store.open(), "search event store must open");
        LocalTransport transport(store);
        const Actor ada{QStringLiteral("ada@example.net")};
        transport.setActor(ada);
        const ConversationId conversation{
            QStringLiteral("10000000000000000000000000000001@example.net")};
        const ConversationId other{
            QStringLiteral("10000000000000000000000000000002@example.net")};
        QVERIFY2(submit(transport, conversation, {Operation{CreateConversation{
                     conversation, Host{QStringLiteral("example.net")},
                     QStringLiteral("Roadmap Café"), std::nullopt}}}),
                 "first conversation must be accepted");
        QVERIFY2(submit(transport, other, {Operation{CreateConversation{
                     other, Host{QStringLiteral("example.net")},
                     QStringLiteral("Other room"), std::nullopt}}}),
                 "second conversation must be accepted");

        const BlockId block{QStringLiteral("00000000-0000-4000-8000-000000000101")};
        QVERIFY2(submit(transport, conversation, {Operation{insert(
                     block.value, QStringLiteral("Straße ＡＢＣ historicalneedle"))}}),
                 "initial historical body must be accepted");
        const BlockId second{QStringLiteral("00000000-0000-4000-8000-000000000102")};
        QVERIFY2(submit(transport, other, {Operation{insert(
                     second.value, QStringLiteral("historicalneedle in another room"))}}),
                 "second historical body must be accepted");

        EventSearchIndex index(store, ada);
        const QList<SearchResult> normalized = search(index, QStringLiteral("  STRASSE\tＡＢＣ "),
                                                       SearchScope::Current);
        QCOMPARE(normalized.size(), 1);
        QCOMPARE(normalized.first().conversation, conversation);
        QCOMPARE(normalized.first().field, SearchField::Body);
        QVERIFY2(normalized.first().snippet.contains(QStringLiteral("strasse abc")),
                 "NFKC, full case-fold and whitespace normalization must be searchable");

        const auto historyHits = search(index, QStringLiteral("historicalneedle"),
                                        SearchScope::History);
        QCOMPARE(historyHits.size(), 2);
        QCOMPARE(historyHits.first().source, SearchSource::History);

        ReplaceBody replacement;
        replacement.block = block;
        replacement.expectedRevision = FirstRevision;
        replacement.body = QStringLiteral("currentneedle body");
        QVERIFY2(submit(transport, conversation, {Operation{replacement}}),
                 "replacement body must be accepted");
        const auto currentOld = search(index, QStringLiteral("historicalneedle"),
                                       SearchScope::Current);
        QCOMPARE(currentOld.size(), 1);
        QCOMPARE(currentOld.first().conversation, other);
        const auto currentNew = search(index, QStringLiteral("currentneedle"), SearchScope::Current);
        QCOMPARE(currentNew.size(), 1);
        QCOMPARE(currentNew.first().source, SearchSource::Current);
        const auto bothNew = search(index, QStringLiteral("currentneedle"), SearchScope::Both);
        QCOMPARE(bothNew.size(), 2);

        QVERIFY2(submit(transport, conversation, {Operation{SetDeleted{block, true}}}),
                 "soft deletion must be accepted");
        QCOMPARE(search(index, QStringLiteral("currentneedle"), SearchScope::Current).size(), 0);
        QCOMPARE(search(index, QStringLiteral("currentneedle"), SearchScope::History).size(), 1);

        EventSearchIndex rebuilt(store, ada);
        QVERIFY2(!rebuilt.rebuild(), "a fresh index must rebuild from accepted canonical history");
        QCOMPARE(search(index, QStringLiteral("currentneedle")),
                 search(rebuilt, QStringLiteral("currentneedle")));
        QCOMPARE(search(index, QStringLiteral("historicalneedle")),
                 search(rebuilt, QStringLiteral("historicalneedle")));
        QCOMPARE(search(index, QStringLiteral("roadmap café"), SearchScope::Current).size(), 1);
        QCOMPARE(search(index, QStringLiteral("roadmap café"), SearchScope::History).size(), 0);
    }

    void indexRebuildAfterStoreRestartMatchesThePreRestartPage()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "restart search test needs an isolated event database");
        const Actor actor{QStringLiteral("restart@example.net")};
        const ConversationId conversation{
            QStringLiteral("11000000000000000000000000000001@example.net")};
        const BlockId block{QStringLiteral("00000000-0000-4000-8000-000000000111")};
        QList<SearchResult> beforeRestart;
        {
            EventStore store(temporary.filePath(QStringLiteral("wave.db")));
            QVERIFY2(!store.open(), "the first search event store must open");
            LocalTransport transport(store);
            transport.setActor(actor);
            QVERIFY2(submit(transport, conversation, {Operation{CreateConversation{
                         conversation, Host{QStringLiteral("example.net")},
                         QStringLiteral("Restart search"), std::nullopt}},
                         Operation{insert(block.value, QStringLiteral("durable search body"))}}),
                     "the canonical search fixture must be accepted before restart");
            EventSearchIndex index(store, actor);
            beforeRestart = search(index, QStringLiteral("durable search"), SearchScope::Current);
            QCOMPARE(beforeRestart.size(), 1);
        }
        EventStore reopened(temporary.filePath(QStringLiteral("wave.db")));
        QVERIFY2(!reopened.open(), "the canonical log must reopen after process restart");
        EventSearchIndex rebuilt(reopened, actor);
        QVERIFY2(!rebuilt.rebuild(), "the disposable index must rebuild from the reopened log");
        QCOMPARE(search(rebuilt, QStringLiteral("durable search"), SearchScope::Current), beforeRestart);
    }

    void attachmentNamesPrivateChildrenAndRevocationAreScoped()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "search ACL test needs an isolated event database");
        EventStore store(temporary.filePath(QStringLiteral("wave.db")));
        QVERIFY2(!store.open(), "search ACL event store must open");
        AttachmentBlobStore blobs(temporary.filePath(QStringLiteral("attachments")));
        QVERIFY2(!blobs.open(), "search ACL blob store must open");
        LocalTransport transport(store);
        transport.setAttachmentBlobStore(&blobs);
        const Actor owner{QStringLiteral("owner@example.net")};
        const Actor carol{QStringLiteral("carol@example.net")};
        const Actor bob{QStringLiteral("bob@example.net")};
        transport.setActor(owner);
        const ConversationId parent{
            QStringLiteral("20000000000000000000000000000001@example.net")};
        QVERIFY2(submit(transport, parent, {Operation{CreateConversation{
                     parent, Host{QStringLiteral("example.net")},
                     QStringLiteral("Shared"), std::nullopt}},
                     Operation{AddParticipant{carol, Role::Participant}}}),
                 "shared parent and parent-only reader must be admitted");
        const BlockId anchor{QStringLiteral("00000000-0000-4000-8000-000000000201")};
        QVERIFY2(submit(transport, parent, {Operation{insert(anchor.value, QStringLiteral("anchor"))}}),
                 "parent anchor must be accepted");
        const ConversationId child{
            QStringLiteral("20000000000000000000000000000002@example.net")};
        QVERIFY2(submit(transport, child, {Operation{CreateConversation{
                     child, Host{QStringLiteral("example.net")}, QStringLiteral("Private"),
                     ConversationAnchor{parent, Anchor{anchor, Position::null()}}}},
                     Operation{AddParticipant{bob, Role::Participant}}}),
                 "private child and its initial member must be accepted");
        QVERIFY2(submit(transport, child, {Operation{insert(
                     QStringLiteral("00000000-0000-4000-8000-000000000202"),
                     QStringLiteral("private needle"))}}),
                 "private child body must be accepted after its invitation batch");

        const QByteArray bytes("attachment contents");
        const auto reference = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("launch-plan.txt"), bytes);
        QVERIFY2(reference.has_value(), "attachment reference metadata must be valid");
        QVERIFY2(!blobs.stage(*reference, bytes), "typed attachment bytes must stage before admission");
        TypedNode attachment;
        attachment.kind = TypedNodeKind::Attachment;
        attachment.attachment = *reference;
        const BlockId attachedBlock{QStringLiteral("00000000-0000-4000-8000-000000000203")};
        InsertBlock attachmentInsert = insert(attachedBlock.value,
            BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {attachment}).canonicalBody());
        attachmentInsert.bodyFormat = BodyFormat::waveBlocksJson();
        QVERIFY2(submit(transport, parent, {Operation{attachmentInsert}}),
                 "a typed attachment display name must be accepted for indexing");

        EventSearchIndex carolIndex(store, carol);
        QCOMPARE(search(carolIndex, QStringLiteral("launch-plan"), SearchScope::Current).size(), 1);
        QCOMPARE(search(carolIndex, QStringLiteral("private needle")).size(), 0);

        EventSearchIndex bobIndex(store, bob);
        QCOMPARE(search(bobIndex, QStringLiteral("private needle"), SearchScope::Current).size(), 1);
        const auto beforeRevocation = bobIndex.currentReadableSetFingerprint();
        QVERIFY2(beforeRevocation.has_value(), "the serializer boundary must capture current ACLs");
        SearchPage pendingPage;
        bobIndex.search(SearchRequest{QStringLiteral("private needle"), SearchScope::Current, 10, {}},
            [&pendingPage](std::optional<SearchPage> page, QString) {
                if (page)
                    pendingPage = std::move(*page);
            });
        QCOMPARE(pendingPage.results.size(), 1);
        transport.setActor(owner);
        QVERIFY2(submit(transport, child, {Operation{RemoveParticipant{bob}}}),
                 "owner must revoke the child's member");
        QVERIFY2(!bobIndex.reauthorize(pendingPage, *beforeRevocation),
                 "revocation between evaluation and serialization must reject the pending page");
        QVERIFY2(pendingPage.results.isEmpty() && !pendingPage.nextCursor,
                 "the rejected page must discard both its snippet and continuation cursor");
        QCOMPARE(search(bobIndex, QStringLiteral("private needle")).size(), 0);
    }

    void cursorIsOpaqueOrderedAndInvalidatedByAclChange()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "search cursor test needs an isolated event database");
        EventStore store(temporary.filePath(QStringLiteral("wave.db")));
        QVERIFY2(!store.open(), "search cursor event store must open");
        LocalTransport transport(store);
        const Actor owner{QStringLiteral("owner@example.net")};
        const Actor bob{QStringLiteral("bob@example.net")};
        transport.setActor(owner);
        QList<ConversationId> conversations;
        for (int i = 1; i <= 3; ++i) {
            const ConversationId conversation{QStringLiteral("3000000000000000000000000000000%1@example.net").arg(i)};
            conversations.append(conversation);
            const QList<Operation> create{
                Operation{CreateConversation{conversation, Host{QStringLiteral("example.net")},
                                             QStringLiteral("needle room %1").arg(i), std::nullopt}},
                Operation{AddParticipant{bob, Role::Participant}}};
            QVERIFY2(submit(transport, conversation, create),
                     "each cursor test conversation must be shared with its reader");
        }
        EventSearchIndex index(store, bob);
        std::optional<SearchPage> first;
        QString error;
        index.search(SearchRequest{QStringLiteral("needle"), SearchScope::Both, 1, {}},
            [&first, &error](std::optional<SearchPage> page, QString failure) {
                first = std::move(page);
                error = std::move(failure);
            });
        QVERIFY2(error.isEmpty() && first.has_value(), "the first result page must succeed");
        QCOMPARE(first->results.size(), 1);
        QVERIFY2(first->nextCursor.has_value(), "the first page must provide a continuation cursor");
        QVERIFY2(!first->nextCursor->contains(QStringLiteral("needle"))
                 && !first->nextCursor->contains(first->results.first().conversation.value),
                 "a continuation token must not expose query text or object identity");
        QCOMPARE(first->results.first().conversation, conversations.first());

        std::optional<SearchPage> second;
        index.search(SearchRequest{QStringLiteral("needle"), SearchScope::Both, 1,
                                   *first->nextCursor},
            [&second, &error](std::optional<SearchPage> page, QString failure) {
                second = std::move(page);
                error = std::move(failure);
            });
        QVERIFY2(error.isEmpty() && second.has_value(), "the second result page must succeed");
        QCOMPARE(second->results.first().conversation, conversations.at(1));

        transport.setActor(owner);
        QVERIFY2(submit(transport, conversations.first(), {Operation{RemoveParticipant{bob}}}),
                 "cursor fixture must revoke membership from one conversation");
        std::optional<SearchPage> stale;
        index.search(SearchRequest{QStringLiteral("needle"), SearchScope::Both, 1,
                                   *second->nextCursor},
            [&stale, &error](std::optional<SearchPage> page, QString failure) {
                stale = std::move(page);
                error = std::move(failure);
            });
        QVERIFY2(!stale.has_value() && !error.isEmpty(),
                 "a cursor must be invalid after the actor's readable set changes");
    }
};

QTEST_GUILESS_MAIN(SearchTests)
#include "tst_search.moc"
