// SPDX-License-Identifier: GPL-3.0-or-later
//
// T-204 — the optimistic path over a **real** socket, with a **real** window.
//
// Everything stage 1 and T-202 already covered, and what this does not duplicate: they used a
// scripted transport that answered on the spot (tst_shell) or a real socket with no window and no
// read model (tst_socket). The claim under test is the *combination*, and the combination is where
// optimism actually lives:
//
//   * the window renders the paragraph **before** anything has crossed the socket,
//   * the host's answer arrives later, through `operationsDelivered`, and the client's `EventStore`
//     accepts it as a **cache** rather than authoring it,
//   * the optimistic copy is withdrawn exactly once, and the document does not show the paragraph
//     twice,
//   * a second window, on a second cache, sees the same paragraph by the same route.
//
// The first claim is the one that cannot be asserted after the fact, and it is asserted the only
// way it honestly can be: the gesture is synthesised, the event loop is **not** turned, and the
// pane is inspected synchronously. Nothing has had a chance to answer, so whatever is on screen
// was put there by this process. (`ONBOARDING`: a test that waits 20 ms for a 5 ms timer is
// asserting about the scheduler. Here the answer is that no time passes at all.)
//
// The second claim is the boundary: `EventStore::append` assigns `seq`, `event_id` and the hash
// chain, so a client that called it would be authoring a second history beside the host's. Every
// event this client holds is compared to the host's as canonical bytes.
//
// Lambdas, not `QSignalSpy`, for the reason tst_socket gives: these payload types are not
// registered metatypes and there is no `Q_DECLARE_METATYPE` in this codebase.

#include "wave/Canonical.h"
#include "wave/ConversationWriter.h"
#include "wave/Document.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/LogCache.h"
#include "wave/QueuedWaveTransport.h"
#include "wave/StoreConversationSource.h"
#include "wave/shell/ShellWindow.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#include "wave/wire/WebSocketTransport.h"
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/collabtext/DurableIdentityAllocator.h"

// The pane headers are private to the shell library and this test includes them the way
// `tst_shell` does. The reason to assert on `rendered()` rather than on object names is ONBOARDING
// trap 11: a test that counts children by name cannot fail once the widgets are renamed, and the
// claim here is about what was *rendered*, which is a thing the widget can answer for itself.
#include "ConversationBody.h"
#include "ConversationComposer.h"
#include "ConversationListPane.h"
#include "ConversationPane.h"
#include "PrivateReplyDialog.h"

#include <KLocalizedString>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QApplication>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSlider>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextBrowser>
#include <QToolButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include <QUrl>
#include <QWebSocket>
#include <QUuid>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <memory>

using namespace Wave;

namespace
{

void acceptFileDialogWithPath(const QString &path)
{
    auto *timer = new QTimer(qApp);
    timer->setInterval(25);
    auto *dialog = new QPointer<QFileDialog>();
    auto scheduled = std::make_shared<bool>(false);
    auto attempts = std::make_shared<int>(0);
    QObject::connect(timer, &QTimer::timeout, qApp, [timer, dialog, scheduled, attempts, path] {
        ++*attempts;
        if (*scheduled) {
            if (!*dialog || !(*dialog)->isVisible()) {
                timer->stop();
                timer->deleteLater();
                delete dialog;
            }
            return;
        }
        for (QWidget *widget : QApplication::topLevelWidgets()) {
            auto *fileDialog = qobject_cast<QFileDialog *>(widget);
            if (!fileDialog || !fileDialog->isVisible())
                continue;
            *dialog = fileDialog;
            const QFileInfo target(path);
            const QString selectedPath = target.absoluteFilePath();
            fileDialog->setDirectory(target.absolutePath());
            fileDialog->selectFile(target.fileName());
            if (QLineEdit *fileNameEdit = fileDialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")))
                fileNameEdit->setText(target.fileName());
            *scheduled = true;
            auto *selectionTimer = new QTimer(fileDialog);
            selectionTimer->setInterval(25);
            auto selectionAttempts = std::make_shared<int>(0);
            QObject::connect(selectionTimer, &QTimer::timeout, fileDialog,
                [selectionTimer, fileDialog, selectionAttempts, selectedPath] {
                    ++*selectionAttempts;
                    const QStringList selected = fileDialog->selectedFiles();
                    QLineEdit *fileNameEdit = fileDialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
                    const bool selectedPathMatches = !selected.isEmpty()
                        && QFileInfo(selected.first()).absoluteFilePath() == selectedPath;
                    const bool fileNameMatches = fileNameEdit
                        && fileNameEdit->text() == QFileInfo(selectedPath).fileName();
                    if (selectedPathMatches || fileNameMatches) {
                        selectionTimer->stop();
                        selectionTimer->deleteLater();
                        static_cast<QDialog *>(fileDialog)->accept();
                    } else if (*selectionAttempts >= 120) {
                        selectionTimer->stop();
                        selectionTimer->deleteLater();
                        static_cast<QDialog *>(fileDialog)->reject();
                    }
                });
            selectionTimer->start();
            return;
        }
        if (*attempts > 400) {
            timer->stop();
            timer->deleteLater();
            delete dialog;
        }
    });
    timer->start();
}

const Actor kClinton{Actor(QStringLiteral("clinton@waves.local"))};
const Actor kSam{Actor(QStringLiteral("sam@waves.local"))};
const QString kClintonPassword = QStringLiteral("clinton-password");
const QString kSamPassword = QStringLiteral("sam-password");

QString reasonText(const std::optional<Failed> &failure)
{
    return failure.has_value() ? failure->reason : QStringLiteral("opened cleanly");
}

Wave::CollabTextAdapter::WriterIdentityFactory writerIdentityFactory(LocalStore &state)
{
    return [&state](const ConversationId &conversation, const BlockId &block,
                    std::uint64_t epoch) -> CollabText::Crdt::SharedIdentityAllocator {
        const DocumentStream stream{conversation, block, DocumentPrimitive::Text,
                                    static_cast<qint64>(epoch)};
        const auto identityResult = state.documentProducerIdentity(stream);
        const auto *identity = std::get_if<DocumentProducerIdentity>(&identityResult);
        if (!identity)
            return {};
        const QByteArray actorId = identity->actorId;
        const auto nextCounter = identity->nextCounter;
        auto reserve = [&state, stream](std::uint64_t count)
            -> CollabTextAdapter::DurableReserveResult {
            const auto result = state.reserveDocumentProducer(stream, count);
            if (const auto *range = std::get_if<ProducerReservation>(&result))
                return CollabTextAdapter::DurableCounterRange{range->actorId, range->firstCounter,
                                                               range->count};
            return CollabTextAdapter::DurableAllocatorFailure{std::get<Failed>(result).reason};
        };
        auto observe = [&state, stream, actorId](std::uint64_t counter) -> std::optional<QString> {
            if (const auto failure = state.observeDocumentProducerCounter(stream, actorId, counter))
                return failure->reason;
            return std::nullopt;
        };
        QString error;
        return CollabTextAdapter::DurableIdentityAllocator::create(
            actorId, nextCounter, std::move(reserve), std::move(observe), error);
    };
}

Wave::CollabTextAdapter::LocalHistoryLoad localHistoryLoader(LocalStore &state)
{
    return [&state](const ConversationId &conversation, const BlockId &block,
                    std::uint64_t epoch, QByteArray &snapshot, QString &error) {
        const DocumentStream stream{conversation, block, DocumentPrimitive::Text,
                                    static_cast<qint64>(epoch)};
        const auto result = state.documentLocalHistory(stream);
        if (const auto *failure = std::get_if<Failed>(&result)) {
            error = failure->reason;
            return false;
        }
        snapshot = std::get<QByteArray>(result);
        return true;
    };
}

Wave::CollabTextAdapter::LocalHistorySave localHistorySaver(LocalStore &state)
{
    return [&state](const ConversationId &conversation, const BlockId &block,
                    std::uint64_t epoch, const QByteArray &snapshot, QString &error) {
        const DocumentStream stream{conversation, block, DocumentPrimitive::Text,
                                    static_cast<qint64>(epoch)};
        if (const auto failure = state.saveDocumentLocalHistory(stream, snapshot)) {
            error = failure->reason;
            return false;
        }
        return true;
    };
}

/// One whole client: its own cache `wave.db`, its own `local.db`, its own socket, and a real
/// window over them.
///
/// Built as a struct rather than a base class because each field's destruction order is load
/// bearing — the window holds raw pointers to the source and the writer, and the cache owns a
/// SQLite connection the source reads through — and a base class would make that order implicit.
struct Client
{
    explicit Client(const QString &directory, const Actor &actor, const QString &password, quint16 port)
        : store(QDir(directory).filePath(QStringLiteral("wave.db")))
        , local(directory)
        , cache(store)
        , transport(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(port)))
        , queuedTransport(transport, local, actor, &cache)
        , source(store, &cache, &queuedTransport, local)
        , writer(&queuedTransport)
        , window(&source, &writer)
    {
        // `LocalStore::open` will not create its directory, and a client that silently fails to
        // open its own cache would be a fixture bug wearing a product bug's clothes — which is
        // ONBOARDING trap 8 exactly. `openedCleanly` exists so every test asserts on it with a
        // message naming what failed rather than on a wave list that is empty for a reason.
        QDir().mkpath(directory);
        QString problem;
        if (const auto failure = local.open()) {
            problem = QStringLiteral("local state: %1").arg(failure->reason);
        }
        else {
            const auto identity = writerIdentityFactory(local);
            const auto load = localHistoryLoader(local);
            const auto save = localHistorySaver(local);
            store.setDocumentFactory([identity, load, save](const ConversationId &conversation) {
                return std::make_unique<CollabTextAdapter::CollabTextDocument>(
                    conversation, 1, identity, load, save);
            });
        }
        if (problem.isEmpty()) {
            if (const auto failure = store.open())
                problem = QStringLiteral("the cache: %1").arg(failure->reason);
        }
        openProblem = problem;

        cache.setSource(&queuedTransport);
        transport.setCredentials(actor, password);
        writer.setActor(actor);
        writer.setTextUpdateFactory([this](const ConversationId &conversation,
                                           const BlockId &block, Revision revision,
                                           const QString &body) {
            return cache.createTextReplacementUpdate(conversation, block, revision, body);
        });
        source.setActor(actor);
        window.setLocalActor(actor);
        window.setConversationHost(Host{QStringLiteral("waves.local")});
        window.setAuthorityStatusSource(&queuedTransport, AuthorityLocation::Server);
        window.setAttachmentTransfer(&transport);
    }

    /// Connects and shows. Returns false when the client never reached `Online`, which every test
    /// below needs and none of them should assume.
    bool comeOnline()
    {
        transport.connectToHost();
        window.show();
        // ONBOARDING trap 10: an unshown window puts every child at (0, 0), so anything comparing
        // geometry would be comparing zeroes. Give the dispatcher one turn before anybody looks.
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QElapsedTimer timer;
        timer.start();
        while (transport.isOffline() && timer.elapsed() < 5000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        return !transport.isOffline();
    }

    /// The bodies the open window is showing, in rendering order.
    QStringList shownBodies() const
    {
        QStringList bodies;
        const QList<RenderedBlock> blocks = window.conversationPane()->body()->rendered();
        for (const RenderedBlock &block : blocks)
            bodies.append(block.body);
        return bodies;
    }

    EventStore store;
    LocalStore local;
    LogCache cache;
    Wire::WebSocketTransport transport;
    QueuedWaveTransport queuedTransport;
    StoreConversationSource source;
    ConversationWriter writer;
    MainWindow window;
    /// Empty when both files opened. Named rather than a bare bool so a failure says *what* did
    /// not open: `LocalStore` refusing a directory and `EventStore` refusing a file produce
    /// completely different bugs and the same empty wave list.
    QString openProblem;
    bool openedCleanly() const { return openProblem.isEmpty(); }
};

} // namespace

class tst_optimistic : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();

    void demoTextClicksHoverAndRemoteReplyDeletion();
    void aParagraphIsOnScreenBeforeTheServerHasHeardOfIt();
    void theHostsEventReplacesTheOptimisticCopyAndTheCacheHoldsExactlyWhatTheHostCommitted();
    void theSecondWindowSeesItThroughItsOwnCache();
    void aRemoteDraftIsVisibleInTwoRealWindowsWithoutAnEvent();
    void concurrentTextEditsThroughTwoWindowsSurviveEitherArrivalOrder();
    void aClientWithNoCacheCatchesUpFromTheHostOnReconnect();
    void aClientWithAnEmptyCacheLearnsTheConversationFromTheHost();
    void aQueuedOfflineEditCatchesUpBeforeRetryAfterRestart();
    void aCommittedQueueBatchSurvivesAbruptProcessExit();
    void anUncommittedQueueBatchIsNeverSubmitted();
    void aLostAcknowledgementRetriesTheSameBatchAfterRestart();
    void twoOfflineWritersMergeAfterBothRestart();
    void aRevokedParticipantKeepsQueuedWorkWithoutUploading();
    void aTerminalHostRejectionBlocksLaterQueuedBatches();
    void aTerminalHostRefusalBlocksLaterQueuedBatches();
    void aFreshClientCanCreateAConversationAndAdmitASecondClient();
    void privateChildLinksRequireBothMembershipsAndOpenTheChild();
    void anOfflineClientKeepsDurableOptimismUntilReconnect();
    void aStaleCacheIsRefusedRatherThanPatchedOver();
    void aTamperedEventIsRefusedAndTheCacheKeepsWhatItHad();

private:
    bool waitFor(std::function<bool()> predicate, int timeoutMs = 5000);

    /// The host's own writer, over the server's log. This is the *other* writer — the one whose
    /// `LocalTransport` is `m_hostTransport`, and which exists so the tests can create waves and
    /// add participants without a second window having to do it through the socket.
    ConversationWriter *hostWriter();

    /// A second client on the host, added to the conversation. §3.1 is enforced on writes, so a
    /// client that is not a participant is *refused* — which is T-203's hard-won lesson and the
    /// reason this helper exists at all.
    void admitSam(const ConversationId &conversation);

    /// A conversation the host created, with `clinton` as its owner, titled `title`.
    ///
    /// Returns an optional rather than asserting inside: `QVERIFY` expands to a bare `return`,
    /// which does not compile in a function with a return type — and a helper that quietly
    /// returns a default-constructed id would hand every later assertion a wave nobody created.
    std::optional<ConversationId> makeWave(const QString &title);

    QTemporaryDir m_dir;
    EventStore *m_hostStore = nullptr;
    LocalStore *m_hostProducerState = nullptr;
    LocalTransport *m_hostTransport = nullptr;
    Server::UserStore *m_users = nullptr;
    Server::SocketServer *m_server = nullptr;
    ConversationWriter *m_writer = nullptr;
    quint16 m_port = 0;
};

void tst_optimistic::initTestCase()
{
    QVERIFY(m_dir.isValid());

    m_hostStore = new EventStore(QDir(m_dir.path()).filePath(QStringLiteral("host/wave.db")));
    QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("host")));
    QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("host/document-producers")));
    m_hostProducerState = new LocalStore(
        QDir(m_dir.path()).filePath(QStringLiteral("host/document-producers")));
    const auto producerStateFailure = m_hostProducerState->open();
    QVERIFY2(!producerStateFailure.has_value(), qPrintable(reasonText(producerStateFailure)));
    const auto hostIdentity = writerIdentityFactory(*m_hostProducerState);
    const auto loadHostHistory = localHistoryLoader(*m_hostProducerState);
    const auto saveHostHistory = localHistorySaver(*m_hostProducerState);
    m_hostStore->setDocumentFactory([](const ConversationId &conversation) {
        return std::make_unique<CollabTextAdapter::CollabTextDocument>(conversation, 1);
    });
    m_hostStore->setHostDocumentFactory([hostIdentity, loadHostHistory, saveHostHistory](
                                            const ConversationId &conversation) {
        return std::make_unique<CollabTextAdapter::CollabTextDocument>(
            conversation, 1, hostIdentity, loadHostHistory, saveHostHistory);
    });
    const auto storeFailure = m_hostStore->open();
    QVERIFY2(!storeFailure.has_value(), qPrintable(reasonText(storeFailure)));

    m_users = new Server::UserStore(m_dir.path());
    const auto usersFailure = m_users->open();
    QVERIFY2(!usersFailure.has_value(), qPrintable(reasonText(usersFailure)));
    // `createUser` returns the outcome, so `has_value()` is "it worked" — a *failure* is the
    // empty optional and a duplicate is a `Rejected` inside the value. Asserting on the optional
    // rather than on a bool is what makes the two answers distinguishable.
    QVERIFY2(m_users->createUser(kClinton, QStringLiteral("Clinton"), kClintonPassword).has_value(),
             qPrintable(QStringLiteral("cannot provision clinton: %1").arg(m_users->lastError())));
    QVERIFY2(m_users->createUser(kSam, QStringLiteral("Sam"), kSamPassword).has_value(),
             qPrintable(QStringLiteral("cannot provision sam: %1").arg(m_users->lastError())));

    m_hostTransport = new LocalTransport(*m_hostStore);
    m_server = new Server::SocketServer(*m_hostStore, *m_users, *m_hostTransport);
    quint16 port = 0;
    const auto listenFailure = m_server->listen(0, &port);
    QVERIFY2(!listenFailure.has_value(), qPrintable(reasonText(listenFailure)));
    QVERIFY2(port != 0, "the server was asked for an ephemeral port and reported port 0");
    m_port = port;

    m_writer = new ConversationWriter(m_hostTransport);
    m_writer->setActor(kClinton);
}

void tst_optimistic::cleanupTestCase()
{
    delete m_writer;
    delete m_server;
    delete m_users;
    delete m_hostTransport;
    delete m_hostStore;
    delete m_hostProducerState;
}

bool tst_optimistic::waitFor(std::function<bool()> predicate, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}

ConversationWriter *tst_optimistic::hostWriter()
{
    // The host's transport is told who it is speaking as before every host-side write, and that
    // is not a formality. `SocketServer`'s constructor sets the transport's actor to a **null**
    // `Actor{}` and overwrites it per authenticated submit, because on a socket the actor comes
    // from the envelope and never from the batch. So a host-side write through a plain
    // `ConversationWriter` is admitted against a null actor, §3.1 refuses it, and the test
    // measures a refusal instead of what it meant to measure.
    //
    // Found by the first run of this suite: `createConversation` came back as
    // `conversation.create` did not validate, and the writer reported a refusal with no
    // explanation — which is exactly §7.3 doing its job on a fixture that was wrong.
    m_hostTransport->setActor(kClinton);
    m_writer->setActor(kClinton);
    return m_writer;
}

std::optional<ConversationId> tst_optimistic::makeWave(const QString &title)
{
    return hostWriter()->createConversation(Host{QStringLiteral("waves.local")}, title);
}

void tst_optimistic::admitSam(const ConversationId &conversation)
{
    // §4.3 over the host's own log. Adding sam *through a socket* would exercise the same
    // operation through a slower path and prove nothing extra; what it would prove is that the
    // fixture is right, which is worth doing once and not on every test.
    const bool added = hostWriter()->addParticipant(conversation, kSam, Role::Participant);
    QVERIFY2(added, "sam could not be admitted, so every later write would be §3.1-refused and the "
                    "test would be measuring the refusal instead of the optimism");
}

// ---------------------------------------------------------------------------

void tst_optimistic::aParagraphIsOnScreenBeforeTheServerHasHeardOfIt()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Optimistic"));
    QVERIFY2(made.has_value(), "the host could not create a conversation, so everything below is asserting against nothing");
    const ConversationId wave = *made;
    admitSam(wave);

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("client-a")), kClinton, kClintonPassword,
                  m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(),
             "a client with correct credentials never came Online, so nothing below would be a "
             "test of the socket at all");

    // `watch` is the explicit door. A client that was not handed an id learns it from
    // the host's membership frame instead; that path has its own test.
    client.cache.watch(wave);
    QVERIFY2(waitFor([&] { return !client.source.conversations().isEmpty(); }),
             "the client never received the conversation the host had already created, so the "
             "read model is not being filled by what arrives over the socket");
    client.window.openConversationIn(wave);
    QVERIFY(client.window.conversationPane()->hasConversation());

    // One committed paragraph first, so the one under test is not the first thing on screen and a
    // body that only ever showed a single row could not pass.
    client.writer.appendToRoot(wave, QStringLiteral("Written over the socket."));
    QVERIFY2(waitFor([&] { return client.window.conversationPane()->body()->blockCount() == 1; }),
             "the first paragraph never came back from the host and through the cache");

    // create, add_participant, insert — and the client's cache must be holding the same count,
    // which is the "it is a copy, not a second history" claim in one number.
    const Seq hostBefore = m_hostStore->committedSeq(wave);
    QVERIFY2(hostBefore == Seq{3},
             qPrintable(QStringLiteral("the host is at seq %1 after create + add_participant + "
                                       "insert; a different number means the fixture is not the "
                                       "conversation it thinks it is")
                            .arg(hostBefore.value)));
    QCOMPARE(client.store.committedSeq(wave), hostBefore);

    // **The gesture.** A real send through the real composer, and then *nothing*: no event loop,
    // no waiting, no qWait. If this test needed a round trip it could not distinguish "rendered
    // optimistically" from "rendered because the answer came back", which is the only thing it is
    // for.
    client.window.conversationPane()->composer()->restoreText(QStringLiteral("Typed locally first."));
    QVERIFY(client.window.conversationPane()->composer()->requestSend());

    QCOMPARE(client.window.conversationPane()->pendingCount(), 1);
    QVERIFY2(client.shownBodies().contains(QStringLiteral("Typed locally first.")),
             qPrintable(QStringLiteral("immediately after Enter the pane shows [%1], so the "
                                       "paragraph was waiting for the server to come back")
                            .arg(client.shownBodies().join(QStringLiteral(", ")))));

    // And the host has not heard of it. Not "the host refused it" and not "the host rejected it":
    // the host has not been told, which is the whole of §7.4.
    QCOMPARE(m_hostStore->committedSeq(wave), hostBefore);
    QVERIFY2(client.store.committedSeq(wave) == hostBefore,
             qPrintable(QStringLiteral("the client's cache is at seq %1 while the host is at %2: "
                                       "the client advanced its own history, which is the writer's "
                                       "door and not the cache's")
                            .arg(client.store.committedSeq(wave).value)
                            .arg(hostBefore.value)));

    // Now let the round trip happen.
    QVERIFY2(waitFor([&] { return client.window.conversationPane()->pendingCount() == 0; }),
             "the optimistic paragraph was never withdrawn, so either the host never answered or "
             "the answer was not routed to the pane");
    QVERIFY2(waitFor([&] { return client.shownBodies().contains(QStringLiteral("Typed locally first.")); }),
             qPrintable(QStringLiteral("after the host answered the pane shows [%1]; the paragraph "
                                       "the user typed is not there")
                            .arg(client.shownBodies().join(QStringLiteral(", ")))));
}

void tst_optimistic::theHostsEventReplacesTheOptimisticCopyAndTheCacheHoldsExactlyWhatTheHostCommitted()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Exactly once"));
    QVERIFY2(made.has_value(), "the host could not create a conversation, so everything below is asserting against nothing");
    const ConversationId wave = *made;
    admitSam(wave);

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("client-b")), kClinton, kClintonPassword,
                  m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY(client.comeOnline());
    client.cache.watch(wave);
    QVERIFY(waitFor([&] { return !client.source.conversations().isEmpty(); }));
    client.window.openConversationIn(wave);
    QVERIFY(client.window.conversationPane()->hasConversation());

    client.writer.appendToRoot(wave, QStringLiteral("Only once, please."));
    QVERIFY2(waitFor([&] { return client.window.conversationPane()->body()->blockCount() == 1; }),
             "the host's event never reached this client's document");

    // **The claim this test exists for.** One paragraph, not two. A cache that folded the host's
    // event *and* left the optimistic copy in place would render it twice, and a pane that
    // withdrew the optimistic copy a second time when the delivery arrived would show nothing.
    // Neither is detectable by counting pending blocks.
    QCOMPARE(client.window.conversationPane()->body()->blockCount(), 1);
    QCOMPARE(client.shownBodies(), QStringList{QStringLiteral("Only once, please.")});

    // And the client's log is a *copy*: every event it holds is the host's event, byte for byte,
    // with the host's own `seq` and `event_id`. A client that assigned its own sequence numbers
    // would produce a log that reads correctly and disagrees with the authority about everything.
    const QList<Event> theirs = m_hostStore->eventsAfter(wave, Seq{0});
    const QList<Event> ours = client.store.eventsAfter(wave, Seq{0});
    QVERIFY2(!theirs.isEmpty(), "the host committed nothing, so there is nothing to compare");
    QCOMPARE(ours.size(), theirs.size());
    for (int i = 0; i < theirs.size(); ++i) {
        QCOMPARE(ours.at(i).seq, theirs.at(i).seq);
        QCOMPARE(Canonical::eventId(ours.at(i)), theirs.at(i).id);
        QCOMPARE(ours.at(i).historyHash.bytes(), theirs.at(i).historyHash.bytes());
    }

    // This wave's row came from the host's `conversation.create`, not from the client
    // inventing one. The cache may also hold earlier waves the host says this actor
    // is in — the membership frame names all of them, and this suite's host keeps them.
    QVERIFY2(client.store.conversations().contains(wave),
             "the client's cache does not hold the conversation the host committed");
    QCOMPARE(client.store.committedSeq(wave), theirs.last().seq);

    // §9.1's whole point: what the client holds verifies against its own bytes. Not "the events
    // arrived" — that the chain it is trusting is one it could check.
    //
    // The breakpoint is taken into a local **before** the assertion, and that is trap 14 in this
    // repo's own onboarding notes: `QVERIFY2`'s reason is a function argument, so it is evaluated
    // on the passing path too. `historyBreakpoint(wave)->value` inside the message dereferences an
    // empty optional exactly when the assertion *succeeds*, and the first run of this suite
    // segfaulted there — in a test whose subject was a passing property.
    const std::optional<Seq> broken = client.store.historyBreakpoint(wave);
    QVERIFY2(!broken.has_value(),
             qPrintable(QStringLiteral("the client's cached chain breaks at seq %1, so its "
                                       "playback would be trusting history it cannot verify")
                            .arg(broken ? broken->value : 0)));
}

void tst_optimistic::theSecondWindowSeesItThroughItsOwnCache()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Two windows"));
    QVERIFY2(made.has_value(), "the host could not create a conversation, so everything below is asserting against nothing");
    const ConversationId wave = *made;
    admitSam(wave);

    Client clinton(QDir(m_dir.path()).filePath(QStringLiteral("client-c")), kClinton, kClintonPassword,
                   m_port);
    Client sam(QDir(m_dir.path()).filePath(QStringLiteral("client-d")), kSam, kSamPassword, m_port);
    QVERIFY2(clinton.openedCleanly(), qPrintable(clinton.openProblem));
    QVERIFY2(sam.openedCleanly(), qPrintable(sam.openProblem));
    QVERIFY2(clinton.comeOnline(), "clinton's window never came online");
    QVERIFY2(sam.comeOnline(), "sam's window never came online");

    clinton.cache.watch(wave);
    sam.cache.watch(wave);
    QVERIFY2(waitFor([&] {
                 return !clinton.source.conversations().isEmpty()
                        && !sam.source.conversations().isEmpty();
             }),
             "one or both windows never received the conversation over the socket");

    clinton.window.openConversationIn(wave);
    sam.window.openConversationIn(wave);

    clinton.window.conversationPane()->composer()->restoreText(QStringLiteral("From clinton."));
    QVERIFY(clinton.window.conversationPane()->composer()->requestSend());

    QVERIFY2(waitFor([&] { return sam.window.conversationPane()->body()->blockCount() == 1; }),
             qPrintable(QStringLiteral("sam's window shows %1 blocks after clinton wrote one; "
                                       "two windows over one conversation is the stage 2 gate and "
                                       "this is the step it turns on")
                            .arg(sam.window.conversationPane()->body()->blockCount())));
    QCOMPARE(sam.shownBodies(), QStringList{QStringLiteral("From clinton.")});

    // The interesting half of the gate is the other direction, and it is a *different* path:
    // sam has never submitted anything, so nothing in sam's window is optimistic. Every row on
    // sam's screen arrived from the host and was ingested.
    sam.window.conversationPane()->composer()->restoreText(QStringLiteral("From sam."));
    QVERIFY(sam.window.conversationPane()->composer()->requestSend());

    QVERIFY2(waitFor([&] { return clinton.window.conversationPane()->body()->blockCount() == 2; }),
             qPrintable(QStringLiteral("clinton's window shows %1 blocks after sam wrote one, so an "
                                       "edit does not travel back the other way")
                            .arg(clinton.window.conversationPane()->body()->blockCount())));
    QCOMPARE(clinton.shownBodies(),
             QStringList({QStringLiteral("From clinton."), QStringLiteral("From sam.")}));

    // Both windows' caches hold the same history as the host's, which is the "the wire is a view
    // of the log and not a second history" claim over three processes rather than two.
    const QList<Event> host = m_hostStore->eventsAfter(wave, Seq{0});
    QCOMPARE(clinton.store.eventsAfter(wave, Seq{0}).size(), host.size());
    QCOMPARE(sam.store.eventsAfter(wave, Seq{0}).size(), host.size());
}

void tst_optimistic::aRemoteDraftIsVisibleInTwoRealWindowsWithoutAnEvent()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Live draft"));
    QVERIFY2(made.has_value(), "the host could not create the live-draft conversation");
    const ConversationId wave = *made;
    admitSam(wave);
    QVERIFY2(hostWriter()->appendToRoot(wave, QStringLiteral("Committed paragraph")).has_value(),
             "the host could not seed the block both clients will edit");

    const Actor carol{QStringLiteral("carol@waves.local")};
    const QString carolPassword = QStringLiteral("carol-password");
    QVERIFY2(m_users->createUser(carol, QStringLiteral("Carol"), carolPassword).has_value(),
             "the non-member account could not be provisioned for the ACL gate");

    Client clinton(QDir(m_dir.path()).filePath(QStringLiteral("draft-client-c")), kClinton,
                   kClintonPassword, m_port);
    Client sam(QDir(m_dir.path()).filePath(QStringLiteral("draft-client-s")), kSam,
               kSamPassword, m_port);
    Client outsider(QDir(m_dir.path()).filePath(QStringLiteral("draft-client-outsider")), carol,
                    carolPassword, m_port);
    QObject outsiderGuard;
    int outsiderPreviews = 0;
    connect(&outsider.transport, &WaveTransport::draftPreviewed, &outsiderGuard,
            [&](const Actor &, const DraftPreview &) { ++outsiderPreviews; });
    QVERIFY2(clinton.openedCleanly(), qPrintable(clinton.openProblem));
    QVERIFY2(sam.openedCleanly(), qPrintable(sam.openProblem));
    QVERIFY2(outsider.openedCleanly(), qPrintable(outsider.openProblem));
    QVERIFY2(clinton.comeOnline(), "clinton's draft window never came online");
    QVERIFY2(sam.comeOnline(), "sam's draft window never came online");
    QVERIFY2(outsider.comeOnline(), "the non-member test window never came online");
    clinton.cache.watch(wave);
    sam.cache.watch(wave);
    outsider.cache.watch(wave);
    QVERIFY2(waitFor([&] { return clinton.store.committedSeq(wave).value >= 3
                                  && sam.store.committedSeq(wave).value >= 3; }),
             "one of the draft clients did not catch up to the seeded block");
    clinton.window.openConversationIn(wave);
    sam.window.openConversationIn(wave);
    QVERIFY2(waitFor([&] { return clinton.window.conversationPane()->body()->blockCount() == 1
                                  && sam.window.conversationPane()->body()->blockCount() == 1; }),
             "one of the real windows did not paint the committed paragraph");

    const BlockId block = sam.window.conversationPane()->body()->rendered().first().id;
    const qsizetype eventsBefore = m_hostStore->eventsAfter(wave, NoSeq).size();
    clinton.window.conversationPane()->beginEditing(block);
    auto *clintonEditor = clinton.window.conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(clintonEditor != nullptr, "clinton's real window did not open a block editor");
    clintonEditor->selectAll();
    QTest::keyClicks(clintonEditor, QStringLiteral("Draft from Clinton"));
    QVERIFY2(waitFor([&] {
                 return sam.window.conversationPane()->body()->renderedDraftsFor(block)
                     == QStringLiteral("clinton typing: Draft from Clinton│");
             }),
             "sam did not see clinton's provisional text and caret over the real socket");
    auto *samPreview = sam.window.conversationPane()->body()->findChild<QLabel *>(
        QStringLiteral("remoteDraft"));
    QVERIFY2(samPreview && samPreview->isVisibleTo(&sam.window) && samPreview->height() > 0,
             "sam's remote draft had text but no visible paintable widget");
    QCOMPARE(sam.window.conversationPane()->displayedBody(block), QStringLiteral("Committed paragraph"));
    QCOMPARE(m_hostStore->eventsAfter(wave, NoSeq).size(), eventsBefore);
    QVERIFY2(sam.window.grab().save(QDir::temp().filePath(QStringLiteral("wave-t303-sam.png"))),
             "could not capture sam's real-window remote-draft screenshot");

    QTest::keyClick(clintonEditor, Qt::Key_Escape);
    QVERIFY2(waitFor([&] { return sam.window.conversationPane()->body()->renderedDraftsFor(block).isEmpty(); }),
             "sam's window kept clinton's draft after Escape withdrew it");

    sam.window.conversationPane()->beginEditing(block);
    auto *samEditor = sam.window.conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(samEditor != nullptr, "sam's real window did not open a block editor");
    samEditor->selectAll();
    QTest::keyClicks(samEditor, QStringLiteral("Draft from Sam"));
    QVERIFY2(waitFor([&] {
                 return clinton.window.conversationPane()->body()->renderedDraftsFor(block)
                     == QStringLiteral("sam typing: Draft from Sam│");
             }),
             "clinton did not see sam's provisional text and caret over the real socket");
    QVERIFY2(clinton.window.grab().save(QDir::temp().filePath(QStringLiteral("wave-t303-clinton.png"))),
             "could not capture clinton's real-window remote-draft screenshot");
    QCOMPARE(m_hostStore->eventsAfter(wave, NoSeq).size(), eventsBefore);

    QVERIFY2(waitFor([&] { return m_hostStore->eventsAfter(wave, NoSeq).size() == eventsBefore + 1; }),
             "sam's pause did not append exactly one ordinary durable edit");
    const Event samCommit = m_hostStore->eventsAfter(wave, NoSeq).last();
    QVERIFY2(std::holds_alternative<ApplyDelta>(samCommit.operation),
             "the hosted editor must send a durable block.apply_delta over protocol v2");
    QVERIFY2(waitFor([&] {
                 return clinton.window.conversationPane()->displayedBody(block)
                            == QStringLiteral("Draft from Sam")
                        && sam.window.conversationPane()->displayedBody(block)
                               == QStringLiteral("Draft from Sam")
                        && clinton.window.conversationPane()->body()->renderedDraftsFor(block).isEmpty();
             }),
             "sam's pause did not converge both windows or withdraw the provisional copy");

    clinton.window.conversationPane()->beginEditing(block);
    clintonEditor = clinton.window.conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(clintonEditor != nullptr, "clinton could not reopen the committed paragraph");
    clintonEditor->selectAll();
    QTest::keyClicks(clintonEditor, QStringLiteral("Final from Clinton"));
    QVERIFY2(waitFor([&] {
                 return sam.window.conversationPane()->body()->renderedDraftsFor(block)
                     == QStringLiteral("clinton typing: Final from Clinton│");
             }),
             "sam did not see clinton's second provisional edit before its pause");
    QCOMPARE(m_hostStore->eventsAfter(wave, NoSeq).size(), eventsBefore + 1);
    QVERIFY2(waitFor([&] { return m_hostStore->eventsAfter(wave, NoSeq).size() == eventsBefore + 2; }),
             "clinton's pause did not append exactly one ordinary durable edit");
    const Event clintonCommit = m_hostStore->eventsAfter(wave, NoSeq).last();
    QVERIFY2(std::holds_alternative<ApplyDelta>(clintonCommit.operation),
             "the second hosted editor commit must also be a durable delta");
    QVERIFY2(waitFor([&] {
                 return clinton.window.conversationPane()->displayedBody(block)
                            == QStringLiteral("Final from Clinton")
                        && sam.window.conversationPane()->displayedBody(block)
                               == QStringLiteral("Final from Clinton")
                        && sam.window.conversationPane()->body()->renderedDraftsFor(block).isEmpty();
             }),
             "clinton's accepted pause failed to converge the two real windows");

    Client fresh(QDir(m_dir.path()).filePath(QStringLiteral("draft-client-fresh")), kSam,
                 kSamPassword, m_port);
    QVERIFY2(fresh.openedCleanly(), qPrintable(fresh.openProblem));
    QVERIFY2(fresh.comeOnline(), "a fresh client could not connect after the pause commits");
    fresh.cache.watch(wave);
    QVERIFY2(waitFor([&] { return fresh.store.committedSeq(wave).value >= eventsBefore + 2; }),
             "the fresh client did not replay the accepted edits");
    fresh.window.openConversationIn(wave);
    QVERIFY2(waitFor([&] {
                 return fresh.window.conversationPane()->displayedBody(block)
                     == QStringLiteral("Final from Clinton");
             }),
             "the fresh client did not show the durable final body");
    QVERIFY2(fresh.window.conversationPane()->body()->renderedDraftsFor(block).isEmpty(),
             "the fresh client received an old ephemeral preview as backlog");
    QCOMPARE(m_hostStore->eventsAfter(wave, NoSeq).size(), eventsBefore + 2);
    QCOMPARE(outsiderPreviews, 0);
    QVERIFY2(!outsider.source.conversation(wave).has_value()
                 && outsider.store.eventsAfter(wave, NoSeq).isEmpty(),
             "a non-member cache received content from the private conversation");
    QVERIFY2(fresh.window.grab().save(QDir::temp().filePath(QStringLiteral("wave-t304-fresh.png"))),
             "could not capture the fresh client's committed-only window");

    // A lost link commits the edit to the durable local queue. Keep its local
    // editor state visible and leave the canonical host log untouched.
    clinton.window.conversationPane()->beginEditing(block);
    clintonEditor = clinton.window.conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(clintonEditor != nullptr, "the offline edit could not open its editor");
    clintonEditor->selectAll();
    QTest::keyClicks(clintonEditor, QStringLiteral("unsaved offline words"));
    clinton.transport.disconnectFromHost();
    QVERIFY2(waitFor([&] { return clinton.transport.isOffline(); }),
             "the transport did not report the deliberately disconnected link");
    QVERIFY2(waitFor([&] { return clinton.source.pendingOperationCount().value_or(-1) == 1; }),
             "the offline pause did not commit its operation to the durable queue");
    QVERIFY2(clinton.window.conversationPane()->composer()->errorText().isEmpty(),
             "a durably queued pause was reported as unsaved");
    QVERIFY2(clinton.window.conversationPane()->body()->editingStatusText()
                 .contains(QStringLiteral("Saved on this device")),
             "the editor did not report durable local storage before host acceptance");
    QCOMPARE(clinton.window.conversationPane()->body()->editingText(),
             QStringLiteral("unsaved offline words"));
    QCOMPARE(m_hostStore->eventsAfter(wave, NoSeq).size(), eventsBefore + 2);
    QVERIFY2(clinton.window.grab().save(QDir::temp().filePath(QStringLiteral("wave-t1003-queued-edit.png"))),
             "could not capture the durably queued edit state");

    clinton.transport.connectToHost();
    QVERIFY2(waitFor([&] { return !clinton.transport.isOffline(); }),
             "the edit client did not reconnect after its local save");
    QVERIFY2(waitFor([&] { return clinton.source.pendingOperationCount().value_or(-1) == 0
                                  && clinton.window.conversationPane()->body()->editingStatusText()
                                      == QStringLiteral("Saved to the wave."); }),
             qPrintable(QStringLiteral("the queued edit did not change to accepted status: %1")
                            .arg(clinton.window.conversationPane()->body()->editingStatusText())));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *acceptedStatus = clinton.window.conversationPane()->body()->findChild<QLabel *>(
        QStringLiteral("blockEditorStatus"));
    QVERIFY2(acceptedStatus && acceptedStatus->isVisible()
                 && acceptedStatus->text() == QStringLiteral("Saved to the wave."),
             "the visible editor status did not confirm the accepted host receipt");
    QCOMPARE(m_hostStore->eventsAfter(wave, NoSeq).size(), eventsBefore + 3);
    QVERIFY2(clinton.window.grab().save(QDir::temp().filePath(QStringLiteral("wave-t1003-accepted-edit.png"))),
             "could not capture the host-accepted edit state");
}

void tst_optimistic::concurrentTextEditsThroughTwoWindowsSurviveEitherArrivalOrder()
{
    const auto exerciseOrder = [this](const QString &title, bool clintonFirst) {
        const auto made = makeWave(title);
        QVERIFY2(made.has_value(), "the host could not create the concurrent-edit conversation");
        const ConversationId wave = *made;
        admitSam(wave);
        const auto block = hostWriter()->appendToRoot(
            wave, QStringLiteral("before bold and link after"));
        QVERIFY2(block.has_value(), "the host could not seed the shared paragraph");

        Client clinton(QDir(m_dir.path()).filePath(title + QStringLiteral("-client-c")), kClinton,
                       kClintonPassword, m_port);
        Client sam(QDir(m_dir.path()).filePath(title + QStringLiteral("-client-s")), kSam,
                   kSamPassword, m_port);
        QVERIFY2(clinton.openedCleanly(), qPrintable(clinton.openProblem));
        QVERIFY2(sam.openedCleanly(), qPrintable(sam.openProblem));
        QVERIFY2(clinton.comeOnline(), "clinton's real window did not connect");
        QVERIFY2(sam.comeOnline(), "sam's real window did not connect");
        clinton.cache.watch(wave);
        sam.cache.watch(wave);
        QVERIFY2(waitFor([&] { return clinton.store.committedSeq(wave).value >= 3
                                      && sam.store.committedSeq(wave).value >= 3; }),
                 "both real clients did not replay the common edit prefix");
        clinton.window.openConversationIn(wave);
        sam.window.openConversationIn(wave);
        QVERIFY2(waitFor([&] { return clinton.window.conversationPane()->body()->blockCount() == 1
                                      && sam.window.conversationPane()->body()->blockCount() == 1; }),
                 "both real windows did not render the shared paragraph");

        const auto formattedRuns = [block = *block, &wave](Client &client) {
            const auto view = client.source.conversation(wave);
            if (!view)
                return QList<InlineFormatRun>{};
            for (const ThreadSummary &thread : view->threads)
                for (const BlockSummary &summary : thread.blocks)
                    if (summary.id == block)
                        return summary.formattedRuns;
            return QList<InlineFormatRun>{};
        };
        const auto hasBoldAndLink = [&formattedRuns](Client &client) {
            bool bold = false;
            bool link = false;
            for (const InlineFormatRun &run : formattedRuns(client)) {
                bold = bold || (run.text == QStringLiteral("bold") && run.bold);
                link = link || (run.text == QStringLiteral("link")
                                && run.linkTarget == QStringLiteral("https://example.net/marks"));
            }
            return bold && link;
        };
        const auto viewHasBoldAndLink = [block = *block](const ConversationView &view) {
            for (const ThreadSummary &thread : view.threads) {
                for (const BlockSummary &summary : thread.blocks) {
                    if (summary.id != block)
                        continue;
                    bool bold = false;
                    bool link = false;
                    for (const InlineFormatRun &run : summary.formattedRuns) {
                        bold = bold || (run.text == QStringLiteral("bold") && run.bold);
                        link = link || (run.text == QStringLiteral("link")
                            && run.linkTarget == QStringLiteral("https://example.net/marks"));
                    }
                    return bold && link;
                }
            }
            return false;
        };
        const auto hasBold = [&formattedRuns](Client &client) {
            for (const InlineFormatRun &run : formattedRuns(client))
                if (run.text == QStringLiteral("bold") && run.bold)
                    return true;
            return false;
        };
        const auto bold = clinton.cache.projectionFor(wave).document().createFormatMutation(
            *block, 7, 11, InlineFormatKind::Bold, {},
            QUuid::createUuid().toString(QUuid::WithoutBraces).toLower());
        const auto link = clinton.cache.projectionFor(wave).document().createFormatMutation(
            *block, 16, 20, InlineFormatKind::Link, QStringLiteral("https://example.net/marks"),
            QUuid::createUuid().toString(QUuid::WithoutBraces).toLower());
        QVERIFY2(bold && link, "the two-client fixture must mint identity-bounded bold and link spans");
        QVERIFY2(clinton.writer.applyFormatMutation(wave, *block, *bold),
                 qPrintable(clinton.writer.lastError()));
        QVERIFY2(waitFor([&] { return hasBold(clinton) && hasBold(sam); }),
                 "the host-accepted bold mark must reach both real clients before link creation");
        QVERIFY2(clinton.writer.applyFormatMutation(wave, *block, *link),
                 qPrintable(clinton.writer.lastError()));
        QVERIFY2(waitFor([&] { return hasBoldAndLink(clinton) && hasBoldAndLink(sam); }),
                 "the host-accepted link mark must converge before the concurrent edit fixture");

        auto *clintonPane = clinton.window.conversationPane();
        auto *samPane = sam.window.conversationPane();
        const QString clintonText = QStringLiteral("before bold and link after - clinton contribution");
        const QString samText = QStringLiteral("before bold and link after - sam contribution");
        clintonPane->beginEditing(*block);
        samPane->beginEditing(*block);
        auto *clintonEditor = clinton.window.findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
        auto *samEditor = sam.window.findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
        QVERIFY2(clintonEditor && samEditor, "both users must be editing the same block in real windows");
        clintonEditor->selectAll();
        clintonEditor->setPlainText(clintonText);
        samEditor->setPlainText(samText);
        QCOMPARE(clintonEditor->toPlainText(), clintonText);
        QCOMPARE(samEditor->toPlainText(), samText);

        const qsizetype before = m_hostStore->eventsAfter(wave, NoSeq).size();
        // Mint both minimal replacement updates against the same verified prefix before either
        // submission. Pausing after the first host append controls the arrival order without
        // rebasing the second concurrent update onto it.
        const auto sharedView = clinton.source.conversation(wave);
        QVERIFY2(sharedView.has_value(), "clinton's cache lost the shared conversation before editing");
        const Revision sharedRevision = sharedView->threads.first().blocks.first().revision;
        const auto clintonUpdate = clinton.cache.createTextReplacementUpdate(
            wave, *block, sharedRevision, clintonText);
        const auto samUpdate = sam.cache.createTextReplacementUpdate(
            wave, *block, sharedRevision, samText);
        QVERIFY2(clintonUpdate.status == DocumentUpdateStatus::Applied && !clintonUpdate.update.isEmpty(),
                 qPrintable(clintonUpdate.detail));
        QVERIFY2(samUpdate.status == DocumentUpdateStatus::Applied && !samUpdate.update.isEmpty(),
                 qPrintable(samUpdate.detail));
        clinton.writer.setTextUpdateFactory([clintonUpdate](const ConversationId &, const BlockId &,
                                                           Revision, const QString &) {
            return clintonUpdate;
        });
        sam.writer.setTextUpdateFactory([samUpdate](const ConversationId &, const BlockId &,
                                                   Revision, const QString &) {
            return samUpdate;
        });
        if (clintonFirst) {
            clintonPane->commitEdit(*block, clintonText);
            QVERIFY2(waitFor([&] { return m_hostStore->eventsAfter(wave, NoSeq).size() == before + 1; }),
                     "clinton's first concurrent update did not reach the host");
            samPane->commitEdit(*block, samText);
        } else {
            samPane->commitEdit(*block, samText);
            QVERIFY2(waitFor([&] { return m_hostStore->eventsAfter(wave, NoSeq).size() == before + 1; }),
                     "sam's first concurrent update did not reach the host");
            clintonPane->commitEdit(*block, clintonText);
        }
        QVERIFY2(waitFor([&] { return m_hostStore->eventsAfter(wave, NoSeq).size() == before + 2; }),
                 "the host did not durably append both concurrent editor updates");
        const QList<Event> committed = m_hostStore->eventsAfter(wave, NoSeq);
        QVERIFY2(std::holds_alternative<ApplyDelta>(committed.at(before).operation)
                     && std::holds_alternative<ApplyDelta>(committed.at(before + 1).operation),
                 "the two hosted editor commits must cross the socket as block.apply_delta");
        QCOMPARE(committed.at(before).actor, clintonFirst ? kClinton : kSam);
        QCOMPARE(committed.at(before + 1).actor, clintonFirst ? kSam : kClinton);

        QVERIFY2(waitFor([&] {
                     const QString clintonBody = clintonPane->displayedBody(*block);
                     const QString samBody = samPane->displayedBody(*block);
                     const auto containsBoth = [](const QString &text) {
                         return text.contains(QStringLiteral("clinton contribution"))
                             && text.contains(QStringLiteral("sam contribution"));
                     };
                     return containsBoth(clintonBody) && samBody == clintonBody;
                 }),
                 "both real windows did not converge with both concurrent contributions");
        QVERIFY2(hasBoldAndLink(clinton) && hasBoldAndLink(sam),
                 "unrelated text edits must preserve identity-bounded bold and link runs in both clients");
        const QString mergedBody = clintonPane->displayedBody(*block);

        Client fresh(QDir(m_dir.path()).filePath(title + QStringLiteral("-fresh")), kSam,
                     kSamPassword, m_port);
        QVERIFY2(fresh.openedCleanly(), qPrintable(fresh.openProblem));
        QVERIFY2(fresh.comeOnline(), "a fresh client could not negotiate protocol v2");
        fresh.cache.watch(wave);
        QVERIFY2(waitFor([&] { return fresh.store.committedSeq(wave) == committed.last().seq; }),
                 "the fresh client did not replay both accepted concurrent updates");
        const QList<Event> replayed = fresh.store.eventsAfter(wave, NoSeq);
        QCOMPARE(replayed.size(), committed.size());
        for (qsizetype i = 0; i < committed.size(); ++i) {
            QCOMPARE(Canonical::eventId(replayed.at(i)), committed.at(i).id);
            QCOMPARE(replayed.at(i).historyHash.bytes(), committed.at(i).historyHash.bytes());
        }
        const auto beforeConcurrent = fresh.source.conversation(wave, committed.at(before - 1).seq);
        QVERIFY2(beforeConcurrent.has_value(), "the fresh source could not replay the pre-edit cut");
        QCOMPARE(beforeConcurrent->threads.first().blocks.first().body,
                 QStringLiteral("before bold and link after"));
        QVERIFY2(viewHasBoldAndLink(*beforeConcurrent),
                 "the historical cut must preserve bold and link marks before concurrent text changes");
        QVERIFY2(hasBoldAndLink(fresh), "fresh event replay must retain the accepted format state");
        fresh.window.openConversationIn(wave);
        QVERIFY2(waitFor([&] {
                     return fresh.window.conversationPane()->displayedBody(*block) == mergedBody;
                 }),
                 "a fresh replay did not reconstruct both concurrent contributions");

        EventStore restarted(QDir(m_dir.path()).filePath(QStringLiteral("host/wave.db")));
        restarted.setDocumentFactory([](const ConversationId &conversation) {
            return std::make_unique<CollabTextAdapter::CollabTextDocument>(conversation, 1);
        });
        const auto restartFailure = restarted.open();
        QVERIFY2(!restartFailure.has_value(), qPrintable(reasonText(restartFailure)));
        const QList<Event> afterRestart = restarted.eventsAfter(wave, NoSeq);
        QCOMPARE(afterRestart.size(), committed.size());
        for (qsizetype i = 0; i < committed.size(); ++i) {
            QCOMPARE(Canonical::eventId(afterRestart.at(i)), committed.at(i).id);
            QCOMPARE(afterRestart.at(i).historyHash.bytes(), committed.at(i).historyHash.bytes());
        }
        QVERIFY2(!restarted.historyBreakpoint(wave).has_value(),
                 "the reopened canonical history did not verify after both edits");
        const QString restartedLocalPath = QDir(m_dir.path()).filePath(title + QStringLiteral("-restart-local"));
        QVERIFY(QDir().mkpath(restartedLocalPath));
        LocalStore restartedLocal(restartedLocalPath);
        const auto localFailure = restartedLocal.open();
        QVERIFY2(!localFailure.has_value(), qPrintable(reasonText(localFailure)));
        StoreConversationSource restartedSource(restarted, nullptr, nullptr, restartedLocal);
        restartedSource.setActor(kSam);
        const auto restartedView = restartedSource.conversation(wave);
        QVERIFY2(restartedView.has_value(), "the reopened source could not materialize canonical history");
        QCOMPARE(restartedView->threads.first().blocks.first().body, mergedBody);
        QVERIFY2(viewHasBoldAndLink(*restartedView),
                 "reopened canonical history must retain both format marks");
        const auto restartedCut = restartedSource.conversation(wave, committed.at(before - 1).seq);
        QVERIFY2(restartedCut.has_value(), "the reopened source could not materialize its historical cut");
        QCOMPARE(restartedCut->threads.first().blocks.first().body,
                 QStringLiteral("before bold and link after"));
        bool boldAtCut = false;
        bool linkAtCut = false;
        for (const InlineFormatRun &run : restartedCut->threads.first().blocks.first().formattedRuns) {
            boldAtCut = boldAtCut || (run.text == QStringLiteral("bold") && run.bold);
            linkAtCut = linkAtCut || (run.text == QStringLiteral("link")
                && run.linkTarget == QStringLiteral("https://example.net/marks"));
        }
        QVERIFY2(boldAtCut && linkAtCut,
                 "historical playback cuts must reconstruct the original bold and link identities");
    };

    exerciseOrder(QStringLiteral("clinton-first"), true);
    exerciseOrder(QStringLiteral("sam-first"), false);
}

void tst_optimistic::aClientWithNoCacheCatchesUpFromTheHostOnReconnect()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Catch up"));
    QVERIFY2(made.has_value(), "the host could not create a conversation, so everything below is asserting against nothing");
    const ConversationId wave = *made;
    admitSam(wave);
    QVERIFY(hostWriter()->appendToRoot(wave, QStringLiteral("Written before this client existed."))
                .has_value());

    const QString directory = QDir(m_dir.path()).filePath(QStringLiteral("client-e"));

    // First run: come online, watch, catch up, then go away. Nothing is asserted about the
    // window — this run exists to leave a populated cache behind.
    {
        Client client(directory, kClinton, kClintonPassword, m_port);
        QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
        QVERIFY(client.comeOnline());
        QVERIFY2(client.window.statusText().contains(QStringLiteral("WebSocket: connected")),
                 qPrintable(client.window.statusText()));
        client.cache.watch(wave);
        QVERIFY2(waitFor([&] { return client.store.committedSeq(wave).value >= 3; }),
                 "the first run never caught up to the conversation the host already held");
        client.transport.disconnectFromHost();
        QVERIFY(waitFor([&] { return client.transport.isOffline(); }));
        QVERIFY2(waitFor([&] {
                     return client.window.statusText().contains(QStringLiteral("WebSocket: disconnected"));
                 }),
                 qPrintable(client.window.statusText()));
        client.transport.connectToHost();
        QVERIFY2(client.window.statusText().contains(QStringLiteral("WebSocket: connecting")),
                 qPrintable(client.window.statusText()));
        QVERIFY2(waitFor([&] { return !client.transport.isOffline(); }),
                 "the same WebSocket client did not reconnect");
        QVERIFY2(client.window.statusText().contains(QStringLiteral("WebSocket: connected")),
                 qPrintable(client.window.statusText()));
        client.transport.disconnectFromHost();
        QVERIFY(waitFor([&] { return client.transport.isOffline(); }));
    }

    // While it was away, sam said something.
    const std::optional<BlockId> said =
        hostWriter()->appendToRoot(wave, QStringLiteral("Said while clinton was away."));
    QVERIFY2(said.has_value(), "the host could not write a second paragraph, so there is no gap to catch up");

    // Second run: a **new** client object over the same cache file. Nobody calls
    // `watch`. The host's membership frame names the conversation, and that is what
    // makes the client re-ask.
    Client client(directory, kClinton, kClintonPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(),
             "the restarted client never came online, so a disconnect sweep could not have been "
             "tested at all");
    QVERIFY2(client.window.statusText().contains(QStringLiteral("WebSocket: connected")),
             qPrintable(client.window.statusText()));

    QVERIFY2(waitFor([&] { return client.cache.watched().contains(wave); }),
             "the host never told this client which conversation it is in, so a restart has "
             "nothing to re-ask and the wave stays stale");
    QVERIFY2(waitFor([&] { return client.store.committedSeq(wave).value >= 4; }),
             qPrintable(QStringLiteral("after reconnecting the cache is at seq %1 of the host's %2; "
                                       "the conversation it already knew about was never re-asked")
                            .arg(client.store.committedSeq(wave).value)
                            .arg(m_hostStore->committedSeq(wave).value)));

    client.window.openConversationIn(wave);
    QVERIFY(waitFor([&] { return client.window.conversationPane()->body()->blockCount() == 2; }));
    QCOMPARE(client.shownBodies(),
             QStringList({QStringLiteral("Written before this client existed."),
                          QStringLiteral("Said while clinton was away.")}));
}

void tst_optimistic::aClientWithAnEmptyCacheLearnsTheConversationFromTheHost()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Discover"));
    QVERIFY2(made.has_value(),
             "the host could not create a conversation, so everything below is asserting against "
             "nothing");
    const ConversationId wave = *made;
    admitSam(wave);
    QVERIFY(hostWriter()->appendToRoot(wave, QStringLiteral("Written before this client existed."))
                .has_value());

    // No `watch`. The cache holds nothing, and nobody hands it an id. The host's
    // membership frame is the only way this conversation can arrive.
    Client client(QDir(m_dir.path()).filePath(QStringLiteral("client-discover")), kClinton,
                  kClintonPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(), "the empty client never came online");

    QVERIFY2(waitFor([&] { return client.cache.watched().contains(wave); }),
             "an empty cache was never told which conversation it is in");
    QVERIFY2(waitFor([&] { return client.store.committedSeq(wave).value >= 3; }),
             "the client was told the id and never received the log behind it");
    client.window.openConversationIn(wave);
    QVERIFY(waitFor([&] { return client.window.conversationPane()->body()->blockCount() == 1; }));
    QCOMPARE(client.shownBodies(),
             QStringList{QStringLiteral("Written before this client existed.")});
}

void tst_optimistic::aQueuedOfflineEditCatchesUpBeforeRetryAfterRestart()
{
    const auto made = makeWave(QStringLiteral("Reconnect and merge"));
    QVERIFY2(made.has_value(), "the host could not create the reconnect fixture conversation");
    const ConversationId wave = *made;
    admitSam(wave);
    const auto block = hostWriter()->appendToRoot(wave, QStringLiteral("shared 🧭"));
    QVERIFY2(block.has_value(), "the host could not seed the shared paragraph");

    const QString clientDirectory = QDir(m_dir.path()).filePath(QStringLiteral("reconnect-client"));
    const QString offlineText = QStringLiteral("shared 🧭 - clinton contribution");
    const QString remoteText = QStringLiteral("shared 🧭 - sam contribution");
    QString queuedBatchId;
    QByteArray queuedPayload;
    const Seq commonPrefix = m_hostStore->committedSeq(wave);
    QCOMPARE(commonPrefix, Seq{3});

    Client remote(QDir(m_dir.path()).filePath(QStringLiteral("reconnect-remote")), kSam,
                  kSamPassword, m_port);
    QVERIFY2(remote.openedCleanly(), qPrintable(remote.openProblem));
    QVERIFY2(remote.comeOnline(), "the remote editor did not connect");
    remote.cache.watch(wave);
    QVERIFY2(waitFor([&] { return remote.store.committedSeq(wave) == commonPrefix; }),
             "the remote client did not catch up to the accepted prefix");
    remote.window.openConversationIn(wave);

    {
        Client offline(clientDirectory, kClinton, kClintonPassword, m_port);
        QVERIFY2(offline.openedCleanly(), qPrintable(offline.openProblem));
        QVERIFY2(offline.comeOnline(), "the offline-edit client did not connect");
        offline.cache.watch(wave);
        QVERIFY2(waitFor([&] { return offline.store.committedSeq(wave) == commonPrefix; }),
                 "the offline-edit client did not catch up to the accepted prefix");
        offline.window.openConversationIn(wave);
        remote.window.openConversationIn(wave);
        QVERIFY2(waitFor([&] { return offline.shownBodies().size() == 1
                                      && remote.shownBodies().size() == 1; }),
                 "both windows did not show the accepted paragraph");

        offline.transport.disconnectFromHost();
        QVERIFY2(waitFor([&] { return offline.transport.isOffline(); }),
                 "the offline-edit client did not enter the disconnected state");
        offline.window.conversationPane()->beginEditing(*block);
        offline.window.conversationPane()->commitEdit(*block, offlineText);
        QVERIFY2(waitFor([&] { return offline.source.pendingOperationCount().value_or(-1) == 1; }),
                 "the offline edit was not durably queued");

        const OutgoingBatchList pending = offline.local.retryableOutgoingBatches(kClinton);
        QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(pending),
                 "the queued batch could not be read before process restart");
        const auto &batches = std::get<QList<StoredOutgoingBatch>>(pending);
        QCOMPARE(batches.size(), 1);
        queuedBatchId = batches.first().batch.batchId;
        QCOMPARE(batches.first().batch.operations.size(), 1);
        QVERIFY2(std::holds_alternative<ApplyDelta>(batches.first().batch.operations.first()),
                 "the offline text edit was not stored as a durable document delta");
        queuedPayload = Canonical::payloadBytes(batches.first().batch.operations.first());

        remote.window.conversationPane()->beginEditing(*block);
        remote.window.conversationPane()->commitEdit(*block, remoteText);
        QVERIFY2(waitFor([&] { return m_hostStore->committedSeq(wave) == Seq{4}; }),
                 "the online client's edit did not reach the host during the outage");
        QCOMPARE(offline.store.committedSeq(wave), commonPrefix);
    }

    Client resumed(clientDirectory, kClinton, kClintonPassword, m_port);
    QVERIFY2(resumed.openedCleanly(), qPrintable(resumed.openProblem));
    Seq acceptedAtRetry = NoSeq;
    QObject guard;
    connect(&resumed.queuedTransport, &WaveTransport::pendingWorkChanged, &guard, [&] {
        const OutgoingBatchList all = resumed.local.outgoingBatches(kClinton);
        if (!std::holds_alternative<QList<StoredOutgoingBatch>>(all))
            return;
        for (const StoredOutgoingBatch &stored : std::get<QList<StoredOutgoingBatch>>(all)) {
            if (stored.batch.batchId == queuedBatchId
                && stored.state == OutgoingBatchState::InFlight)
                acceptedAtRetry = resumed.store.committedSeq(wave);
        }
    });
    QVERIFY2(resumed.comeOnline(), "the restarted client did not reconnect to the host");
    QVERIFY2(waitFor([&] { return m_hostStore->committedSeq(wave) == Seq{5}; }),
             "the host did not accept the persisted offline edit after catch-up");
    QVERIFY2(waitFor([&] { return resumed.source.pendingOperationCount().value_or(-1) == 0; }),
             "the accepted receipt did not settle the durable queue after restart");
    QCOMPARE(acceptedAtRetry, Seq{4});

    const QList<Event> hostEvents = m_hostStore->eventsAfter(wave, NoSeq);
    const QList<Event> resumedEvents = resumed.store.eventsAfter(wave, NoSeq);
    QCOMPARE(resumedEvents.size(), hostEvents.size());
    for (qsizetype i = 0; i < hostEvents.size(); ++i) {
        QCOMPARE(resumedEvents.at(i).id, hostEvents.at(i).id);
        QCOMPARE(resumedEvents.at(i).seq, hostEvents.at(i).seq);
        QCOMPARE(resumedEvents.at(i).prevHash, hostEvents.at(i).prevHash);
        QCOMPARE(resumedEvents.at(i).historyHash, hostEvents.at(i).historyHash);
        QCOMPARE(Canonical::payloadBytes(resumedEvents.at(i).operation),
                 Canonical::payloadBytes(hostEvents.at(i).operation));
    }
    QCOMPARE(hostEvents.size(), 5);
    QCOMPARE(hostEvents.last().actor, kClinton);
    QCOMPARE(Canonical::payloadBytes(hostEvents.last().operation), queuedPayload);
    QVERIFY2(waitFor([&] { return remote.store.committedSeq(wave) == Seq{5}; }),
             "the other real client did not receive the retried edit");
    remote.window.openConversationIn(wave);
    QVERIFY2(waitFor([&] {
                 const auto view = remote.source.conversation(wave);
                 return view.has_value() && resumed.source.conversation(wave).has_value()
                     && view->threads.first().blocks.first().body
                         == resumed.source.conversation(wave)->threads.first().blocks.first().body;
             }),
             "the online and restarted windows did not converge on the same merged body");

    const OutgoingBatchList settled = resumed.local.outgoingBatches(kClinton);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(settled));
    const auto &settledBatches = std::get<QList<StoredOutgoingBatch>>(settled);
    const auto it = std::find_if(settledBatches.cbegin(), settledBatches.cend(),
                                 [&](const StoredOutgoingBatch &item) {
                                     return item.batch.batchId == queuedBatchId;
                                 });
    QVERIFY(it != settledBatches.cend());
    QCOMPARE(it->state, OutgoingBatchState::Applied);
}

void tst_optimistic::aCommittedQueueBatchSurvivesAbruptProcessExit()
{
    const QString clientDirectory = QDir(m_dir.path()).filePath(QStringLiteral("crashed-queue-client"));
    QDir().mkpath(clientDirectory);
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--queue-crash-after-commit"), clientDirectory});
    QVERIFY2(child.waitForFinished(10000), "the queue writer child did not terminate");
    QCOMPARE(child.exitCode(), 73);
    const QString batchId = QString::fromUtf8(child.readAllStandardOutput()).trimmed();
    QVERIFY2(!batchId.isEmpty(), "the child did not report the committed batch id");

    LocalStore recovered(clientDirectory);
    const auto opened = recovered.open();
    QVERIFY2(!opened.has_value(), qPrintable(opened ? opened->reason : QString{}));
    const OutgoingBatchList batches = recovered.outgoingBatches(kClinton);
    QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(batches),
             "the abrupt-exit queue could not be read after restart");
    const auto &stored = std::get<QList<StoredOutgoingBatch>>(batches);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.first().batch.batchId, batchId);
    QCOMPARE(stored.first().state, OutgoingBatchState::Pending);
    QCOMPARE(stored.first().batch.operations.size(), 1);
    QVERIFY2(std::holds_alternative<RenameConversation>(stored.first().batch.operations.first()),
             "the operation bytes changed across abrupt process exit");
}

void tst_optimistic::anUncommittedQueueBatchIsNeverSubmitted()
{
    const auto made = makeWave(QStringLiteral("Queue commit boundary"));
    QVERIFY2(made.has_value(), "the host could not create the queue-boundary fixture");
    const ConversationId wave = *made;
    Client client(QDir(m_dir.path()).filePath(QStringLiteral("queue-failure-client")),
                  kClinton, kClintonPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(), "the queue-boundary client did not connect");
    client.cache.watch(wave);
    QVERIFY2(waitFor([&] { return client.store.committedSeq(wave) == Seq{1}; }),
             "the queue-boundary client did not catch up");
    client.window.openConversationIn(wave);
    QVERIFY2(waitFor([&] {
                 return client.window.conversationPane()->conversation().has_value();
             }),
             "the queue-boundary conversation did not open in the user's window");
    client.transport.disconnectFromHost();
    QVERIFY2(waitFor([&] { return client.transport.isOffline(); }),
             "the queue-boundary client did not disconnect");

    const QString connectionName = QStringLiteral("inject-queue-%1").arg(QUuid::createUuid().toString());
    {
        QSqlDatabase injection = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        injection.setDatabaseName(client.local.path());
        QVERIFY2(injection.open(), qPrintable(injection.lastError().text()));
        QSqlQuery trigger(injection);
        QVERIFY2(trigger.exec(QStringLiteral(
                     "CREATE TRIGGER reject_outgoing BEFORE INSERT ON outgoing_batch "
                     "BEGIN SELECT RAISE(ABORT,'injected queue commit failure'); END")),
                 qPrintable(trigger.lastError().text()));
        injection.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    const QString authored = QStringLiteral("keep this unsaved text editable");
    client.window.conversationPane()->composer()->restoreText(authored);
    const Seq hostBefore = m_hostStore->committedSeq(wave);
    QVERIFY2(client.window.conversationPane()->composer()->requestSend(),
             "the user could not submit the queue-boundary draft");
    QCOMPARE(client.window.conversationPane()->composer()->text(), authored);
    QVERIFY2(!client.window.conversationPane()->composer()->errorText().isEmpty(),
             "a queue commit failure did not explain that the user's text remains unsaved");
    const OutgoingBatchList queued = client.local.outgoingBatches(kClinton);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(queued));
    QVERIFY2(std::get<QList<StoredOutgoingBatch>>(queued).isEmpty(),
             "a transaction that rolled back left a durable queue row");
    QCOMPARE(m_hostStore->committedSeq(wave), hostBefore);
}

void tst_optimistic::aLostAcknowledgementRetriesTheSameBatchAfterRestart()
{
    const auto made = makeWave(QStringLiteral("Lost acknowledgement"));
    QVERIFY2(made.has_value(), "the host could not create the lost-ack fixture");
    const ConversationId wave = *made;
    admitSam(wave);
    const auto block = hostWriter()->appendToRoot(wave, QStringLiteral("shared body"));
    QVERIFY2(block.has_value(), "the host could not seed the lost-ack fixture");
    const Seq commonPrefix = m_hostStore->committedSeq(wave);
    QCOMPARE(commonPrefix, Seq{3});

    const QString clientDirectory = QDir(m_dir.path()).filePath(QStringLiteral("lost-ack-client"));
    const QString edit = QStringLiteral("shared body plus queued edit");
    QString batchId;
    QByteArray payload;
    {
        Client client(clientDirectory, kClinton, kClintonPassword, m_port);
        QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
        QVERIFY2(client.comeOnline(), "the lost-ack client did not connect");
        client.cache.watch(wave);
        QVERIFY2(waitFor([&] { return client.store.committedSeq(wave) == commonPrefix; }),
                 "the lost-ack client did not catch up");
        client.window.openConversationIn(wave);
        client.transport.disconnectFromHost();
        QVERIFY2(waitFor([&] { return client.transport.isOffline(); }),
                 "the lost-ack client did not disconnect before editing");
        client.window.conversationPane()->beginEditing(*block);
        client.window.conversationPane()->commitEdit(*block, edit);
        QVERIFY2(waitFor([&] { return client.source.pendingOperationCount().value_or(-1) == 1; }),
                 "the edit was not committed to the local queue before reconnect");

        const OutgoingBatchList beforeRetry = client.local.retryableOutgoingBatches(kClinton);
        QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(beforeRetry));
        const auto &queued = std::get<QList<StoredOutgoingBatch>>(beforeRetry);
        QCOMPARE(queued.size(), 1);
        batchId = queued.first().batch.batchId;
        payload = Canonical::payloadBytes(queued.first().batch.operations.first());

        QWebSocket *socket = client.transport.findChild<QWebSocket *>();
        QVERIFY2(socket, "the WebSocket transport did not own its client socket");
        bool acknowledgementSignalDisconnected = false;
        connect(&client.queuedTransport, &WaveTransport::pendingWorkChanged, &client.window, [&] {
            const OutgoingBatchList current = client.local.outgoingBatches(kClinton);
            if (!std::holds_alternative<QList<StoredOutgoingBatch>>(current))
                return;
            const auto &stored = std::get<QList<StoredOutgoingBatch>>(current);
            const auto active = std::find_if(stored.cbegin(), stored.cend(), [&](const auto &item) {
                return item.batch.batchId == batchId
                    && item.state == OutgoingBatchState::InFlight;
            });
            if (active == stored.cend() || acknowledgementSignalDisconnected)
                return;
            acknowledgementSignalDisconnected = QObject::disconnect(
                socket, &QWebSocket::textMessageReceived, &client.transport, nullptr);
        });
        bool acknowledgementWindowClosed = false;
        connect(m_server, &Server::SocketServer::logAppended, &client.window,
                [&](const ConversationId &appended) {
                    if (appended != wave || m_hostStore->committedSeq(wave) != Seq{4})
                        return;
                    acknowledgementWindowClosed = true;
                    client.transport.disconnectFromHost();
                });

        client.transport.connectToHost();
        QVERIFY2(waitFor([&] { return acknowledgementSignalDisconnected; }),
                 "the queue did not reach its post-catch-up send boundary");
        QVERIFY2(waitFor([&] { return acknowledgementWindowClosed; }),
                 "the server did not commit the queued batch during reconnect");
        QVERIFY2(waitFor([&] { return client.transport.isOffline(); }),
                 "the client did not observe the dropped acknowledgement connection");
        QCOMPARE(m_hostStore->committedSeq(wave), Seq{4});
        const OutgoingBatchList afterDrop = client.local.retryableOutgoingBatches(kClinton);
        QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(afterDrop));
        const auto &stillQueued = std::get<QList<StoredOutgoingBatch>>(afterDrop);
        QCOMPARE(stillQueued.size(), 1);
        QCOMPARE(stillQueued.first().batch.batchId, batchId);
        QCOMPARE(stillQueued.first().state, OutgoingBatchState::Pending);
    }

    Client resumed(clientDirectory, kClinton, kClintonPassword, m_port);
    QVERIFY2(resumed.openedCleanly(), qPrintable(resumed.openProblem));
    QVERIFY2(resumed.comeOnline(), "the restarted lost-ack client did not reconnect");
    QVERIFY2(waitFor([&] { return resumed.store.committedSeq(wave) == Seq{4}; }),
             "the restarted client did not catch up before exact retry");
    QVERIFY2(waitFor([&] { return resumed.source.pendingOperationCount().value_or(-1) == 0; }),
             "the retained applied receipt did not settle the retried local batch");
    QCOMPARE(m_hostStore->committedSeq(wave), Seq{4});
    const QList<Event> events = m_hostStore->eventsAfter(wave, NoSeq);
    QCOMPARE(events.size(), 4);
    QCOMPARE(Canonical::payloadBytes(events.last().operation), payload);
    QCOMPARE(events.last().actor, kClinton);
}

void tst_optimistic::twoOfflineWritersMergeAfterBothRestart()
{
    const auto made = makeWave(QStringLiteral("Two offline writers"));
    QVERIFY2(made.has_value(), "the host could not create the two-writer fixture");
    const ConversationId wave = *made;
    admitSam(wave);
    const auto block = hostWriter()->appendToRoot(wave, QStringLiteral("shared sentence"));
    QVERIFY2(block.has_value(), "the host could not seed the shared document");
    const Seq commonPrefix = m_hostStore->committedSeq(wave);
    QCOMPARE(commonPrefix, Seq{3});

    const QString aliceDirectory = QDir(m_dir.path()).filePath(QStringLiteral("offline-alice"));
    const QString samDirectory = QDir(m_dir.path()).filePath(QStringLiteral("offline-sam"));
    const QString aliceEdit = QStringLiteral("shared sentence from Alice");
    const QString samEdit = QStringLiteral("shared sentence from Sam");
    {
        Client alice(aliceDirectory, kClinton, kClintonPassword, m_port);
        Client sam(samDirectory, kSam, kSamPassword, m_port);
        QVERIFY2(alice.openedCleanly(), qPrintable(alice.openProblem));
        QVERIFY2(sam.openedCleanly(), qPrintable(sam.openProblem));
        QVERIFY2(alice.comeOnline(), "Alice did not connect before going offline");
        QVERIFY2(sam.comeOnline(), "Sam did not connect before going offline");
        alice.cache.watch(wave);
        sam.cache.watch(wave);
        QVERIFY2(waitFor([&] { return alice.store.committedSeq(wave) == commonPrefix
                                      && sam.store.committedSeq(wave) == commonPrefix; }),
                 "both writers must start from the same accepted prefix");
        alice.window.openConversationIn(wave);
        sam.window.openConversationIn(wave);
        alice.transport.disconnectFromHost();
        sam.transport.disconnectFromHost();
        QVERIFY2(waitFor([&] { return alice.transport.isOffline() && sam.transport.isOffline(); }),
                 "both clients must be offline before either edit");

        alice.window.conversationPane()->beginEditing(*block);
        alice.window.conversationPane()->commitEdit(*block, aliceEdit);
        sam.window.conversationPane()->beginEditing(*block);
        sam.window.conversationPane()->commitEdit(*block, samEdit);
        QVERIFY2(waitFor([&] { return alice.source.pendingOperationCount().value_or(-1) == 1
                                      && sam.source.pendingOperationCount().value_or(-1) == 1; }),
                 "both offline edits must be durably queued");
        QCOMPARE(m_hostStore->committedSeq(wave), commonPrefix);
    }

    Client aliceRestarted(aliceDirectory, kClinton, kClintonPassword, m_port);
    Client samRestarted(samDirectory, kSam, kSamPassword, m_port);
    QVERIFY2(aliceRestarted.openedCleanly(), qPrintable(aliceRestarted.openProblem));
    QVERIFY2(samRestarted.openedCleanly(), qPrintable(samRestarted.openProblem));
    QVERIFY2(aliceRestarted.comeOnline(), "restarted Alice did not reconnect");
    QVERIFY2(samRestarted.comeOnline(), "restarted Sam did not reconnect");
    QVERIFY2(waitFor([&] { return m_hostStore->committedSeq(wave) == Seq{5}; }),
             "the host did not accept both offline writers' batches");
    QVERIFY2(waitFor([&] {
                 return aliceRestarted.source.pendingOperationCount().value_or(-1) == 0
                     && samRestarted.source.pendingOperationCount().value_or(-1) == 0;
             }),
             "both durable queues must settle after their host receipts");
    QVERIFY2(waitFor([&] { return aliceRestarted.store.committedSeq(wave) == Seq{5}
                                  && samRestarted.store.committedSeq(wave) == Seq{5}; }),
             "both restarted clients must hold the same accepted frontier");

    const auto aliceView = aliceRestarted.source.conversation(wave);
    const auto samView = samRestarted.source.conversation(wave);
    QVERIFY(aliceView.has_value());
    QVERIFY(samView.has_value());
    const QString aliceBody = aliceView->threads.first().blocks.first().body;
    const QString samBody = samView->threads.first().blocks.first().body;
    QCOMPARE(aliceBody, samBody);
    QVERIFY2(aliceBody.contains(QStringLiteral("Alice")) && aliceBody.contains(QStringLiteral("Sam")),
             qPrintable(QStringLiteral("merged body lost an offline contribution: %1").arg(aliceBody)));
    const QList<Event> hostEvents = m_hostStore->eventsAfter(wave, NoSeq);
    const QList<Event> aliceEvents = aliceRestarted.store.eventsAfter(wave, NoSeq);
    const QList<Event> samEvents = samRestarted.store.eventsAfter(wave, NoSeq);
    QCOMPARE(hostEvents.size(), 5);
    QCOMPARE(aliceEvents.size(), hostEvents.size());
    QCOMPARE(samEvents.size(), hostEvents.size());
    for (qsizetype i = 0; i < hostEvents.size(); ++i) {
        for (const Event *replica : {&aliceEvents.at(i), &samEvents.at(i)}) {
            QCOMPARE(replica->id, hostEvents.at(i).id);
            QCOMPARE(replica->seq, hostEvents.at(i).seq);
            QCOMPARE(replica->prevHash, hostEvents.at(i).prevHash);
            QCOMPARE(replica->historyHash, hostEvents.at(i).historyHash);
            QCOMPARE(Canonical::payloadBytes(replica->operation),
                     Canonical::payloadBytes(hostEvents.at(i).operation));
        }
    }
}

void tst_optimistic::aRevokedParticipantKeepsQueuedWorkWithoutUploading()
{
    // Sam owns this conversation so the host can revoke Clinton while Clinton is offline.
    m_hostTransport->setActor(kSam);
    m_writer->setActor(kSam);
    const auto made = m_writer->createConversation(Host{QStringLiteral("waves.local")},
                                                   QStringLiteral("Membership revocation"));
    QVERIFY2(made.has_value(), "Sam could not create the revocation fixture");
    const ConversationId wave = *made;
    QVERIFY2(m_writer->addParticipant(wave, kClinton, Role::Participant),
             "Sam could not admit Clinton to the revocation fixture");
    const auto block = m_writer->appendToRoot(wave, QStringLiteral("authorized prefix"));
    QVERIFY2(block.has_value(), "Sam could not seed the revocation fixture");
    const Seq authorizedPrefix = m_hostStore->committedSeq(wave);
    QCOMPARE(authorizedPrefix, Seq{3});

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("revoked-client")),
                  kClinton, kClintonPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(), "Clinton did not connect before revocation");
    client.cache.watch(wave);
    QVERIFY2(waitFor([&] { return client.store.committedSeq(wave) == authorizedPrefix; }),
             "Clinton did not catch up while authorized");
    client.window.openConversationIn(wave);
    client.transport.disconnectFromHost();
    QVERIFY2(waitFor([&] { return client.transport.isOffline(); }),
             "Clinton did not disconnect before revocation");
    client.window.conversationPane()->beginEditing(*block);
    client.window.conversationPane()->commitEdit(*block, QStringLiteral("offline unauthorized edit"));
    QVERIFY2(waitFor([&] { return client.source.pendingOperationCount().value_or(-1) == 1; }),
             "the offline work was not durably queued before revocation");

    m_hostTransport->setActor(kSam);
    m_writer->setActor(kSam);
    QVERIFY2(m_writer->removeParticipant(wave, kClinton),
             "Sam could not revoke Clinton while the client was offline");
    const Seq revokedFrontier = m_hostStore->committedSeq(wave);
    QCOMPARE(revokedFrontier, Seq{4});

    bool membershipRefreshed = false;
    connect(&client.queuedTransport, &WaveTransport::membershipAnnounced, &client.window,
            [&](const QList<ConversationId> &membership) {
                membershipRefreshed = !membership.contains(wave);
            });
    client.transport.connectToHost();
    QVERIFY2(waitFor([&] { return membershipRefreshed; }),
             "the reconnect session did not replace membership before sender decisions");
    QCoreApplication::processEvents(QEventLoop::AllEvents, 500);
    QCOMPARE(m_hostStore->committedSeq(wave), revokedFrontier);
    QCOMPARE(client.source.pendingOperationCount().value_or(-1), 1);
    const OutgoingBatchList pending = client.local.outgoingBatches(kClinton);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(pending));
    const auto &retained = std::get<QList<StoredOutgoingBatch>>(pending);
    QCOMPARE(retained.size(), 1);
    QCOMPARE(retained.first().state, OutgoingBatchState::Pending);
}

void tst_optimistic::aTerminalHostRefusalBlocksLaterQueuedBatches()
{
    const auto made = makeWave(QStringLiteral("Terminal queue blocker"));
    QVERIFY2(made.has_value(), "the host could not create the terminal-batch fixture");
    const ConversationId wave = *made;
    admitSam(wave);

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("terminal-client")),
                  kSam, kSamPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(), "the non-owner client did not connect");
    client.cache.watch(wave);
    QVERIFY2(waitFor([&] { return client.store.committedSeq(wave) == Seq{2}; }),
             "the non-owner client did not catch up");

    const OperationBatch refused = OperationBatch::create(wave, {RemoveParticipant{kClinton}});
    const OperationBatch dependent =
        OperationBatch::create(wave, {RenameConversation{QStringLiteral("must remain queued")} });
    QList<OperationOutcome> firstOutcome;
    connect(&client.queuedTransport, &WaveTransport::batchResolved, &client.window,
            [&](const ConversationId &, const QString &batchId,
                const QList<OperationOutcome> &outcomes) {
                if (batchId == refused.batchId)
                    firstOutcome = outcomes;
            });
    const Seq hostBefore = m_hostStore->committedSeq(wave);
    client.queuedTransport.submit(refused);
    QVERIFY2(waitFor([&] { return !firstOutcome.isEmpty(); }),
             "the host did not return a terminal authorization result");
    QCOMPARE(firstOutcome.size(), 1);
    QVERIFY2(std::holds_alternative<Refusal>(firstOutcome.first()),
             "the non-owner's participant removal was not refused by the host");

    client.queuedTransport.submit(dependent);
    const OutgoingBatchList all = client.local.outgoingBatches(kSam);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(all));
    const auto &batches = std::get<QList<StoredOutgoingBatch>>(all);
    QCOMPARE(batches.size(), 2);
    QCOMPARE(batches.at(0).batch.batchId, refused.batchId);
    QCOMPARE(batches.at(0).state, OutgoingBatchState::Refused);
    QCOMPARE(batches.at(1).batch.batchId, dependent.batchId);
    QCOMPARE(batches.at(1).state, OutgoingBatchState::Pending);
    QCOMPARE(m_hostStore->committedSeq(wave), hostBefore);
}

void tst_optimistic::aTerminalHostRejectionBlocksLaterQueuedBatches()
{
    const auto made = makeWave(QStringLiteral("Terminal queue rejection"));
    QVERIFY2(made.has_value(), "the host could not create the rejected-batch fixture");
    const ConversationId wave = *made;
    admitSam(wave);
    const auto existingBlock = hostWriter()->appendToRoot(wave, QStringLiteral("already exists"));
    QVERIFY2(existingBlock.has_value(), "the host could not seed the rejected-batch fixture");

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("rejected-client")),
                  kSam, kSamPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY2(client.comeOnline(), "the member client did not connect");
    client.cache.watch(wave);
    QVERIFY2(waitFor([&] { return client.store.committedSeq(wave) == Seq{3}; }),
             "the member client did not catch up");

    InsertBlock duplicate;
    duplicate.block = *existingBlock;
    duplicate.parentThread = ThreadId{QStringLiteral("root")};
    duplicate.body = QStringLiteral("duplicate identifier");
    const OperationBatch rejected = OperationBatch::create(wave, {duplicate});
    InsertBlock dependentInsert;
    dependentInsert.block = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000099")};
    dependentInsert.parentThread = ThreadId{QStringLiteral("root")};
    dependentInsert.body = QStringLiteral("dependent contribution");
    const OperationBatch dependent = OperationBatch::create(wave, {dependentInsert});
    QList<OperationOutcome> firstOutcome;
    connect(&client.queuedTransport, &WaveTransport::batchResolved, &client.window,
            [&](const ConversationId &, const QString &batchId,
                const QList<OperationOutcome> &outcomes) {
                if (batchId == rejected.batchId)
                    firstOutcome = outcomes;
            });
    const Seq hostBefore = m_hostStore->committedSeq(wave);
    client.queuedTransport.submit(rejected);
    QVERIFY2(waitFor([&] { return !firstOutcome.isEmpty(); }),
             "the host did not return the duplicate-identity rejection");
    QCOMPARE(firstOutcome.size(), 1);
    const auto *conflict = std::get_if<Rejected>(&firstOutcome.first());
    QVERIFY2(conflict, "a duplicate block identity must be a rejection for this authorized member");
    QCOMPARE(conflict->reason, Rejected::Reason::BlockAlreadyExists);

    client.queuedTransport.submit(dependent);
    const OutgoingBatchList all = client.local.outgoingBatches(kSam);
    QVERIFY(std::holds_alternative<QList<StoredOutgoingBatch>>(all));
    const auto &batches = std::get<QList<StoredOutgoingBatch>>(all);
    QCOMPARE(batches.size(), 2);
    QCOMPARE(batches.at(0).batch.batchId, rejected.batchId);
    QCOMPARE(batches.at(0).state, OutgoingBatchState::Rejected);
    QCOMPARE(batches.at(1).batch.batchId, dependent.batchId);
    QCOMPARE(batches.at(1).state, OutgoingBatchState::Pending);
    QCOMPARE(m_hostStore->committedSeq(wave), hostBefore);
}

void tst_optimistic::aFreshClientCanCreateAConversationAndAdmitASecondClient()
{
    const Actor firstTimeActor{QStringLiteral("firsttime@waves.local")};
    const QString firstTimePassword = QStringLiteral("empty-client-password");
    QVERIFY2(m_users->createUser(firstTimeActor, QStringLiteral("First time"), firstTimePassword).has_value(),
             qPrintable(QStringLiteral("could not provision the empty-client account: %1").arg(m_users->lastError())));
    Client alice(QDir(m_dir.path()).filePath(QStringLiteral("client-create-alice")),
                 firstTimeActor, firstTimePassword, m_port);
    Client sam(QDir(m_dir.path()).filePath(QStringLiteral("client-create-sam")),
               kSam, kSamPassword, m_port);
    QVERIFY2(alice.openedCleanly(), qPrintable(alice.openProblem));
    QVERIFY2(sam.openedCleanly(), qPrintable(sam.openProblem));
    QVERIFY2(alice.comeOnline(), "the empty owner client never reached the server");
    QVERIFY2(sam.comeOnline(), "the second empty client never reached the server");
    QCOMPARE(alice.window.conversationListPane()->visibleCount(), 0);
    QVERIFY2(alice.window.conversationListPane()->createConversationButton()->isEnabled(),
             "the configured authority host and writer should enable creation in an empty client");

    QTimer::singleShot(0, [] {
        for (QWidget *topLevel : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QInputDialog *>(topLevel);
            if (!dialog)
                continue;
            dialog->setTextValue(QStringLiteral("Created from the empty client"));
            dialog->accept();
            return;
        }
    });
    QTest::mouseClick(alice.window.conversationListPane()->createConversationButton(),
                      Qt::LeftButton);

    QVERIFY2(waitFor([&] {
                 const QList<ConversationSummary> conversations = alice.source.conversations();
                 return std::any_of(conversations.cbegin(), conversations.cend(), [](const auto &item) {
                     return item.title == QStringLiteral("Created from the empty client");
                 });
             }),
             "the conversation created through the UI never appeared in its owner client");

    const QList<ConversationSummary> ownedConversations = alice.source.conversations();
    const auto created = std::find_if(ownedConversations.cbegin(), ownedConversations.cend(), [](const auto &item) {
        return item.title == QStringLiteral("Created from the empty client");
    });
    QVERIFY2(created != ownedConversations.cend(), "the created conversation must have a readable summary");
    const ConversationId conversation = created->id;
    const QList<Event> createdEvents = m_hostStore->eventsAfter(conversation, NoSeq);
    QCOMPARE(createdEvents.size(), 1);
    QCOMPARE(createdEvents.first().type(), OperationType::CreateConversation);
    QCOMPARE(createdEvents.first().actor, firstTimeActor);

    // Membership is a deliberate second action. The conversation itself was
    // created by Alice's window, not provisioned through the fixture writer.
    m_hostTransport->setActor(firstTimeActor);
    m_writer->setActor(firstTimeActor);
    QVERIFY2(m_writer->addParticipant(conversation, kSam, Role::Participant),
             "the owner could not admit the second real client");
    QVERIFY2(waitFor([&] {
                 const QList<ConversationSummary> conversations = sam.source.conversations();
                 return std::any_of(conversations.cbegin(), conversations.cend(), [&conversation](const auto &item) {
                     return item.id == conversation;
                 });
             }),
             "the newly authorized client did not learn the created conversation through membership");
    const QList<ConversationSummary> samConversations = sam.source.conversations();
    const auto visibleToSam = std::find_if(samConversations.cbegin(), samConversations.cend(),
                                           [&conversation](const auto &item) { return item.id == conversation; });
    QVERIFY2(visibleToSam != samConversations.cend(), "the authorized second client must receive a summary");
    QCOMPARE(visibleToSam->title, QStringLiteral("Created from the empty client"));
}

void tst_optimistic::privateChildLinksRequireBothMembershipsAndOpenTheChild()
{
    const Actor carol{QStringLiteral("carol@waves.local")};
    QVERIFY2(m_users->createUser(carol, QStringLiteral("Carol"), QStringLiteral("carol-password"))
                 .has_value(),
             "could not provision the parent-only test participant");

    const auto made = makeWave(QStringLiteral("Shared parent"));
    QVERIFY2(made.has_value(), "the host could not create the shared parent");
    const ConversationId parent = *made;
    QVERIFY2(hostWriter()->addParticipant(parent, carol, Role::Participant),
             "Carol could not be added to the parent");
    const auto anchor = hostWriter()->appendToRoot(parent, QStringLiteral("shared anchor"));
    QVERIFY2(anchor.has_value(), "the parent anchor block could not be created");

    Client alice(QDir(m_dir.path()).filePath(QStringLiteral("private-alice")), kClinton,
                 kClintonPassword, m_port);
    Client childOnly(QDir(m_dir.path()).filePath(QStringLiteral("private-bob")), kSam,
                     kSamPassword, m_port);
    Client parentOnly(QDir(m_dir.path()).filePath(QStringLiteral("private-carol")), carol,
                      QStringLiteral("carol-password"), m_port);
    QVERIFY2(alice.openedCleanly(), qPrintable(alice.openProblem));
    QVERIFY2(childOnly.openedCleanly(), qPrintable(childOnly.openProblem));
    QVERIFY2(parentOnly.openedCleanly(), qPrintable(parentOnly.openProblem));
    QVERIFY2(alice.comeOnline(), "Alice's client did not connect");
    QVERIFY2(childOnly.comeOnline(), "Bob's child-only client did not connect");
    QVERIFY2(parentOnly.comeOnline(), "Carol's client did not connect");
    alice.window.openConversationIn(parent);
    alice.window.conversationPane()->body()->revealChrome(*anchor);
    QVERIFY2(waitFor([&] { return alice.window.conversationPane()->hasConversation()
                                  && alice.window.conversationPane()->body()->
                                         findChild<QPushButton *>(QStringLiteral("createPrivateReplyButton"))
                                         != nullptr; }),
             "Alice did not see the private-reply action on the anchored paragraph");
    auto *createPrivateReply = alice.window.conversationPane()->body()->
        findChild<QPushButton *>(QStringLiteral("createPrivateReplyButton"));
    QVERIFY2(createPrivateReply && createPrivateReply->isVisible(),
             "the anchored paragraph's private-reply action was not visible");
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<PrivateReplyDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        dialog->findChild<QLineEdit *>(QStringLiteral("privateReplyTitle"))
            ->setText(QStringLiteral("Private child"));
        dialog->findChild<QLineEdit *>(QStringLiteral("privateReplyAdditionalInvitees"))
            ->setText(kSam.address);
        auto *participants = dialog->findChild<QListWidget *>(QStringLiteral("privateReplyParticipants"));
        for (int row = 0; participants && row < participants->count(); ++row) {
            if (participants->item(row)->text() == kSam.address)
                participants->item(row)->setCheckState(Qt::Checked);
        }
        dialog->findChild<QDialogButtonBox *>(QStringLiteral("privateReplyButtons"))
            ->button(QDialogButtonBox::Save)->click();
    });
    QTest::mouseClick(createPrivateReply, Qt::LeftButton);
    ConversationId child{QStringLiteral("missing@waves.local")};
    QVERIFY2(waitFor([&] {
                 const auto view = alice.source.conversation(parent);
                 if (!view)
                     return false;
                 for (const ThreadSummary &thread : view->threads) {
                     for (const BlockSummary &block : thread.blocks) {
                         if (block.id == *anchor && block.subConversations.size() == 1) {
                             child = block.subConversations.first().conversation;
                             return true;
                         }
                     }
                 }
                 return false;
             }),
             "the private-reply action did not create and link the child conversation");
    QPushButton *createdLink = alice.window.conversationPane()->body()->
        subConversationButtonFor(*anchor, child);
    QVERIFY2(createdLink && createdLink->isVisible(),
             "Alice did not receive an authorized link to the private reply she created");
    // Membership may arrive while the provider is still processing the initial
    // create receipt. Re-asking through the idempotent cache watch closes that
    // catch-up race without bypassing its authorization gate.
    alice.cache.watch(child);
    QVERIFY2(waitFor([&] { return alice.cache.watched().contains(child)
                                  && alice.store.committedSeq(child) >= Seq{1}; }),
             "Alice did not finish syncing the child create and invitation before writing into it");
    QTest::mouseClick(createdLink, Qt::LeftButton);
    QVERIFY2(waitFor([&] { return alice.window.openConversation()
                                  && *alice.window.openConversation() == child; }),
             "Alice could not follow the newly created private-reply link");
    QVERIFY2(waitFor([&] { return alice.cache.watched().contains(child); }),
             "Alice was not told that the newly created child belongs to her");
    alice.window.openConversationIn(parent);
    QVERIFY2(waitFor([&] { return parentOnly.cache.watched().contains(parent); }),
             "Carol did not receive the parent log");
    QVERIFY2(waitFor([&] { return childOnly.cache.watched().contains(child)
                                  && childOnly.store.committedSeq(child).value >= 2; }),
             "Bob did not receive the child log and initial invitation he was granted");
    QVERIFY2(!parentOnly.cache.watched().contains(child),
             "the server announced the private child to a parent-only client");
    QVERIFY2(!childOnly.cache.watched().contains(parent),
             "the server announced the parent to a child-only client");

    parentOnly.window.openConversationIn(parent);
    childOnly.window.openConversationIn(child);
    QVERIFY2(childOnly.window.conversationPane()->hasConversation(),
             "Bob could not open the private child to which he was invited");
    QVERIFY2(!childOnly.window.conversationPane()->body()->findChild<QPushButton *>(
                 QStringLiteral("createPrivateReplyButton")),
             "a child conversation exposed the forbidden nested private-reply action");
    QVERIFY2(!hostWriter()->removeParticipant(child, kClinton),
             "the last child owner was allowed to remove themselves");
    QVERIFY2(hostWriter()->removeParticipant(child, kSam),
             "the child owner could not remove Bob from the private reply");
    QVERIFY2(waitFor([&] { return !childOnly.cache.watched().contains(child); }),
             "Bob remained subscribed after removal from the child participant set");
    QVERIFY2(!childOnly.source.conversation(child),
             "Bob's current source exposed the revoked child after its membership update");
    childOnly.transport.disconnectFromHost();
    QVERIFY2(waitFor([&] { return childOnly.transport.isOffline(); }),
             "Bob's child-only client did not disconnect before the replay check");
    childOnly.transport.connectToHost();
    QVERIFY2(waitFor([&] { return !childOnly.transport.isOffline(); }),
             "Bob could not reconnect after child membership revocation");
    QVERIFY2(waitFor([&] { return !childOnly.cache.watched().contains(child); }),
             "reconnect restored the removed child to Bob's membership set");
    QVERIFY2(!childOnly.source.conversation(child),
             "replay exposed the revoked private child to Bob");
    childOnly.window.openConversationIn(parent);
    QVERIFY2(!childOnly.window.conversationPane()->hasConversation(),
             "Bob opened parent content through the child anchor");
    QVERIFY2(!childOnly.shownBodies().contains(QStringLiteral("shared anchor")),
             "the child-only window rendered parent content through the anchor");
    QVERIFY2(waitFor([&] { return parentOnly.store.committedSeq(parent) >= Seq{3}; }),
             "Carol did not receive the accepted parent prefix before playback");
    QVERIFY2(waitFor([&] {
                 const auto view = alice.source.conversation(parent);
                 if (!view)
                     return false;
                 for (const ThreadSummary &thread : view->threads) {
                     for (const BlockSummary &block : thread.blocks) {
                         if (block.id == *anchor && block.subConversations.size() == 1
                             && block.subConversations.first().conversation == child)
                             return true;
                     }
                 }
                 return false;
             }),
             "the authorized parent source did not derive the child link from its membership set");

    QPushButton *link = alice.window.conversationPane()->body()->subConversationButtonFor(*anchor, child);
    QVERIFY2(link && link->isVisible(), "the authorized child link was not painted on its anchor block");
    QVERIFY2(!parentOnly.window.conversationPane()->body()->subConversationButtonFor(*anchor, child),
             "the parent-only window rendered a child link");
    QVERIFY2(!parentOnly.shownBodies().contains(QStringLiteral("private child content")),
             "the parent-only window rendered child content");

    // Historical parent cuts are local ConversationSource reads. The child
    // create event lives in its own log, so no parent cut may reveal it.
    auto *playback = parentOnly.window.conversationPane()->playbackBar();
    playback->slider()->setValue(2);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY2(parentOnly.shownBodies().isEmpty(),
             "the parent-only playback cut before its anchor rendered unexpected content");
    QVERIFY2(!parentOnly.window.conversationPane()->body()->subConversationButtonFor(*anchor, child),
             "the parent-only historical cut exposed the private child id as a link");
    playback->slider()->setValue(3);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY2(parentOnly.shownBodies().contains(QStringLiteral("shared anchor")),
             "the parent-only historical cut did not render its shared anchor");
    QVERIFY2(!parentOnly.window.conversationPane()->body()->subConversationButtonFor(*anchor, child),
             "playback of the shared anchor exposed the child link to Carol");
    QVERIFY2(!parentOnly.window.conversationPane()->body()->subConversationButtonFor(*anchor, child),
             "playback of the parent disclosed the private child link");

    QTest::mouseClick(link, Qt::LeftButton);
    QVERIFY2(alice.window.openConversation().has_value()
                 && *alice.window.openConversation() == child,
             "following the private link did not navigate the window to the child id");
    QCOMPARE(alice.window.conversationPane()->renderedTitle(), QStringLiteral("Private child"));
    QVERIFY2(alice.window.conversationPane()->hasConversation(),
             "following the parent anchor did not open the authorized child");
}

void tst_optimistic::anOfflineClientKeepsDurableOptimismUntilReconnect()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Offline"));
    QVERIFY2(made.has_value(),
             "the host could not create a conversation, so everything below is asserting against "
             "nothing");
    const ConversationId wave = *made;
    admitSam(wave);

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("client-f")), kClinton, kClintonPassword,
                  m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY(client.comeOnline());
    client.cache.watch(wave);
    QVERIFY2(waitFor([&] {
                 const QList<ConversationSummary> visible = client.source.conversations();
                 const bool hasWave = std::any_of(visible.cbegin(), visible.cend(),
                                                  [&wave](const ConversationSummary &item) {
                                                      return item.id == wave;
                                                  });
                 const Seq committed = client.store.committedSeq(wave);
                 return hasWave && committed >= Seq{2};
             }),
             "the offline client did not receive this conversation's membership and accepted prefix");
    client.window.openConversationIn(wave);
    QVERIFY2(client.window.openConversation() == wave,
             "the offline client's source did not open the conversation before composing");

    // An explicit disconnect stops automatic reconnect. The durable decorator
    // keeps the optimistic contribution pending instead of withdrawing it.
    client.transport.disconnectFromHost();
    QVERIFY(waitFor([&] { return client.transport.isOffline(); }));

    const Seq hostBefore = m_hostStore->committedSeq(wave);
    client.window.conversationPane()->composer()->restoreText(QStringLiteral("Into the void."));
    QVERIFY2(client.window.conversationPane()->composer()->requestSend(),
             "the offline composer was not writable when the contribution was sent");

    QVERIFY2(waitFor([&] { return client.source.pendingOperationCount().value_or(-1) == 1; }),
             qPrintable(QStringLiteral("the offline edit did not reach the durable outgoing queue "
                                       "(pending=%1, composer error=%2, source error=%3)")
                            .arg(client.source.pendingOperationCount().value_or(-1))
                            .arg(client.window.conversationPane()->composer()->errorText(),
                                 client.source.lastError())));
    QCOMPARE(client.window.conversationPane()->pendingCount(), 1);
    QCOMPARE(client.shownBodies(),
             (QStringList{QStringLiteral("Into the void.")}));
    QVERIFY2(client.window.conversationPane()->composer()->errorText().isEmpty(),
             "a durably queued edit was reported as a terminal submission failure");
    const auto accepted = client.source.conversation(wave);
    QVERIFY(accepted.has_value());
    QVERIFY2(accepted->threads.isEmpty(),
             "the pending contribution leaked into the accepted read model");
    QCOMPARE(m_hostStore->committedSeq(wave), hostBefore);
}

void tst_optimistic::aStaleCacheIsRefusedRatherThanPatchedOver()
{
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Divergence"));
    QVERIFY2(made.has_value(),
             "the host could not create a conversation, so everything below is asserting against "
             "nothing");
    const ConversationId wave = *made;
    admitSam(wave);
    QVERIFY(hostWriter()->appendToRoot(wave, QStringLiteral("First paragraph.")).has_value());

    const QString directory = QDir(m_dir.path()).filePath(QStringLiteral("client-g"));
    const QString hostPath = QDir(m_dir.path()).filePath(QStringLiteral("host/wave.db"));

    // A first run whose only job is to leave a populated cache behind.
    {
        Client client(directory, kClinton, kClintonPassword, m_port);
        QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
        QVERIFY(client.comeOnline());
        client.cache.watch(wave);
        QVERIFY2(waitFor([&] { return client.store.committedSeq(wave).value >= 2; }),
                 "the first run never caught up, so there is no cache to fork");
        client.transport.disconnectFromHost();
        QVERIFY(waitFor([&] { return client.transport.isOffline(); }));
        QVERIFY2(client.writer.appendToRoot(wave, QStringLiteral("Must wait for a verified prefix.")).has_value(),
                 "the disconnected client could not create its queued operation");
        QVERIFY2(waitFor([&] { return client.source.pendingOperationCount().value_or(-1) == 1; }),
                 "the offline operation was not durably stored before the cache was forked");
    }

    // While it was away, the host's history was *rewritten*. Not a mistake a well-behaved server
    // makes — this is the adversarial case, and it is the one that has to fail closed, because the
    // alternative is two histories folded into one document and presented as a wave.
    //
    // The rewrite is **self-consistent**: the forged last event takes its `prev_hash` from the
    // real event before it and computes its own `history_hash` from that, so the forged cache
    // *passes its own verification*. That is the whole difficulty, and it is why "verify against
    // yourself" is not enough. The only thing that can catch this is the other end: §9.1's quoted
    // hash.
    //
    // A fork with an inconsistent chain would have been far easier to write and would have proved
    // nothing — the cache would break its own verification and `EventStore` would say so before a
    // socket was involved. This test asserts the forged log verifies, so that a mismatch below is
    // attributable to §9.1 and nothing else.
    const QString forgedPath = QDir(directory).filePath(QStringLiteral("wave.db"));
    {
        QVERIFY2(QFile::remove(forgedPath), "cannot clear the client's previous cache");
        //
        // **Snapshot with `VACUUM INTO`, not `QFile::copy`.** `EventStore::open` sets
        // `journal_mode = WAL`, so a copy taken while the host holds the file open is a copy of
        // the *schema*: the committed events are still in `wave.db-wal`, and `QFile::copy`
        // produced a 4096-byte database with no rows in `event` at all. The first version of this
        // test did exactly that and failed with "the host log holds 0 events" — a fixture fault
        // that read, for a moment, like a product defect. `VACUUM INTO` is the one way to get a
        // complete, consistent copy of a WAL database, and anybody taking a backup of a wave
        // installation needs to know that.
        {
            QSqlDatabase db = QSqlDatabase::database(QStringLiteral("wave.t204.snapshot"), false);
            if (!db.isOpen()) {
                db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                               QStringLiteral("wave.t204.snapshot"));
                db.setDatabaseName(hostPath);
                db.open();
            }
            QSqlQuery snapshot(db);
            QVERIFY2(snapshot.exec(QStringLiteral("VACUUM INTO '%1'").arg(forgedPath)),
                     qPrintable(QStringLiteral("cannot snapshot %1: %2")
                                    .arg(hostPath)
                                    .arg(snapshot.lastError().text())));
        }

        EventStore forged(forgedPath);
        forged.setDocumentFactory([](const ConversationId &conversation) {
            return std::make_unique<CollabTextAdapter::CollabTextDocument>(conversation, 1);
        });
        QVERIFY2(!forged.open().has_value(),
                 "the copy would not open, so it is not a log this build produces and the test "
                 "is invalid");

        const QList<Event> real = forged.eventsAfter(wave, Seq{0});
        // create, add_participant, insert. Pinned so a fixture that silently gained or lost an
        // operation fails here rather than three assertions later with a wrong number in it.
        QVERIFY2(real.size() == 3,
                 qPrintable(QStringLiteral("the host log holds %1 events in this conversation, "
                                           "expected 3 (create, add_participant, insert)")
                                .arg(real.size())));

        // The **last** event is the one that is replaced, not the second one. Replacing an event in
        // the middle would leave its successor's `prev_hash` pointing at a history that no longer
        // exists, and the forged log would break its own chain at the next `seq` — which is how the
        // first two attempts at this test failed, both times with "the forged log does not
        // verify", for a reason that had nothing to do with §9.1.
        const Event predecessor = real.at(real.size() - 2);
        const Event replaced = real.last();

        Event substitute;
        substitute.conversation = wave;
        substitute.actor = replaced.actor;
        substitute.seq = replaced.seq;
        substitute.occurredAt = replaced.occurredAt;
        substitute.recordedAt = replaced.recordedAt;
        InsertBlock insert;
        insert.block = BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))
                               + QStringLiteral("-4000-4000-8000-000000000000")};
        insert.parentThread = ThreadId{QStringLiteral("root")};
        insert.body = QStringLiteral("A history this host never committed.");
        substitute.operation = insert;
        substitute.prevHash = predecessor.historyHash;
        // `chainHash` takes the canonical **event** bytes, not the payload bytes — the chain covers
        // the whole envelope. Passing `payloadBytes` produces a `history_hash` that no `EventStore`
        // would ever have written, so the "self-consistent fork" would have been a broken log
        // wearing that label. `EventStore::historyBreakpoint` is what caught it.
        substitute.historyHash =
            Canonical::chainHash(substitute.prevHash, Canonical::eventBytes(substitute));
        substitute.id = Canonical::eventId(substitute);

        QSqlDatabase db = QSqlDatabase::database(QStringLiteral("wave.t204.rewrite"), false);
        if (!db.isOpen()) {
            db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                           QStringLiteral("wave.t204.rewrite"));
            db.setDatabaseName(forgedPath);
            db.open();
        }

        // §7.1's receipts go too, or a retry of the batch that wrote that `seq` would be answered
        // from a receipt naming an event this log no longer holds.
        QSqlQuery drop(db);
        QVERIFY2(drop.exec(QStringLiteral("DELETE FROM applied_batch")),
                 qPrintable(drop.lastError().text()));
        drop.prepare(QStringLiteral(
            "DELETE FROM event WHERE conversation_id = :conversation AND seq = :seq"));
        drop.bindValue(QStringLiteral(":conversation"), wave.value);
        drop.bindValue(QStringLiteral(":seq"), QVariant::fromValue<qint64>(replaced.seq.value));
        QVERIFY2(drop.exec(),
                 qPrintable(QStringLiteral("cannot remove seq %1: %2")
                                .arg(replaced.seq.value)
                                .arg(drop.lastError().text())));

        QSqlQuery put(db);
        put.prepare(QStringLiteral(
            "INSERT INTO event (conversation_id, seq, event_id, type, actor, occurred_at, "
            "recorded_at, payload, prev_hash, history_hash, origin_host) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
        put.addBindValue(wave.value);
        put.addBindValue(QVariant::fromValue<qint64>(substitute.seq.value));
        put.addBindValue(substitute.id.value);
        put.addBindValue(Canonical::operationTypeId(substitute.type()));
        put.addBindValue(kClinton.address);
        put.addBindValue(QVariant::fromValue<qint64>(substitute.occurredAt));
        put.addBindValue(QVariant::fromValue<qint64>(substitute.recordedAt));
        put.addBindValue(QString::fromUtf8(Canonical::payloadBytes(substitute.operation)));
        put.addBindValue(substitute.prevHash.bytes());
        put.addBindValue(substitute.historyHash.bytes());
        put.addBindValue(Host{QStringLiteral("waves.local")}.domain);
        QVERIFY2(put.exec(), qPrintable(put.lastError().text()));

        // The forged log verifies against itself. Asserted, not assumed.
        const std::optional<Seq> forkedBreak = forged.historyBreakpoint(wave);
        QVERIFY2(!forkedBreak.has_value(),
                 qPrintable(QStringLiteral("the forged log does not verify against its own bytes "
                                           "(breaks at seq %1), so a §9.1 mismatch below would "
                                           "prove nothing")
                                .arg(forkedBreak ? forkedBreak->value : 0)));
    }

    Client client(directory, kClinton, kClintonPassword, m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));

    // **Observers first, then the socket.** This ordering is the whole difference between this
    // test passing and not.
    //
    // The host's membership frame arrives with the session, and `catchUp()` runs from
    // that — inside `comeOnline()`, before it returns. A `connect(...)` written after
    // `comeOnline()` therefore misses the mismatch frames, and the wait below times out
    // on a client that is behaving perfectly.
    //
    // `main.cpp` gets this right by construction — it calls `cache.setSource()` while wiring and
    // `connectToHost()` afterwards — so this is a fixture lesson rather than a product one. But it
    // is the shape of every asynchronous test in this project, and it is exactly the sort of thing
    // that reads as "the feature is broken" when it is the harness that is late.
    int mismatches = 0;
    connect(&client.cache, &LogCache::historyMismatch, this,
            [&mismatches](const ConversationId &, Seq, const HistoryHash &, const HistoryHash &) {
                ++mismatches;
            });
    int refusals = 0;
    connect(&client.cache, &LogCache::ingestRefused, this,
            [&refusals](const ConversationId &, const QString &) { ++refusals; });

    QVERIFY2(client.comeOnline(),
             "the forked cache's client never came online, so the §9.1 request was never sent");

    // The cache holds a `seq 3` it verifies, whose `history_hash` is not the one the host computes.
    // §9.1's quote is therefore false, and the host must answer with a mismatch rather than with
    // events to be merged. A client that patched over the divergence would be folding two
    // histories into one document and calling it a wave.
    QVERIFY2(waitFor([&] { return mismatches >= 1; }),
             "a self-consistent cache whose history disagrees with the host's got events instead "
             "of a mismatch, so the two ends can diverge about the past without either noticing");

    // The subscription quotes the same hash. Both answers are mismatches, and the host
    // sends no backlog to discard. A refusal here would mean events arrived and the
    // cache had to reject them — the old subscribe path, which did not quote.
    QVERIFY2(waitFor([&] { return mismatches >= 2; }),
             qPrintable(QStringLiteral("the forked cache saw %1 mismatch(es); the request and the "
                                       "subscription must each be told the histories disagree")
                            .arg(mismatches)));
    QCOMPARE(refusals, 0);
    QCOMPARE(client.source.pendingOperationCount().value_or(-1), 1);
    QCOMPARE(m_hostStore->committedSeq(wave), Seq{3});

    // And nothing was taken on trust from it. The forged event is still exactly where it was,
    // because "refused" has to mean the cache did not advance — and it is *still* the forged one,
    // because the client's earlier events are real and the host will not re-send them.
    QCOMPARE(client.store.committedSeq(wave), Seq{3});
    const QList<Event> kept = client.store.eventsAfter(wave, Seq{2});
    QVERIFY2(kept.size() == 1,
             qPrintable(QStringLiteral("the cache holds %1 events after seq 2; it should hold only "
                                       "the one it was given")
                            .arg(kept.size())));
    QVERIFY2(std::get<InsertBlock>(kept.first().operation).body
                 == QStringLiteral("A history this host never committed."),
             "the cache's last event is not the forged one, so the refusal test did not put the "
             "forged file where it thought it did");
    const std::optional<Seq> broken = client.store.historyBreakpoint(wave);
    QVERIFY2(!broken.has_value(),
             qPrintable(QStringLiteral("the client's cache does not verify (breaks at seq %1); a "
                                       "document folded from it would be trusting a chain that "
                                       "was never checked")
                            .arg(broken ? broken->value : 0)));
}

void tst_optimistic::aTamperedEventIsRefusedAndTheCacheKeepsWhatItHad()
{
    // §9.1 is checked at two layers and T-202 already checks the wire one: a frame whose payload
    // disagrees with its own `event_id` is refused by `Wire::decode` before it is ever delivered.
    //
    // This is the layer above it, and the reason `ingestDelivered` exists at all: a client that
    // trusted the transport would store whatever arrived, and a cache is permanent enough that
    // writing a bad event once is writing it forever.
    const std::optional<ConversationId> made = makeWave(QStringLiteral("Tampered"));
    QVERIFY2(made.has_value(), "the host could not create a conversation, so everything below is asserting against nothing");
    const ConversationId wave = *made;
    admitSam(wave);
    QVERIFY(hostWriter()->appendToRoot(wave, QStringLiteral("Genuine.")).has_value());

    Client client(QDir(m_dir.path()).filePath(QStringLiteral("client-h")), kClinton, kClintonPassword,
                  m_port);
    QVERIFY2(client.openedCleanly(), qPrintable(client.openProblem));
    QVERIFY(client.comeOnline());
    client.cache.watch(wave);
    QVERIFY(waitFor([&] { return client.store.committedSeq(wave).value >= 2; }));
    client.window.openConversationIn(wave);
    QVERIFY(waitFor([&] { return client.window.conversationPane()->body()->blockCount() == 1; }));

    const Seq good = client.store.committedSeq(wave);

    // An event that claims the next `seq` and carries a body the host never sent, delivered by a
    // transport this cache trusts.
    Event forged;
    forged.conversation = wave;
    forged.actor = kSam;
    forged.seq = Seq{good.value + 1};
    InsertBlock insert;
    insert.block = BlockId{QStringLiteral("f").rightJustified(32, QLatin1Char('0'))
                           + QStringLiteral("-4000-4000-8000-000000000000")};
    insert.parentThread = ThreadId{QStringLiteral("root")};
    insert.body = QStringLiteral("Never sent.");
    forged.operation = insert;
    forged.prevHash = client.store.historyHashAt(wave, good).value_or(HistoryHash{});
    forged.historyHash = Canonical::chainHash(forged.prevHash, Canonical::eventBytes(forged));
    // **The one and only thing wrong with it.** Everything else about `forged` is exactly what a
    // well-behaved host would have sent: a contiguous `seq`, a `prev_hash` this cache already
    // holds, a `history_hash` this cache can reproduce from its own bytes. Only `id` was taken
    // from a *different* body, which is what a re-encoded or edited event looks like in flight.
    //
    // That precision is the point. A forgery that merely failed its own `history_hash` would be
    // caught by the chain check, and removing the `event_id` check would then change nothing —
    // the test would be green over a codec that never checked anything. Here the chain verifies
    // and the id does not, so the `event_id` check is the only thing standing between this event
    // and the client's permanent history.
    insert.body = QStringLiteral("Something else entirely.");
    forged.operation = insert;
    // The chain follows the body it actually carries, and `id` is deliberately **not** recomputed:
    // it still belongs to the event above. That leaves exactly one thing wrong with this event.
    forged.historyHash = Canonical::chainHash(forged.prevHash, Canonical::eventBytes(forged));

    int refusals = 0;
    connect(&client.cache, &LogCache::ingestRefused, this,
            [&refusals](const ConversationId &, const QString &) { ++refusals; });

    const StoreResult result = client.cache.ingest(wave, {forged});
    const auto *failure = std::get_if<Failed>(&result);
    QVERIFY2(failure != nullptr,
             "an event whose recorded history hash does not match its own canonical bytes was "
             "accepted into the cache");
    QVERIFY2(!failure->reason.isEmpty(),
             "the ingest was refused without a reason, so the next reader cannot tell a corrupt "
             "host from a bug in the cache");
    // **Which** guard refused it. Without this, the test is green for the wrong reason: an earlier
    // version left the `history_hash` describing the pre-substitution body, so the chain check
    // caught the forgery and the test passed *with the `event_id` check deleted* — a mutation
    // that survived. ONBOARDING's trap 19, hit exactly: several guards, one assertion.
    QVERIFY2(failure->reason.contains(QStringLiteral("does not match its own canonical bytes")),
             qPrintable(QStringLiteral("refused for '%1'; this event's history hash verifies, so "
                                       "the event_id check is the only thing that can have caught "
                                       "it, and the test is not testing that")
                            .arg(failure->reason)));
    QVERIFY2(refusals >= 1, "the refusal was not reported to anybody, so a client silently stopped "
                            "advancing");
    QCOMPARE(client.store.committedSeq(wave), good);
    // The window still shows what it legitimately held. A cache that refused the bad event by
    // throwing the conversation away would pass the assertion above and lose a paragraph off the
    // screen — refusing is not the same as forgetting.
    QVERIFY2(client.shownBodies() == QStringList{QStringLiteral("Genuine.")},
             qPrintable(QStringLiteral("after refusing a tampered event the window shows [%1]; the "
                                       "one paragraph it legitimately held was discarded with it")
                            .arg(client.shownBodies().join(QStringLiteral(", ")))));
}

void tst_optimistic::demoTextClicksHoverAndRemoteReplyDeletion()
{
    QTemporaryDir installation;
    QVERIFY2(installation.isValid(), "the gesture demo must have an isolated installation");
    QProcess host;
    host.setProcessChannelMode(QProcess::MergedChannels);
    host.start(QCoreApplication::applicationDirPath() + QStringLiteral("/wave-demo-host"),
               {installation.path()});
    QVERIFY2(host.waitForStarted(5000), "the independent-provider demo host must start");
    const auto stopHost = qScopeGuard([&] {
        host.terminate();
        if (!host.waitForFinished(5000)) { host.kill(); host.waitForFinished(5000); }
    });
    const QString endpointsPath = installation.filePath(QStringLiteral("endpoints.json"));
    const bool ready = waitFor([&] { return QFile::exists(endpointsPath)
        || host.state() == QProcess::NotRunning; }, 30000);
    const QString diagnostic = QString::fromUtf8(host.readAll());
    QVERIFY2(ready && QFile::exists(endpointsPath), qPrintable(diagnostic));
    QFile endpointsFile(endpointsPath);
    QVERIFY2(endpointsFile.open(QIODevice::ReadOnly), "the demo endpoints must be readable");
    const auto endpoints = QJsonDocument::fromJson(endpointsFile.readAll()).object();
    const auto alphaPort = static_cast<quint16>(endpoints.value(QStringLiteral("alpha")).toInt());
    const auto betaPort = static_cast<quint16>(endpoints.value(QStringLiteral("beta")).toInt());
    Client alice(installation.filePath(QStringLiteral("alice-client")),
                 Actor{QStringLiteral("alice@alpha.localhost")}, QStringLiteral("demo-alice"), alphaPort);
    Client bob(installation.filePath(QStringLiteral("bob-client")),
               Actor{QStringLiteral("bob@beta.localhost")}, QStringLiteral("demo-bob"), betaPort);
    Client carol(installation.filePath(QStringLiteral("carol-client")),
                 Actor{QStringLiteral("carol@alpha.localhost")}, QStringLiteral("demo-carol"), alphaPort);
    QVERIFY2(alice.openedCleanly() && bob.openedCleanly() && carol.openedCleanly(),
             "all three gesture clients must open their own caches");
    QVERIFY2(alice.comeOnline() && bob.comeOnline() && carol.comeOnline(),
             "all three gesture clients must authenticate through their own provider");
    const ConversationId wave{QStringLiteral("11111111111111111111111111111111@alpha.localhost")};
    const BlockId picnic{QStringLiteral("00000000-4000-4000-8000-000000000002")};
    int windowIndex = 0;
    for (Client *client : {&alice, &bob, &carol}) {
        client->window.move(30 + 1150 * windowIndex++, 30);
        QVERIFY2(waitFor([&] { return client->source.conversation(wave).has_value(); }),
                 "the seeded shared wave must arrive before clicking it");
        client->window.resize(1100, 700);
        client->window.openConversationIn(wave);
    }

    // Upload through Alice's visible action and authenticated provider session. The chooser is
    // driven as a user gesture; the accepted operation contains a typed reference only.
    const QByteArray attachmentBytes("Wave attachment\0with binary bytes",
                                     sizeof("Wave attachment\0with binary bytes") - 1);
    const QString sourcePath = installation.filePath(QStringLiteral("source-attachment.bin"));
    QFile sourceFile(sourcePath);
    QVERIFY2(sourceFile.open(QIODevice::WriteOnly), "the fixture attachment must be writable");
    QCOMPARE(sourceFile.write(attachmentBytes), qint64(attachmentBytes.size()));
    sourceFile.close();
    acceptFileDialogWithPath(sourcePath);
    QTest::mouseClick(alice.window.conversationPane()->attachFileButton(), Qt::LeftButton);
    QVERIFY2(waitFor([&] {
        const auto view = bob.source.conversation(wave);
        if (!view)
            return false;
        for (const ThreadSummary &thread : view->threads)
            for (const BlockSummary &block : thread.blocks)
                if (block.attachments.size() == 1
                    && block.attachments.first().name() == QStringLiteral("source-attachment.bin"))
                    return true;
        return false;
    }, 15000), "Alice's GUI upload and typed reference must reach Bob through the two providers");
    const auto bobAttachmentView = bob.source.conversation(wave);
    QVERIFY2(bobAttachmentView.has_value(), "Bob must have the attachment's authorized conversation view");
    std::optional<AttachmentReference> acceptedAttachment;
    for (const ThreadSummary &thread : bobAttachmentView->threads)
        for (const BlockSummary &block : thread.blocks)
            for (const AttachmentReference &reference : block.attachments)
                if (reference.name() == QStringLiteral("source-attachment.bin"))
                    acceptedAttachment = reference;
    QVERIFY2(acceptedAttachment.has_value(), "the host must accept a typed attachment reference");

    const QList<Event> attachmentHistory = bob.store.eventsAfter(wave, NoSeq);
    const auto attachmentEvent = std::find_if(attachmentHistory.cbegin(), attachmentHistory.cend(),
        [&acceptedAttachment](const Event &event) {
            const auto *insert = std::get_if<InsertBlock>(&event.operation);
            return insert && insert->body.contains(acceptedAttachment->digest());
        });
    QVERIFY2(attachmentEvent != attachmentHistory.cend(),
             "Bob's canonical cache must contain the accepted attachment reference event");
    const auto *typedInsert = std::get_if<InsertBlock>(&attachmentEvent->operation);
    QVERIFY2(typedInsert && typedInsert->bodyFormat == BodyFormat::waveBlocksJson(),
             "the attachment must be an existing typed block insertion");
    QVERIFY2(!typedInsert->body.contains(sourcePath)
                 && !typedInsert->body.toUtf8().contains(attachmentBytes),
             "canonical history must contain metadata, never a local path or file bytes");

    const QString destinationPath = installation.filePath(QStringLiteral("bob-saved-attachment.bin"));
    auto *saveButton = bob.window.conversationPane()->body()->saveAttachmentButtonFor(
        acceptedAttachment->digest());
    QVERIFY2(saveButton, "Bob's real window must render an explicit Save action for the file");
    acceptFileDialogWithPath(destinationPath);
    QTest::mouseClick(saveButton, Qt::LeftButton);
    QVERIFY2(waitFor([&] { return QFileInfo::exists(destinationPath); }, 10000),
             "Bob's Save gesture must write the authorized download to the selected destination");
    QFile savedFile(destinationPath);
    QVERIFY2(savedFile.open(QIODevice::ReadOnly), "Bob's saved attachment must be readable");
    const QByteArray savedBytes = savedFile.readAll();
    QCOMPARE(savedBytes, attachmentBytes);
    QCOMPARE(QStringLiteral("sha256:")
                 + QString::fromLatin1(QCryptographicHash::hash(savedBytes, QCryptographicHash::Sha256).toHex()),
             acceptedAttachment->digest());

    const QString capturePath = qEnvironmentVariable("WAVE_ATTACHMENT_CAPTURE");
    if (!capturePath.isEmpty()) {
        auto *scroll = bob.window.findChild<QScrollArea *>(QStringLiteral("conversationBodyScroll"));
        QVERIFY2(scroll, "the native attachment capture needs the visible conversation scroll area");
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        QVERIFY2(saveButton->isVisible(), "the Save action must be visible in the attachment capture");
        QVERIFY2(bob.window.grab().save(capturePath), "the native attachment interaction capture must save");
    }

    // Create and format a second paragraph through Alice's authenticated writer. This exercises
    // the same typed format event the server accepts, rather than handing the renderer prebuilt
    // format runs, before driving the paragraph click through the real window.
    const auto formattedBlock = alice.writer.appendToRoot(wave,
        QStringLiteral("A formatted paragraph added through the real host."));
    QVERIFY2(formattedBlock.has_value(), "Alice's authenticated writer must append a format-test paragraph");
    const auto hasFormattedParagraph = [&](Client &client) {
        const auto view = client.source.conversation(wave);
        if (!view)
            return false;
        for (const ThreadSummary &thread : view->threads) {
            for (const BlockSummary &block : thread.blocks) {
                if (block.id == *formattedBlock)
                    return std::any_of(block.formattedRuns.cbegin(), block.formattedRuns.cend(),
                                       [](const InlineFormatRun &run) { return run.bold; });
            }
        }
        return false;
    };
    QVERIFY2(waitFor([&] {
        const auto view = alice.source.conversation(wave);
        if (!view)
            return false;
        return std::any_of(view->threads.cbegin(), view->threads.cend(), [&](const ThreadSummary &thread) {
            return std::any_of(thread.blocks.cbegin(), thread.blocks.cend(), [&](const BlockSummary &block) {
                return block.id == *formattedBlock;
            });
        });
    }), "the host-accepted format-test paragraph must reach Alice's projection");
    const auto mutation = alice.cache.projectionFor(wave).document().createFormatMutation(
        *formattedBlock, 0, 9, InlineFormatKind::Bold, {},
        QUuid::createUuid().toString(QUuid::WithoutBraces).toLower());
    QVERIFY2(mutation.has_value(), "Alice's CollabText document must create a valid bold span mutation");
    const Seq beforeFormat = alice.store.committedSeq(wave);
    QVERIFY2(alice.writer.applyFormatMutation(wave, *formattedBlock, *mutation),
             qPrintable(QStringLiteral("Alice's real format operation was not submitted: %1")
                            .arg(alice.writer.lastError())));
    QVERIFY2(waitFor([&] {
        return hasFormattedParagraph(alice) && hasFormattedParagraph(bob) && hasFormattedParagraph(carol);
    }), "the accepted typed format event must reach the home and both authorized clients");
    QCOMPARE(alice.store.committedSeq(wave), Seq{beforeFormat.value + 1});
    auto *formattedBrowser = alice.window.conversationPane()->body()->findChild<QTextBrowser *>(
        QStringLiteral("blockBodyFormatted"));
    QVERIFY2(formattedBrowser && formattedBrowser->isVisible(),
             "an accepted format operation must select the formatted text renderer in Alice's real window");
    QTest::mouseClick(formattedBrowser->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(formattedBrowser->viewport()->width() / 2,
                             formattedBrowser->viewport()->height() / 2));
    auto *formattedEditor = alice.window.conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(formattedEditor && alice.window.conversationPane()->editingBlock() == formattedBlock,
             "clicking server-accepted formatted text must open its own real editor");
    QTest::keyClick(formattedEditor, Qt::Key_Escape);
    QVERIFY2(!alice.window.conversationPane()->editingBlock(),
             "Escape must close the editor opened from a host-accepted formatted paragraph");

    const auto textLabel = [](Client &client, const BlockId &block) -> QLabel * {
        for (QLabel *label : client.window.conversationPane()->body()->findChildren<QLabel *>(QStringLiteral("blockBody"))) {
            if (label->parentWidget()->property("blockId").toString() == block.value)
                return label;
        }
        return nullptr;
    };
    auto *aliceText = textLabel(alice, picnic);
    QVERIFY2(aliceText, "Alice must have picnic text to click");
    QTest::mouseClick(aliceText, Qt::LeftButton);
    auto *editor = alice.window.conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor && editor->isVisible(), "Alice's real text click must open an editor");
    editor->selectAll(); // This integration flow intentionally replaces the complete paragraph.
    QTest::keyClicks(editor, QStringLiteral("The picnic is on Monday. Edit this paragraph in either window."));
    QTest::keyClick(editor, Qt::Key_Return);
    QVERIFY2(waitFor([&] { return alice.shownBodies().contains(QStringLiteral("The picnic is on Monday. Edit this paragraph in either window."))
        && bob.shownBodies().contains(QStringLiteral("The picnic is on Monday. Edit this paragraph in either window."))
        && carol.shownBodies().contains(QStringLiteral("The picnic is on Monday. Edit this paragraph in either window.")); }, 10000),
        "Alice's typed edit must converge in the three real provider-connected windows");

    auto *bobPicnic = textLabel(bob, picnic);
    QVERIFY2(bobPicnic, "Bob must receive the accepted picnic text before editing through Beta");
    QTest::mouseClick(bobPicnic, Qt::LeftButton);
    auto *bobEditor = bob.window.conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(bobEditor && bobEditor->isVisible(), "Bob's real text click must open his editor");
    bobEditor->selectAll(); // Preserve the test's explicit full-paragraph replacement intent.
    QTest::keyClicks(bobEditor, QStringLiteral("The picnic is on Tuesday. Edited through Bob's provider."));
    QTest::keyClick(bobEditor, Qt::Key_Return);
    QVERIFY2(waitFor([&] { return alice.shownBodies().contains(QStringLiteral("The picnic is on Tuesday. Edited through Bob's provider."))
        && bob.shownBodies().contains(QStringLiteral("The picnic is on Tuesday. Edited through Bob's provider."))
        && carol.shownBodies().contains(QStringLiteral("The picnic is on Tuesday. Edited through Bob's provider.")); }, 10000),
        "Bob's real edit must commit through Beta without unsupported draft previews logging him out");

    for (int iteration = 0; iteration < 3; ++iteration) {
        auto *bobBody = bob.window.conversationPane()->body();
        auto *bobText = textLabel(bob, picnic);
        QVERIFY2(bobText, "Bob must retain the picnic paragraph before replying");
        QCoreApplication::processEvents();
        const int readingWidth = bobText->width();
        QTest::mouseMove(bobText, bobText->rect().center());
        QVERIFY2(waitFor([&] { return bobBody->replyButtonFor(picnic)->isVisible(); }),
                 "actual hover must reveal Bob's reply action");
        QCOMPARE(bobText->width(), readingWidth);
        QTest::mouseClick(bobBody->replyButtonFor(picnic), Qt::LeftButton);
        auto *replyEditor = bobBody->findChild<QPlainTextEdit *>(QStringLiteral("replyEditor"));
        QVERIFY2(replyEditor && replyEditor->isVisible(), "Bob's real Reply click must open the reply editor");
        const QString replyText = QStringLiteral("Bob's gesture reply %1").arg(iteration);
        QTest::keyClicks(replyEditor, replyText);
        QTest::keyClick(replyEditor, Qt::Key_Return);
        BlockId reply;
        const bool replyAccepted = waitFor([&] {
            const auto blocks = bobBody->rendered();
            for (const auto &block : blocks)
                if (block.body == replyText && !block.id.isNull()) reply = block.id;
            return !reply.isNull() && carol.shownBodies().contains(replyText);
        }, 20000);
        QVERIFY2(replyAccepted,
                 qPrintable(QStringLiteral("Bob's Return gesture did not produce an accepted reply: "
                                           "writer=%1; error=%2; queue=%3; editor=%4; connected=%5")
                                .arg(bob.writer.lastError(),
                                     bob.window.conversationPane()->composer()->errorText())
                                .arg(bob.source.pendingOperationCount().value_or(-1))
                                .arg(bob.window.conversationPane()->body()->replyingTo().has_value()
                                         ? QStringLiteral("open") : QStringLiteral("closed"))
                                .arg(bob.transport.isOffline() ? QStringLiteral("no") : QStringLiteral("yes"))));
        QVERIFY2(!reply.isNull(), "the accepted reply must have a canonical block identity");
        auto *bobReply = textLabel(bob, reply);
        QVERIFY2(bobReply, "Bob must render his reply before Carol deletes it");
        QTest::mouseMove(bobReply, bobReply->rect().center());
        if (iteration == 1) QTest::mouseClick(bobReply, Qt::LeftButton);
        auto *carolBody = carol.window.conversationPane()->body();
        auto *carolReply = textLabel(carol, reply);
        QVERIFY2(carolReply, "Carol must render the same accepted reply");
        QTest::mouseMove(carolReply, carolReply->rect().center());
        QVERIFY2(waitFor([&] { return carolBody->deleteButtonFor(reply)->isVisible(); }),
                 "Carol's real hover must reveal Delete");
        QTest::mouseClick(carolBody->deleteButtonFor(reply), Qt::LeftButton);
        QVERIFY2(waitFor([&] {
            for (Client *client : {&alice, &bob, &carol}) {
                const auto &state = client->cache.projectionFor(wave).state();
                const auto acceptedReply = state.blocks.constFind(reply.value);
                if (acceptedReply == state.blocks.cend() || !acceptedReply->deleted
                    || client->transport.connectionState() != ConnectionState::Online) return false;
                const auto rendered = client->window.conversationPane()->body()->rendered();
                for (const auto &block : rendered)
                    if (block.id == reply && !block.deleted) return false;
            }
            return true;
        }, 10000), "Carol's deletion must leave every client alive and online, with an accepted tombstone and no live reply");
        QVERIFY2(!bobBody->editingBlock(), "remote deletion must close Bob's editor for that reply");
    }
    const QString screenshot = qEnvironmentVariable("WAVE_GESTURE_CAPTURE");
    if (!screenshot.isEmpty()) {
        bob.window.conversationPane()->body()->revealChrome(picnic);
        QCoreApplication::processEvents();
        QVERIFY2(bob.window.grab().save(screenshot), "the actual gesture window capture must save");
    }
}

int main(int argc, char **argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    KLocalizedString::setApplicationDomain("wave");
    if (argc == 3 && QString::fromLocal8Bit(argv[1])
                          == QStringLiteral("--queue-crash-after-commit")) {
        LocalStore local(QString::fromLocal8Bit(argv[2]));
        if (local.open())
            return 71;
        const OperationBatch batch = OperationBatch::create(
            ConversationId{QStringLiteral("00000000000000000000000000000000@waves.local")},
            {RenameConversation{QStringLiteral("committed before crash")}});
        if (local.enqueueOutgoingBatch(kClinton, batch))
            return 72;
        std::puts(qPrintable(batch.batchId));
        std::fflush(stdout);
        std::_Exit(73); // Deliberately bypass Qt/SQLite destructors after the durable commit.
    }
    tst_optimistic tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_optimistic.moc"
