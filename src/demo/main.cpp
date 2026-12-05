// SPDX-License-Identifier: GPL-3.0-or-later
// Local-only composition root. The two providers share no stores or transports.
#include "LocalXmpp.h"
#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/LocalTransport.h"
#include "wave/LocalStore.h"
#include "wave/LogCache.h"
#include "wave/collabtext/DurableIdentityAllocator.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/server/UserStore.h"
#include "wave/server/SocketServer.h"
#include "wave/server/ProviderServiceServer.h"
#include "wave/server/ProviderReplicaSync.h"
#include "wave/wire/WebSocketTransport.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QEventLoop>
#include <QTimer>
#include <QTemporaryDir>
#include <QSslKey>
#include <QTextStream>
#include <QUuid>
#include <stdexcept>

using namespace Wave;
namespace {
const ConversationId shared{QStringLiteral("11111111111111111111111111111111@alpha.localhost")};
const ConversationId child{QStringLiteral("22222222222222222222222222222222@alpha.localhost")};
const BlockId first{QStringLiteral("00000000-4000-4000-8000-000000000001")};
const Actor alice{QStringLiteral("alice@alpha.localhost")};
const Actor bob{QStringLiteral("bob@beta.localhost")};
const Actor carol{QStringLiteral("carol@alpha.localhost")};
void require(bool ok, const QString &reason) {
    if (!ok) throw std::runtime_error((reason.isEmpty() ? QStringLiteral("Demo setup failed (no diagnostic)") : reason).toStdString());
}
void check(const std::optional<Failed> &failure) {
    if (failure) throw std::runtime_error(failure->reason.toStdString());
}
bool until(const std::function<bool()> &ready, int timeout = 30000) {
    if (ready()) return true;
    QEventLoop loop;
    QTimer poll, deadline;
    poll.setInterval(20);
    deadline.setSingleShot(true);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start(); deadline.start(timeout); loop.exec();
    return ready();
}
Wave::CollabTextAdapter::WriterIdentityFactory writerIdentityFactory(Wave::LocalStore &state)
{
    return [&state](const Wave::ConversationId &conversation,
                    const Wave::BlockId &block,
                    std::uint64_t epoch) -> CollabText::Crdt::SharedIdentityAllocator {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        auto identityResult = state.documentProducerIdentity(stream);
        const auto *identity = std::get_if<Wave::DocumentProducerIdentity>(&identityResult);
        if (!identity)
            return {};
        const QByteArray actorId = identity->actorId;
        const auto nextCounter = identity->nextCounter;
        auto reserve = [&state, stream](std::uint64_t count)
            -> Wave::CollabTextAdapter::DurableReserveResult {
            auto result = state.reserveDocumentProducer(stream, count);
            if (const auto *range = std::get_if<Wave::ProducerReservation>(&result))
                return Wave::CollabTextAdapter::DurableCounterRange{range->actorId,
                                                                    range->firstCounter,
                                                                    range->count};
            return Wave::CollabTextAdapter::DurableAllocatorFailure{
                std::get<Wave::Failed>(result).reason};
        };
        auto observe = [&state, stream, actorId](std::uint64_t counter) -> std::optional<QString> {
            if (const auto failure = state.observeDocumentProducerCounter(stream, actorId, counter))
                return failure->reason;
            return std::nullopt;
        };
        QString error;
        return Wave::CollabTextAdapter::DurableIdentityAllocator::create(
            actorId, nextCounter, std::move(reserve), std::move(observe), error);
    };
}


struct Provider {
    QString domain, path, certPath, keyPath;
    QList<QSslCertificate> certs;
    QSslKey key;
    LocalPasswordChecker passwords;
    QXmppServer xmppServer;
    EventStore store;
    LocalStore producers;
    AttachmentBlobStore blobs;
    LocalTransport transport;
    Server::UserStore users;
    std::unique_ptr<Server::ProviderXmppControl> control;
    std::unique_ptr<Server::ProviderServiceServer> service;
    std::unique_ptr<Server::ProviderReplicaSync> sync;
    std::unique_ptr<Server::SocketServer> socket;
    quint16 wsPort = 0;
    Provider(QString root, QString name)
        : domain(std::move(name)), path(root + '/' + domain), passwords(domain),
          store(path + QStringLiteral("/wave.db")), producers(path + QStringLiteral("/document-producers")), blobs(path + QStringLiteral("/attachments")),
          transport(store), users(path) {
        require(QDir().mkpath(path), QStringLiteral("Cannot create provider directory"));
        QString error;
        require(makeIdentity(path, domain, &certPath, &keyPath, &error), error);
        certs = QSslCertificate::fromPath(certPath);
        QFile file(keyPath);
        require(file.open(QIODevice::ReadOnly), file.errorString());
        key = QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem, QSsl::PrivateKey);
        store.setDocumentFactory([](const ConversationId &id) {
            return std::make_unique<CollabTextAdapter::CollabTextDocument>(id, 1);
        });
        require(QDir().mkpath(path + QStringLiteral("/document-producers")), QStringLiteral("Cannot create producer directory"));
        check(producers.open());
        const auto identity = writerIdentityFactory(producers);
        store.setHostDocumentFactory([this, identity](const ConversationId &id) {
            const CollabTextAdapter::LocalHistoryLoad load = [this](const ConversationId &conversation,
                const BlockId &block, std::uint64_t epoch, QByteArray &snapshot, QString &error) {
                auto result = producers.documentLocalHistory(DocumentStream{conversation, block,
                    DocumentPrimitive::Text, static_cast<qint64>(epoch)});
                if (const auto *failure = std::get_if<Failed>(&result)) { error = failure->reason; return false; }
                snapshot = std::get<QByteArray>(result); return true;
            };
            const CollabTextAdapter::LocalHistorySave save = [this](const ConversationId &conversation,
                const BlockId &block, std::uint64_t epoch, const QByteArray &snapshot, QString &error) {
                if (const auto failure = producers.saveDocumentLocalHistory(DocumentStream{conversation, block,
                    DocumentPrimitive::Text, static_cast<qint64>(epoch)}, snapshot)) {
                    error = failure->reason; return false;
                }
                return true;
            };
            return std::make_unique<CollabTextAdapter::CollabTextDocument>(id, 1, identity, load, save);
        });
        check(store.open()); check(blobs.open()); check(users.open());
        transport.setAttachmentBlobStore(&blobs);
        xmppServer.setDomain(domain);
        xmppServer.setLocalCertificate(certPath); xmppServer.setPrivateKey(keyPath);
        xmppServer.setPasswordChecker(&passwords);
        require(xmppServer.listenForClients(QHostAddress::LocalHost, 0)
                    && xmppServer.listenForServers(QHostAddress::LocalHost, 0),
                QStringLiteral("Cannot start local XMPP listeners"));
    }
    ~Provider() { if (control) control->stop(); xmppServer.close(); }
    void start(Provider &peer) {
        // Select a dynamic service port before advertising the endpoint.
        QTcpServer probe;
        require(probe.listen(QHostAddress::LocalHost, 0), probe.errorString());
        const auto port = probe.serverPort(); probe.close();
        control = std::make_unique<Server::ProviderXmppControl>(Host{domain},
            QUrl(QStringLiteral("https://127.0.0.1:%1/wave").arg(port)),
            QStringLiteral("test-only-provider-password"), QStringLiteral("127.0.0.1"),
            listenerPort(xmppServer, 0), certs);
        require(!control->configurationError(), QStringLiteral("Invalid provider configuration"));
        require(control->trustProvider(peer.domain), QStringLiteral("Cannot establish demo trust"));
        service = std::make_unique<Server::ProviderServiceServer>(store, transport, Host{domain},
            control->trustPolicy(), QStringLiteral("/wave"));
        service->setAttachmentBlobStore(&blobs);
        check(service->listen(port, certs.first(), key, peer.certs, nullptr, QHostAddress::LocalHost));
        sync = std::make_unique<Server::ProviderReplicaSync>(Host{domain}, store, *control,
            certs.first(), key, peer.certs, 2000);
        sync->setAttachmentBlobStore(&blobs);
        socket = std::make_unique<Server::SocketServer>(store, users, transport, domain);
        socket->setAttachmentBlobStore(&blobs);
        socket->setProviderXmppControl(control.get()); socket->setProviderReplicaSync(sync.get());
        check(socket->listen(0, &wsPort));
        QObject::connect(sync.get(), &Server::ProviderReplicaSync::syncFailed, sync.get(),
            [](const ConversationId &, const QString &detail) { qWarning().noquote() << detail; });
        control->start();
    }
    void submit(const Actor &actor, const ConversationId &id, const QList<Operation> &operations) {
        transport.setActor(actor);
        QList<OperationOutcome> results;
        QObject guard;
        QObject::connect(&transport, &WaveTransport::batchResolved, &guard,
            [&](const ConversationId &, const QString &, const QList<OperationOutcome> &outcomes) {
                results = outcomes;
            });
        transport.submit(OperationBatch::create(id, operations));
        require(results.size() == operations.size(), QStringLiteral("Seed batch did not resolve"));
        for (const auto &result : results) {
            if (const auto *rejected = std::get_if<Rejected>(&result); rejected && rejected->reason != Rejected::Reason::BatchAborted)
                throw std::runtime_error((rejectionReasonId(rejected->reason) + ": " + rejected->detail).toStdString());
            if (const auto *failed = std::get_if<Failed>(&result))
                throw std::runtime_error(failed->reason.toStdString());
            require(!std::holds_alternative<Refusal>(result), QStringLiteral("Seed operation was refused"));
        }
        for (const auto &result : results)
            require(std::holds_alternative<Applied>(result), QStringLiteral("Seed batch was aborted"));
    }
};
InsertBlock paragraph(const QString &id, const QString &body) {
    InsertBlock block;
    block.block = BlockId{id}; block.parentThread = ThreadId{QStringLiteral("root")};
    block.body = body;
    return block;
}
void seed(Provider &alpha, Provider &beta) {
    require(alpha.users.createUser(alice, QStringLiteral("Alice"), QStringLiteral("demo-alice")).has_value(),
            QStringLiteral("Cannot create Alice"));
    require(alpha.users.createUser(carol, QStringLiteral("Carol"), QStringLiteral("demo-carol")).has_value(),
            QStringLiteral("Cannot create Carol"));
    require(beta.users.createUser(bob, QStringLiteral("Bob"), QStringLiteral("demo-bob")).has_value(),
            QStringLiteral("Cannot create Bob"));
    if (alpha.store.committedSeq(shared).value == 0) {
        auto intro = paragraph(first.value, QStringLiteral("Welcome to Wave. Alice hosts this shared document; Bob reads and edits it through another provider."));
        auto plan = paragraph(QStringLiteral("00000000-4000-4000-8000-000000000002"),
                              QStringLiteral("The picnic is on Saturday. Edit this paragraph in either window."));
        auto checklist = paragraph(QStringLiteral("00000000-4000-4000-8000-000000000003"),
            QStringLiteral(R"([{"type":"gadget","version":1,"app":"checklist/v1","label":"Try the demo","items":[{"id":"11111111111111111111111111111111","text":"Edit a shared paragraph","checked":false},{"id":"22222222222222222222222222222222","text":"Reply inline and explore playback","checked":false}]}])"));
        checklist.bodyFormat = BodyFormat::waveBlocksJson();
        alpha.submit(alice, shared, {CreateConversation{shared, Host{alpha.domain}, QStringLiteral("Welcome — shared across providers"), std::nullopt},
            AddParticipant{bob, Role::Participant}, AddParticipant{carol, Role::Participant}, intro, plan, checklist});
        ConversationWriter writer(&alpha.transport); writer.setActor(alice);
        require(writer.appendReply(shared, first, QStringLiteral("This is an inline reply. It belongs to the paragraph above.")).has_value(), writer.lastError());
        alpha.submit(alice, shared, {ReplaceBody{plan.block, Revision{1}, QStringLiteral("The picnic is on Sunday. Edit this paragraph in either window.")}});
    }
    if (alpha.store.committedSeq(child).value != 0) return;
    alpha.submit(alice, child, {CreateConversation{child, Host{alpha.domain}, QStringLiteral("Private — Alice and Bob only"),
        ConversationAnchor{shared, Anchor{first, Position::null()}}}, AddParticipant{bob, Role::Participant}});
    alpha.submit(alice, child, {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000004"),
                  QStringLiteral("Private surprise: bring a birthday cake. Carol is in the parent conversation but cannot read this child."))});
}
void seedExtras(Provider &alpha) {
    // A richer set of conversations for screenshots and for anyone exploring the
    // local demo. Seeded after the first two waves have replicated: starting
    // eight simultaneous provider history reads at once can leave one page
    // unsynchronised, and the demo's readiness check only needs the two the
    // walkthrough names. Beta still discovers these through its normal timer.
    const auto addWave = [&alpha](const ConversationId &id, const QString &title,
                                  const QList<InsertBlock> &blocks) {
        if (alpha.store.committedSeq(id).value != 0)
            return;
        QList<Operation> operations{CreateConversation{id, Host{alpha.domain}, title, std::nullopt},
                                    AddParticipant{bob, Role::Participant}};
        for (const InsertBlock &block : blocks)
            operations.append(block);
        alpha.submit(alice, id, operations);
    };
    const ConversationId picnic{QStringLiteral("33333333333333333333333333333333@alpha.localhost")};
    addWave(picnic, QStringLiteral("Sunday picnic — final plan"),
        {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000010"),
                   QStringLiteral("Sunday works. Let's meet by the north gate at 11:00 and bring something for the table.")),
         paragraph(QStringLiteral("00000000-4000-4000-8000-000000000011"),
                   QStringLiteral("I'll bring the tart and a blanket. You bring the coffee."))});
    {
        ConversationWriter writer(&alpha.transport);
        writer.setActor(alice);
        require(writer.appendReply(picnic,
                    BlockId{QStringLiteral("00000000-4000-4000-8000-000000000010")},
                    QStringLiteral("North gate it is — I'll be there ten minutes early.")).has_value(),
                writer.lastError());
    }

    const ConversationId design{QStringLiteral("44444444444444444444444444444444@alpha.localhost")};
    addWave(design, QStringLiteral("Design review — anchors and replies"),
        {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000020"),
                   QStringLiteral("A reply attaches to a block id, not a character offset. Move or edit the paragraph and the thread stays put.")),
         paragraph(QStringLiteral("00000000-4000-4000-8000-000000000021"),
                   QStringLiteral("Open question: what should history show when the anchor is deleted?"))});
    {
        ConversationWriter writer(&alpha.transport);
        writer.setActor(alice);
        require(writer.appendReply(design,
                    BlockId{QStringLiteral("00000000-4000-4000-8000-000000000021")},
                    QStringLiteral("The block becomes a tombstone and the reply stays. That is the behaviour we want.")).has_value(),
                writer.lastError());
    }

    const ConversationId launch{QStringLiteral("55555555555555555555555555555555@alpha.localhost")};
    auto launchChecklist = paragraph(QStringLiteral("00000000-4000-4000-8000-000000000030"),
        QStringLiteral(R"([{"type":"gadget","version":1,"app":"checklist/v1","label":"Launch checklist","items":[{"id":"33333333333333333333333333333333","text":"Provider trust exchange","checked":true},{"id":"44444444444444444444444444444444","text":"Backup and restore drill","checked":true},{"id":"55555555555555555555555555555555","text":"WSS restart walkthrough","checked":false},{"id":"66666666666666666666666666666666","text":"Operator runbook review","checked":false}]}])"));
    launchChecklist.bodyFormat = BodyFormat::waveBlocksJson();
    addWave(launch, QStringLiteral("Beta launch checklist"),
        {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000031"),
                   QStringLiteral("The two-provider path is green. Remaining work is the packaged service check and the operator walkthrough.")),
         launchChecklist,
         paragraph(QStringLiteral("00000000-4000-4000-8000-000000000032"),
                   QStringLiteral("The checklist is typed data in the same history as the text, not a separate widget database."))});

    const ConversationId sync{QStringLiteral("66666666666666666666666666666666@alpha.localhost")};
    addWave(sync, QStringLiteral("Provider sync notes"),
        {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000040"),
                   QStringLiteral("Alpha owns the canonical log. Beta replays it and serves Bob from its own cache.")),
         paragraph(QStringLiteral("00000000-4000-4000-8000-000000000041"),
                   QStringLiteral("Cross-provider edits round-trip through S2S and return to both windows."))});

    const ConversationId reading{QStringLiteral("77777777777777777777777777777777@alpha.localhost")};
    addWave(reading, QStringLiteral("Reading list for the weekend"),
        {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000050"),
                   QStringLiteral("Start with wave-impetus.md, then the model notes. The strategy is the fixed point.")),
         paragraph(QStringLiteral("00000000-4000-4000-8000-000000000051"),
                   QStringLiteral("The ADRs are short and they explain why the boundaries sit where they do."))});

    const ConversationId release{QStringLiteral("88888888888888888888888888888888@alpha.localhost")};
    addWave(release, QStringLiteral("Release readiness — Wave 0.1"),
        {paragraph(QStringLiteral("00000000-4000-4000-8000-000000000060"),
                   QStringLiteral("Build identity records the exact commit, and a dirty worktree is marked so two builds cannot be mistaken for the same provider pair.")),
         paragraph(QStringLiteral("00000000-4000-4000-8000-000000000061"),
                   QStringLiteral("The dev preset keeps config and data under wave-dev, so this build cannot read a released build's conversations."))});
}
void verify(Provider &alpha, Provider &beta) {
    QTemporaryDir directory;
    require(directory.isValid(), QStringLiteral("Cannot create verifier client cache"));
    LocalStore device(directory.path());
    check(device.open());
    const auto identity = writerIdentityFactory(device);
    EventStore acceptedCache(directory.filePath(QStringLiteral("wave.db")));
    acceptedCache.setDocumentFactory([identity](const ConversationId &id) {
        return std::make_unique<CollabTextAdapter::CollabTextDocument>(id, 1, identity);
    });
    check(acceptedCache.open());
    LogCache cache(acceptedCache);
    Wire::WebSocketTransport remote(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(beta.wsPort)));
    remote.setCredentials(bob, QStringLiteral("demo-bob"));
    cache.setSource(&remote);
    QList<ConversationId> membership;
    QObject::connect(&remote, &WaveTransport::membershipAnnounced, &remote,
        [&](const QList<ConversationId> &ids) { membership = ids; });
    remote.connectToHost();
    require(until([&] { return remote.connectionState() == ConnectionState::Online
                                   && membership.contains(shared) && membership.contains(child); }),
            QStringLiteral("Bob did not receive both authorized conversations"));
    QList<OperationOutcome> outcomes;
    QObject::connect(&remote, &WaveTransport::batchResolved, &remote,
        [&](const ConversationId &, const QString &, const QList<OperationOutcome> &results) { outcomes = results; });
    require(until([&] { return acceptedCache.committedSeq(shared) == alpha.store.committedSeq(shared); }),
            QStringLiteral("Verifier client did not catch up through Bob's authenticated socket"));
    const auto before = alpha.store.committedSeq(shared).value;
    const auto block = paragraph(QUuid::createUuid().toString(QUuid::WithoutBraces).toLower(),
                                QStringLiteral("Verified remote contribution from Bob's provider."));
    remote.submit(OperationBatch::create(shared, {block}));
    require(until([&] { return !outcomes.isEmpty(); }), QStringLiteral("Remote write timed out"));
    require(std::holds_alternative<Applied>(outcomes.first()), QStringLiteral("Remote write failed"));
    require(until([&] { return alpha.store.committedSeq(shared).value == before + 1
        && beta.store.committedSeq(shared) == alpha.store.committedSeq(shared); }),
        QStringLiteral("Home and replica did not converge after Bob's authenticated write"));
    require(until([&] { return acceptedCache.committedSeq(shared) == alpha.store.committedSeq(shared); }),
            QStringLiteral("Verifier did not receive its accepted contribution"));
    const auto edit = cache.createTextReplacementUpdate(shared, block.block, Revision{1},
        QStringLiteral("Verified remote contribution from Bob's provider, edited through CollabText."));
    require(edit.status == DocumentUpdateStatus::Applied && !edit.update.isEmpty(),
            QStringLiteral("Verifier could not mint an adopted-engine text edit: ") + edit.detail);
    outcomes.clear();
    remote.submit(OperationBatch::create(shared, {ApplyDelta{block.block, 1, edit.update, std::nullopt, std::nullopt}}));
    require(until([&] { return !outcomes.isEmpty(); }), QStringLiteral("Remote text edit timed out"));
    require(std::holds_alternative<Applied>(outcomes.first()), QStringLiteral("Remote text edit was rejected"));
    require(until([&] { return alpha.store.committedSeq(shared).value == before + 2
        && beta.store.committedSeq(shared) == alpha.store.committedSeq(shared)
        && acceptedCache.committedSeq(shared) == alpha.store.committedSeq(shared); }),
        QStringLiteral("Home, replica and client did not converge after the adopted-engine edit"));
    Wire::WebSocketTransport parentOnly(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(alpha.wsPort)));
    parentOnly.setCredentials(carol, QStringLiteral("demo-carol"));
    bool announced = false;
    QList<ConversationId> carolMembership;
    QObject::connect(&parentOnly, &WaveTransport::membershipAnnounced, &parentOnly,
        [&](const QList<ConversationId> &ids) { carolMembership = ids; announced = true; });
    parentOnly.connectToHost();
    require(until([&] { return announced; }), QStringLiteral("Carol login timed out"));
    require(carolMembership.contains(shared) && !carolMembership.contains(child),
            QStringLiteral("Private child leaked into Carol's authenticated membership"));
    QTextStream(stdout) << "PASS: authenticated Bob contribution and CollabText edit committed at home and replicated; Carol receives only the parent.\n";
}
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().size() < 2) { qCritical("Usage: wave-demo-host STATE-DIRECTORY [--verify] [--extras]"); return 2; }
    try {
        const QString root = QDir(app.arguments().at(1)).absolutePath();
        require(QDir().mkpath(root), QStringLiteral("Cannot create demo directory"));
        QLockFile lock(root + QStringLiteral("/host.lock"));
        require(lock.tryLock(), QStringLiteral("Demo is already running in this directory"));
        Provider alpha(root, QStringLiteral("alpha.localhost"));
        Provider beta(root, QStringLiteral("beta.localhost"));
        ProviderS2SProxy proxy;
        require(proxy.listenForProviders(listenerPort(alpha.xmppServer, 1), listenerPort(beta.xmppServer, 1)),
                QStringLiteral("Cannot bind ::1:5269 for demo XMPP routing: ") + proxy.errorString());
        alpha.start(beta); beta.start(alpha);
        require(until([&] { return alpha.control->isConnected() && beta.control->isConnected(); }),
                QStringLiteral("Local XMPP provider authentication failed"));
        seed(alpha, beta);
        alpha.sync->start(); beta.sync->start();
        require(until([&] { return beta.sync->canServeReplica(shared) && beta.sync->canServeReplica(child)
            && beta.store.committedSeq(shared) == alpha.store.committedSeq(shared)
            && beta.store.committedSeq(child) == alpha.store.committedSeq(child); }),
            QStringLiteral("Cross-provider discovery and initial replication timed out"));
        if (app.arguments().contains(QStringLiteral("--extras")))
            seedExtras(alpha);
        QFile endpoints(root + QStringLiteral("/endpoints.json"));
        require(endpoints.open(QIODevice::WriteOnly | QIODevice::Truncate), endpoints.errorString());
        endpoints.write(QJsonDocument(QJsonObject{{QStringLiteral("alpha"), int(alpha.wsPort)},
            {QStringLiteral("beta"), int(beta.wsPort)}}).toJson()); endpoints.close();
        QTextStream(stdout) << "READY: Alice ws://127.0.0.1:" << alpha.wsPort
                            << "; Bob ws://127.0.0.1:" << beta.wsPort << Qt::endl;
        if (app.arguments().contains(QStringLiteral("--verify"))) { verify(alpha, beta); return 0; }
        return app.exec();
    } catch (const std::exception &error) { QTextStream(stderr) << "Demo error: " << error.what() << Qt::endl; return 1; }
}
