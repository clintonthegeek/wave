// SPDX-License-Identifier: GPL-3.0-or-later

#include "wave/AttachmentBlobStore.h"
#include "wave/Document.h"
#include "wave/EventStore.h"
#include "wave/LocalTransport.h"
#include "wave/LogCache.h"
#include "wave/StoreConversationSource.h"
#include "wave/LocalStore.h"
#include "wave/StoreConversationSource.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#include "wave/wire/WebSocketTransport.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QWebSocket>
#include <QTest>

#include <functional>
#include <memory>

using namespace Wave;

class AttachmentTests final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stageEightConformanceFixtureIsExecutable()
    {
        QFile file(QString::fromUtf8(WAVE_STAGE8_FIXTURE_PATH));
        QVERIFY2(file.open(QIODevice::ReadOnly), "the Stage-8 conformance fixture must be readable");
        QJsonParseError parseError;
        const QJsonDocument fixture = QJsonDocument::fromJson(file.readAll(), &parseError);
        QVERIFY2(parseError.error == QJsonParseError::NoError && fixture.isObject(),
                 "the Stage-8 conformance fixture must be valid JSON");
        const QJsonObject attachments = fixture.object().value(QStringLiteral("attachments")).toObject();
        const QJsonObject valid = attachments.value(QStringLiteral("valid")).toObject();
        const auto parsed = AttachmentReference::create(
            valid.value(QStringLiteral("blob")).toString(),
            valid.value(QStringLiteral("media_type")).toString(),
            valid.value(QStringLiteral("size")).toInteger(),
            valid.value(QStringLiteral("name")).toString());
        QVERIFY2(parsed.has_value(), "the fixture's valid attachment must be accepted");
        QCOMPARE(parsed->digest(), QStringLiteral("sha256:b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9"));

        for (const QJsonValue &invalidValue : attachments.value(QStringLiteral("invalid")).toArray()) {
            const QJsonObject invalid = invalidValue.toObject();
            QJsonObject candidate = valid;
            for (auto it = invalid.begin(); it != invalid.end(); ++it) {
                if (it.key() != QStringLiteral("case"))
                    candidate.insert(it.key(), it.value());
            }
            const auto rejected = AttachmentReference::create(
                candidate.value(QStringLiteral("blob")).toString(),
                candidate.value(QStringLiteral("media_type")).toString(),
                candidate.value(QStringLiteral("size")).toInteger(),
                candidate.value(QStringLiteral("name")).toString());
            QVERIFY2(!rejected.has_value(),
                     qPrintable(QStringLiteral("fixture case %1 must be rejected").arg(
                         invalid.value(QStringLiteral("case")).toString())));
        }
    }

    void immutableBlobLifecycleAndOrphanCollection()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "temporary attachment directory must be available");
        AttachmentBlobStore store(temporary.path());
        QVERIFY2(!store.open(), "attachment directories must open");

        const QByteArray bytes("attachment bytes\0with binary",
                               sizeof("attachment bytes\0with binary") - 1);
        const auto reference = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("sample.bin"), bytes);
        QVERIFY2(reference.has_value(), "valid attachment metadata must produce a reference");
        QVERIFY2(!store.stage(*reference, bytes), "matching bytes must stage atomically");
        QVERIFY2(!store.promote(*reference), "verified staged bytes must promote");
        QCOMPARE(store.read(*reference), std::optional<QByteArray>(bytes));

        QString error;
        QVERIFY2(store.stage(*reference, QByteArray("wrong")).has_value(),
                 "bytes with a different size and digest must be rejected");
        const auto protectedCount = store.collectOrphans({reference->digest()},
            QDateTime::currentMSecsSinceEpoch() + AttachmentBlobStore::OrphanGraceMs + 1,
            &error);
        QVERIFY2(protectedCount.has_value(), qPrintable(error));
        QCOMPARE(*protectedCount, qsizetype{0});
        QCOMPARE(store.read(*reference), std::optional<QByteArray>(bytes));

        QFile corrupted(temporary.filePath(
            QStringLiteral("sha256/%1").arg(reference->digest().mid(7))));
        QVERIFY2(corrupted.open(QIODevice::WriteOnly | QIODevice::Truncate),
                 "the integrity test must alter the stored immutable bytes");
        QVERIFY2(corrupted.write("tampered") == qsizetype{8},
                 "the integrity test must write the altered bytes");
        corrupted.close();
        QVERIFY2(!corrupted.isOpen(), "the altered blob must be durably closed");
        QString integrityError;
        QVERIFY2(!store.read(*reference, &integrityError),
                 "a committed blob with altered bytes must fail closed");
        QVERIFY2(integrityError.contains(QStringLiteral("verification")),
                 "altered committed bytes must report an integrity failure");

        const auto collected = store.collectOrphans({},
            QDateTime::currentMSecsSinceEpoch() + AttachmentBlobStore::OrphanGraceMs + 1,
            &error);
        QVERIFY2(collected.has_value(), qPrintable(error));
        QCOMPARE(*collected, qsizetype{1});
        QVERIFY2(!store.read(*reference), "an old unreferenced blob must be collected");

        const QByteArray stagedBytes("unreferenced stage");
        const auto staged = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("staged.bin"), stagedBytes);
        QVERIFY(staged.has_value());
        QVERIFY2(!store.stage(*staged, stagedBytes), "a second blob must stage");
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        constexpr qint64 twentyThreeHoursMs = 23LL * 60 * 60 * 1000;
        constexpr qint64 twentyFiveHoursMs = 25LL * 60 * 60 * 1000;
        const auto tooYoung = store.collectOrphans({}, now + twentyThreeHoursMs, &error);
        QVERIFY2(tooYoung.has_value(), qPrintable(error));
        QCOMPARE(*tooYoung, qsizetype{0});
        const auto oldEnough = store.collectOrphans({}, now + twentyFiveHoursMs, &error);
        QVERIFY2(oldEnough.has_value(), qPrintable(error));
        QCOMPARE(*oldEnough, qsizetype{1});
    }

    void hostRequiresPromotedBytesAndHistoryRetainsReference()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "temporary attachment directory must be available");
        EventStore events(temporary.filePath(QStringLiteral("wave.db")));
        QVERIFY2(!events.open(), "event store must open");
        AttachmentBlobStore blobs(temporary.filePath(QStringLiteral("attachments")));
        QVERIFY2(!blobs.open(), "blob store must open");
        LocalTransport transport(events);
        const Actor actor{QStringLiteral("ada@example.net")};
        transport.setActor(actor);
        transport.setAttachmentBlobStore(&blobs);

        const ConversationId conversation{
            QStringLiteral("00000000000000000000000000000001@example.net")};
        CreateConversation create{conversation, Host{QStringLiteral("example.net")},
                                  QStringLiteral("Attachments"), std::nullopt};
        QList<OperationOutcome> outcomes;
        const auto capture = QObject::connect(
            &transport, &WaveTransport::batchResolved, &transport,
            [&outcomes](const ConversationId &, const QString &,
                        const QList<OperationOutcome> &resolved) { outcomes = resolved; });
        transport.submit(OperationBatch::create(conversation, {Operation{create}}));
        QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
                 "the conversation must be created before testing attachment admission");

        const QByteArray bytes("immutable attachment payload");
        const auto reference = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("payload.bin"), bytes);
        QVERIFY2(reference.has_value(), "attachment reference must be valid");
        TypedNode node;
        node.kind = TypedNodeKind::Attachment;
        node.attachment = *reference;
        const BlockBody body = BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {node});
        InsertBlock insert;
        insert.block = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000001")};
        insert.parentThread = ThreadId{QStringLiteral("root")};
        insert.positionIntent = InsertIntent::end();
        insert.body = body.canonicalBody();
        insert.bodyFormat = BodyFormat::waveBlocksJson();

        outcomes.clear();
        transport.submit(OperationBatch::create(conversation, {Operation{insert}}));
        QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Rejected>(outcomes.first()),
                 "a typed reference without staged bytes must not append");
        QCOMPARE(events.lastSeq(conversation).value, qint64{1});
        QVERIFY2(!blobs.stage(*reference, bytes), "matching bytes must stage");

        outcomes.clear();
        transport.submit(OperationBatch::create(conversation, {Operation{insert}}));
        QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
                 "a reference with verified staged bytes must be admitted");
        QVERIFY2(events.conversationReferencesAttachment(conversation, reference->digest()),
                 "accepted history must prove the exact digest reference");
        QCOMPARE(blobs.read(*reference), std::optional<QByteArray>(bytes));

        outcomes.clear();
        transport.submit(OperationBatch::create(conversation,
            {Operation{SetDeleted{insert.block, true}}}));
        QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
                 "soft deletion must remain an ordinary invertible event");
        QVERIFY2(events.conversationReferencesAttachment(conversation, reference->digest()),
                 "soft deletion must not erase the historical attachment reference");
        QCOMPARE(blobs.read(*reference), std::optional<QByteArray>(bytes));

        QObject::disconnect(capture);
    }

    void protocolThreeStageEightSharedConsumerWorkflow()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "temporary attachment directory must be available");
        EventStore events(temporary.filePath(QStringLiteral("wave.db")));
        QVERIFY2(!events.open(), "event store must open");
        AttachmentBlobStore blobs(temporary.filePath(QStringLiteral("attachments")));
        QVERIFY2(!blobs.open(), "blob store must open");
        Server::UserStore users(temporary.path());
        QVERIFY2(!users.open(), "user store must open");
        const Actor owner{QStringLiteral("owner@waves.local")};
        const Actor member{QStringLiteral("member@waves.local")};
        const Actor reader{QStringLiteral("reader@waves.local")};
        const Actor outsider{QStringLiteral("outsider@waves.local")};
        QVERIFY(users.createUser(owner, QStringLiteral("Owner"), QStringLiteral("owner-pass")));
        QVERIFY(users.createUser(member, QStringLiteral("Member"), QStringLiteral("member-pass")));
        QVERIFY(users.createUser(reader, QStringLiteral("Reader"), QStringLiteral("reader-pass")));
        QVERIFY(users.createUser(outsider, QStringLiteral("Outsider"), QStringLiteral("outsider-pass")));

        LocalTransport host(events);
        host.setAttachmentBlobStore(&blobs);
        Server::SocketServer server(events, users, host);
        server.setAttachmentBlobStore(&blobs);
        quint16 port = 0;
        QVERIFY2(!server.listen(0, &port), "test WebSocket server must bind an ephemeral port");
        QVERIFY(port != 0);
        const QUrl url(QStringLiteral("ws://127.0.0.1:%1").arg(port));

        const auto waitFor = [](const std::function<bool()> &predicate) {
            QElapsedTimer timer;
            timer.start();
            while (!predicate()) {
                if (timer.elapsed() > 5000)
                    return false;
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            }
            return true;
        };
        const auto login = [url, &waitFor](const Actor &actor, const QString &password) {
            auto *client = new Wire::WebSocketTransport(url);
            client->setCredentials(actor, password);
            client->connectToHost();
            if (!waitFor([client] { return client->connectionState() == ConnectionState::Online; })) {
                delete client;
                return static_cast<Wire::WebSocketTransport *>(nullptr);
            }
            return client;
        };
        std::unique_ptr<Wire::WebSocketTransport> ownerClient(
            login(owner, QStringLiteral("owner-pass")));
        QVERIFY2(ownerClient, "valid owner credentials must create an authenticated session");
        const ConversationId conversation{QStringLiteral("%1@waves.local")
            .arg(QStringLiteral("a").repeated(32))};

        const QByteArray bytes("payload from authenticated client\0with binary",
                               sizeof("payload from authenticated client\0with binary") - 1);
        QList<OperationOutcome> outcomes;
        QObject::connect(ownerClient.get(), &WaveTransport::batchResolved, ownerClient.get(),
            [&outcomes](const ConversationId &, const QString &,
                        const QList<OperationOutcome> &resolved) { outcomes = resolved; });
        CreateConversation create{conversation, Host{QStringLiteral("waves.local")},
                                  QStringLiteral("Attachment socket"), std::nullopt};
        ownerClient->submit(OperationBatch::create(conversation, {Operation{create}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "create result must reach its client");
        QVERIFY(std::holds_alternative<Applied>(outcomes.first()));

        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation,
            {Operation{AddParticipant{member, Role::Participant}},
             Operation{AddParticipant{reader, Role::Reader}}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 2; }), "membership grants must be resolved");
        QVERIFY(std::holds_alternative<Applied>(outcomes.at(0)));
        QVERIFY(std::holds_alternative<Applied>(outcomes.at(1)));

        std::unique_ptr<Wire::WebSocketTransport> readerClient(
            login(reader, QStringLiteral("reader-pass")));
        QVERIFY2(readerClient, "reader role must authenticate");
        QString readerUploadError;
        std::optional<AttachmentReference> readerUpload;
        readerClient->uploadAttachment(conversation, QStringLiteral("application/octet-stream"),
            QStringLiteral("payload.bin"), bytes,
            [&readerUpload, &readerUploadError](std::optional<AttachmentReference> reference,
                                                QString error) {
                readerUpload = std::move(reference);
                readerUploadError = std::move(error);
            });
        QVERIFY2(waitFor([&] { return !readerUploadError.isEmpty(); }),
                 "a read-only member must not upload bytes");
        QVERIFY(!readerUpload.has_value());

        std::optional<AttachmentReference> uploaded;
        QString uploadError;
        ownerClient->uploadAttachment(conversation, QStringLiteral("application/octet-stream"),
            QStringLiteral("payload.bin"), bytes,
            [&uploaded, &uploadError](std::optional<AttachmentReference> reference, QString error) {
                uploaded = std::move(reference);
                uploadError = std::move(error);
            });
        QVERIFY2(waitFor([&] { return uploaded.has_value() || !uploadError.isEmpty(); }),
                 "upload must receive a terminal result");
        QVERIFY2(uploaded.has_value(), qPrintable(uploadError));

        TypedNode node;
        node.kind = TypedNodeKind::Attachment;
        node.attachment = *uploaded;
        const BlockBody body = BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {node});
        InsertBlock insert;
        insert.block = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000001")};
        insert.parentThread = ThreadId{QStringLiteral("root")};
        insert.positionIntent = InsertIntent::end();
        insert.body = body.canonicalBody();
        insert.bodyFormat = BodyFormat::waveBlocksJson();
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation, {Operation{insert}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "attachment reference must be resolved");
        QVERIFY2(std::holds_alternative<Applied>(outcomes.first()),
                 "verified staged bytes must permit the reference event");

        std::unique_ptr<Wire::WebSocketTransport> memberClient(
            login(member, QStringLiteral("member-pass")));
        QVERIFY2(memberClient, "granted member must authenticate");
        QObject::connect(memberClient.get(), &WaveTransport::batchResolved, memberClient.get(),
            [&outcomes](const ConversationId &, const QString &,
                        const QList<OperationOutcome> &resolved) { outcomes = resolved; });
        std::optional<QByteArray> downloaded;
        QString downloadError;
        memberClient->downloadAttachment(conversation, uploaded->digest(),
            [&downloaded, &downloadError](std::optional<QByteArray> data, QString error) {
                downloaded = std::move(data);
                downloadError = std::move(error);
            });
        QVERIFY2(waitFor([&] { return downloaded.has_value() || !downloadError.isEmpty(); }),
                 "authorized download must receive a terminal result");
        QVERIFY2(downloaded.has_value(), qPrintable(downloadError));
        QCOMPARE(*downloaded, bytes);

        // Keep the remaining Stage-8 features in this same live conversation:
        // the release gate must exercise the consumer boundary as a whole.
        const BlockId historyBlock{QStringLiteral("00000000-0000-4000-8000-000000000002")};
        InsertBlock historical;
        historical.block = historyBlock;
        historical.parentThread = ThreadId{QStringLiteral("root")};
        historical.positionIntent = InsertIntent::end();
        historical.body = QStringLiteral("stageeighthistoricalneedle");
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation, {Operation{historical}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "historical search seed must resolve");
        QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), "search seed must be accepted");
        ReplaceBody edit{historyBlock, FirstRevision, QStringLiteral("stageeightcurrentneedle")};
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation, {Operation{edit}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "search edit must resolve");
        QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), "search edit must be accepted");
        auto remoteSearch = [&](Wire::WebSocketTransport &client, const QString &query,
                                SearchScope scope) {
            std::optional<SearchPage> page;
            QString error;
            client.search(SearchRequest{query, scope, 10, {}},
                [&page, &error](std::optional<SearchPage> result, QString failure) {
                    page = std::move(result);
                    error = std::move(failure);
                });
            if (!waitFor([&] { return page.has_value() || !error.isEmpty(); }))
                return QList<SearchResult>{};
            return page ? page->results : QList<SearchResult>{};
        };
        QVERIFY2(!remoteSearch(*memberClient, QStringLiteral("stageeightcurrentneedle"),
                               SearchScope::Current).isEmpty(),
                 "an authenticated consumer must search current content");
        QVERIFY2(!remoteSearch(*memberClient, QStringLiteral("stageeighthistoricalneedle"),
                               SearchScope::History).isEmpty(),
                 "an authenticated consumer must search prior revisions");

        const BlockId checklistBlock{QStringLiteral("00000000-0000-4000-8000-000000000003")};
        InsertBlock checklist;
        checklist.block = checklistBlock;
        checklist.parentThread = ThreadId{QStringLiteral("root")};
        checklist.positionIntent = InsertIntent::end();
        checklist.bodyFormat = BodyFormat::waveBlocksJson();
        checklist.body = QStringLiteral("[{\"type\":\"gadget\",\"version\":1,\"app\":\"checklist/v1\",\"label\":\"Release\",\"items\":[{\"id\":\"11111111111111111111111111111111\",\"text\":\"Ship\",\"checked\":false}]}]");
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation, {Operation{checklist}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "typed checklist must resolve");
        QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), "typed checklist must be accepted");
        ReplaceBody checked{checklistBlock, FirstRevision,
            QStringLiteral("[{\"type\":\"gadget\",\"version\":1,\"app\":\"checklist/v1\",\"label\":\"Release\",\"items\":[{\"id\":\"11111111111111111111111111111111\",\"text\":\"Ship\",\"checked\":true}]}]"),
            BodyFormat::waveBlocksJson()};
        outcomes.clear();
        memberClient->submit(OperationBatch::create(conversation, {Operation{checked}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "member checklist update must resolve");
        QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), "member checklist update must be accepted");

        const Actor robot{QStringLiteral("robot@waves.local")};
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation,
            {Operation{AddParticipant{robot, Role::Participant}}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "robot membership event must resolve");
        const auto credential = users.issueRobotCredential(
            robot, {conversation}, {OperationType::InsertBlock});
        QVERIFY2(credential.has_value(), qPrintable(users.lastError()));
        Wire::WebSocketTransport robotClient(url);
        robotClient.setRobotCredentials(credential->id, credential->secret);
        robotClient.connectToHost();
        QVERIFY2(waitFor([&] { return robotClient.connectionState() == ConnectionState::Online; }),
                 "production protocol-3 robot authentication must succeed");
        QObject::connect(&robotClient, &WaveTransport::batchResolved, &robotClient,
            [&outcomes](const ConversationId &, const QString &,
                        const QList<OperationOutcome> &resolved) { outcomes = resolved; });
        InsertBlock contribution;
        contribution.block = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000004")};
        contribution.parentThread = ThreadId{QStringLiteral("root")};
        contribution.positionIntent = InsertIntent::end();
        contribution.body = QStringLiteral("robot contribution");
        outcomes.clear();
        robotClient.submit(OperationBatch::create(conversation, {Operation{contribution}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "scoped robot contribution must resolve");
        QVERIFY2(std::holds_alternative<Applied>(outcomes.first()), "scoped robot contribution must be accepted");

        const Actor carol{QStringLiteral("carol@waves.local")};
        QVERIFY(users.createUser(carol, QStringLiteral("Carol"), QStringLiteral("carol-pass")));
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation,
            {Operation{AddParticipant{carol, Role::Participant}}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "parent-only reader membership must resolve");
        const ConversationId child{QStringLiteral("11111111111111111111111111111111@waves.local")};
        CreateConversation privateChild{child, Host{QStringLiteral("waves.local")},
            QStringLiteral("Private"), ConversationAnchor{conversation, Anchor{historyBlock, Position::null()}}};
        outcomes.clear();
        ownerClient->submit(OperationBatch::create(child,
            {Operation{privateChild}, Operation{AddParticipant{member, Role::Participant}}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 2; }), "private child invitation must resolve");
        QVERIFY(std::holds_alternative<Applied>(outcomes.at(0)));
        QVERIFY(std::holds_alternative<Applied>(outcomes.at(1)));
        InsertBlock secret;
        secret.block = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000005")};
        secret.parentThread = ThreadId{QStringLiteral("root")};
        secret.positionIntent = InsertIntent::end();
        secret.body = QStringLiteral("stageeightprivatechildneedle");
        outcomes.clear();
        memberClient->submit(OperationBatch::create(child, {Operation{secret}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "private child content must resolve");
        QVERIFY(std::holds_alternative<Applied>(outcomes.first()));
        Wire::WebSocketTransport carolClient(url);
        carolClient.setCredentials(carol, QStringLiteral("carol-pass"));
        carolClient.connectToHost();
        QVERIFY2(waitFor([&] { return carolClient.connectionState() == ConnectionState::Online; }),
                 "parent-only consumer must authenticate");
        QVERIFY2(remoteSearch(carolClient, QStringLiteral("stageeightprivatechildneedle"),
                              SearchScope::Both).isEmpty(),
                 "parent-only consumer must not search private-child content");

        LocalStore local(temporary.path());
        QVERIFY2(!local.open(), "semantic playback local state must open");
        LogCache cache(events);
        StoreConversationSource source(events, &cache, memberClient.get(), local);
        source.setActor(member);
        QVERIFY2(source.nextSemanticEvent(conversation, NoSeq, SemanticEventKind::Edit).has_value(),
                 "consumer semantic navigation must find the shared edit");

        QList<Event> replayed;
        QObject::connect(memberClient.get(), &WaveTransport::operationsDelivered,
                         memberClient.get(),
            [&replayed](const ConversationId &, Seq, Seq, const QList<Event> &batch) {
                replayed.append(batch);
            });
        memberClient->requestOperations(conversation, NoSeq);
        QVERIFY2(waitFor([&] { return !replayed.isEmpty(); }),
                 "a second consumer must replay the shared conversation history");
        bool replayContainsAttachment = false;
        for (const Event &event : replayed) {
            if (const auto *inserted = std::get_if<InsertBlock>(&event.operation);
                inserted && inserted->block == insert.block)
                replayContainsAttachment = inserted->body.contains(uploaded->digest());
        }
        QVERIFY2(replayContainsAttachment,
                 "history replay must retain the typed attachment reference");

        outcomes.clear();
        ownerClient->submit(OperationBatch::create(conversation,
            {Operation{RemoveParticipant{member}}}));
        QVERIFY2(waitFor([&] { return outcomes.size() == 1; }), "membership revocation must resolve");
        QVERIFY(std::holds_alternative<Applied>(outcomes.first()));
        QString revokedError;
        memberClient->downloadAttachment(conversation, uploaded->digest(),
            [&revokedError](std::optional<QByteArray>, QString error) { revokedError = error; });
        QVERIFY2(waitFor([&] { return !revokedError.isEmpty(); }),
                 "a revoked member must lose access to later downloads");

        std::unique_ptr<Wire::WebSocketTransport> outsiderClient(
            login(outsider, QStringLiteral("outsider-pass")));
        QVERIFY2(outsiderClient, "outsider must authenticate without conversation membership");
        QString referencedError;
        outsiderClient->downloadAttachment(conversation, uploaded->digest(),
            [&referencedError](std::optional<QByteArray>, QString error) { referencedError = error; });
        QVERIFY2(waitFor([&] { return !referencedError.isEmpty(); }), "referenced digest must be refused");
        QString missingError;
        outsiderClient->downloadAttachment(conversation,
            QStringLiteral("sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
            [&missingError](std::optional<QByteArray>, QString error) { missingError = error; });
        QVERIFY2(waitFor([&] { return !missingError.isEmpty(); }), "missing digest must also be refused");
        QCOMPARE(referencedError, missingError);
    }

    void eventReplayRetainsBytesAcrossRestartAndDeletion()
    {
        QTemporaryDir temporary;
        QVERIFY2(temporary.isValid(), "temporary attachment directory must be available");
        const QString eventPath = temporary.filePath(QStringLiteral("wave.db"));
        const QString blobPath = temporary.filePath(QStringLiteral("attachments"));
        const ConversationId conversation{
            QStringLiteral("00000000000000000000000000000002@example.net")};
        const Actor actor{QStringLiteral("ada@example.net")};
        const QByteArray bytes("durable replay payload");
        const auto reference = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("replay.bin"), bytes);
        QVERIFY(reference.has_value());
        const BlockId block{QStringLiteral("00000000-0000-4000-8000-000000000002")};
        const Seq attachmentSeq{2};

        {
            EventStore events(eventPath);
            QVERIFY2(!events.open(), "event store must open before writing replay fixture");
            AttachmentBlobStore blobs(blobPath);
            QVERIFY2(!blobs.open(), "blob store must open before writing replay fixture");
            LocalTransport transport(events);
            transport.setActor(actor);
            transport.setAttachmentBlobStore(&blobs);
            QList<OperationOutcome> outcomes;
            QObject::connect(&transport, &WaveTransport::batchResolved, &transport,
                [&outcomes](const ConversationId &, const QString &,
                            const QList<OperationOutcome> &resolved) { outcomes = resolved; });
            const CreateConversation create{conversation, Host{QStringLiteral("example.net")},
                                            QStringLiteral("Replay"), std::nullopt};
            transport.submit(OperationBatch::create(conversation, {Operation{create}}));
            QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
                     "fixture conversation must be accepted");
            QVERIFY2(!blobs.stage(*reference, bytes), "reference bytes must stage");

            TypedNode node;
            node.kind = TypedNodeKind::Attachment;
            node.attachment = *reference;
            const BlockBody body = BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {node});
            InsertBlock insert;
            insert.block = block;
            insert.parentThread = ThreadId{QStringLiteral("root")};
            insert.positionIntent = InsertIntent::end();
            insert.body = body.canonicalBody();
            insert.bodyFormat = BodyFormat::waveBlocksJson();
            outcomes.clear();
            transport.submit(OperationBatch::create(conversation, {Operation{insert}}));
            QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
                     "typed attachment event must be committed");
            outcomes.clear();
            transport.submit(OperationBatch::create(conversation,
                {Operation{SetDeleted{block, true}}}));
            QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
                     "soft deletion must be committed after the attachment event");
        }

        EventStore reopened(eventPath);
        QVERIFY2(!reopened.open(), "event store must rebuild after restart");
        AttachmentBlobStore reopenedBlobs(blobPath);
        QVERIFY2(!reopenedBlobs.open(), "blob store must reopen after restart");
        const auto beforeDelete = ConversationProjection::replayTo(
            reopened, conversation, attachmentSeq);
        const BlockProjection *liveBlock = beforeDelete.block(block);
        QVERIFY2(liveBlock != nullptr, "playback at the attachment sequence must contain the block");
        QVERIFY(!liveBlock->deleted);
        QCOMPARE(liveBlock->bodyFormat, BodyFormat::waveBlocksJson());
        QVERIFY2(reopened.conversationReferencesAttachment(conversation, reference->digest()),
                 "replayed history must retain its attachment reference after soft deletion");
        const auto retainedDigests = reopened.referencedAttachmentDigests();
        QVERIFY2(retainedDigests.has_value(), "accepted history must be scannable for orphan collection");
        QVERIFY2(retainedDigests->contains(reference->digest()),
                 "startup orphan collection must see the historical reference");
        QCOMPARE(reopenedBlobs.read(*reference), std::optional<QByteArray>(bytes));
        LocalStore local(temporary.path());
        QVERIFY2(!local.open(), "device-local read state must open for the consumer source");
        StoreConversationSource source(reopened, nullptr, nullptr, local);
        source.setActor(actor);
        const auto view = source.conversation(conversation, attachmentSeq);
        QVERIFY2(view.has_value(), "authorized consumer source must render replayed conversation state");
        const BlockSummary *summary = nullptr;
        for (const ThreadSummary &thread : view->threads) {
            for (const BlockSummary &candidate : thread.blocks) {
                if (candidate.id == block)
                    summary = &candidate;
            }
        }
        QVERIFY2(summary != nullptr, "historical consumer view must include the attachment block");
        QCOMPARE(summary->attachments, QList<AttachmentReference>{*reference});
        QVERIFY2(!summary->body.contains(QStringLiteral("sha256:")),
                 "consumer text must not expose the canonical JSON reference as body text");
        const auto atHead = ConversationProjection::replayTo(
            reopened, conversation, reopened.lastSeq(conversation));
        const BlockProjection *deletedBlock = atHead.block(block);
        QVERIFY2(deletedBlock != nullptr && deletedBlock->deleted,
                 "head replay must retain the soft-deleted attachment block");
        const auto currentView = source.conversation(conversation);
        QVERIFY2(currentView.has_value(), "authorized consumer source must render current state");
        bool currentViewContainsDeleted = false;
        for (const ThreadSummary &thread : currentView->threads) {
            for (const BlockSummary &candidate : thread.blocks)
                currentViewContainsDeleted |= candidate.id == block;
        }
        QVERIFY2(!currentViewContainsDeleted,
                 "current consumer view must discard an unanchored empty thread per the read model");
        QCOMPARE(reopenedBlobs.read(*reference), std::optional<QByteArray>(bytes));
    }
};

QTEST_GUILESS_MAIN(AttachmentTests)
#include "tst_attachments.moc"
