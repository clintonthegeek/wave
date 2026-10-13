// SPDX-License-Identifier: GPL-3.0-or-later

#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/LogCache.h"
#include "wave/QueuedWaveTransport.h"
#include "wave/StoreConversationSource.h"
#include "wave/WaveTransport.h"
#include "wave/shell/ShellWindow.h"
#include "wave/wire/WebSocketTransport.h"

#include "ConversationBody.h"
#include "ConversationComposer.h"
#include "ConversationPane.h"

#include <KLocalizedString>
#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

using namespace Wave;

namespace
{

const Actor kActor{QStringLiteral("offline@waves.local")};

struct Client
{
    explicit Client(const QString &directory)
        : store(QDir(directory).filePath(QStringLiteral("wave.db")))
        , local(directory)
        , cache(store)
        , transport(QUrl(QStringLiteral("ws://127.0.0.1:1")))
        , queuedTransport(transport, local, kActor)
        , source(store, &cache, &queuedTransport, local)
        , writer(&queuedTransport)
        , window(&source, &writer)
    {
        QDir().mkpath(directory);
        if (const auto failure = local.open()) {
            problem = failure->reason;
            return;
        }
        if (const auto failure = store.open()) {
            problem = failure->reason;
            return;
        }
        source.setActor(kActor);
        writer.setActor(kActor);
        window.setLocalActor(kActor);
        window.setAuthorityStatusSource(&queuedTransport, AuthorityLocation::Server);
    }

    EventStore store;
    LocalStore local;
    LogCache cache;
    Wire::WebSocketTransport transport;
    QueuedWaveTransport queuedTransport;
    StoreConversationSource source;
    ConversationWriter writer;
    MainWindow window;
    QString problem;
};

QStringList shownBodies(const MainWindow &window)
{
    QStringList result;
    for (const RenderedBlock &block : window.conversationPane()->body()->rendered())
        result.append(block.body);
    return result;
}

} // namespace

class tst_offline_window : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void reopenedWindowReadsAcceptedCacheAndReportsQueuedChanges();
};

void tst_offline_window::initTestCase()
{
    KLocalizedString::setApplicationDomain("wave");
}

void tst_offline_window::reopenedWindowReadsAcceptedCacheAndReportsQueuedChanges()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "temporary client directory could not be created");
    ConversationId conversation;

    // Seed one already-accepted conversation and materialize its actor-scoped
    // snapshot exactly as the remote client's local cache does after catch-up.
    {
        EventStore store(QDir(directory.path()).filePath(QStringLiteral("wave.db")));
        LocalStore local(directory.path());
        const auto localFailure = local.open();
        QVERIFY2(!localFailure.has_value(), localFailure ? qPrintable(localFailure->reason)
                                                        : "local state opened");
        const auto storeFailure = store.open();
        QVERIFY2(!storeFailure.has_value(), storeFailure ? qPrintable(storeFailure->reason)
                                                        : "event store opened");
        LogCache cache(store);
        LocalTransport transport(store, &cache);
        transport.setActor(kActor);
        ConversationWriter writer(&transport);
        writer.setActor(kActor);
        const auto created = writer.createConversation(Host{QStringLiteral("waves.local")},
                                                       QStringLiteral("Cached conversation"));
        QVERIFY2(created.has_value(), "the local host could not create the accepted conversation");
        conversation = *created;
        QVERIFY2(writer.appendToRoot(conversation, QStringLiteral("Accepted before disconnect."))
                     .has_value(),
                 "the local host could not append the accepted paragraph");
        StoreConversationSource source(store, &cache, nullptr, local);
        source.setActor(kActor);
        const auto view = source.conversation(conversation);
        QVERIFY2(view.has_value(), "the accepted local prefix could not be read for snapshot creation");
        QCOMPARE(view->threads.first().blocks.first().body,
                 QStringLiteral("Accepted before disconnect."));
    }

    const QString clientDirectory = directory.path();
    {
        Client client(clientDirectory);
        QVERIFY2(client.problem.isEmpty(), qPrintable(client.problem));
        QCOMPARE(client.transport.connectionState(), ConnectionState::Offline);
        client.window.show();
        client.window.openConversationIn(conversation);
        QCOMPARE(shownBodies(client.window), QStringList{QStringLiteral("Accepted before disconnect.")});
        QCOMPARE(client.transport.connectionState(), ConnectionState::Offline);
        const Seq acceptedPrefix = client.store.committedSeq(conversation);

        auto *composer = client.window.conversationPane()->composer();
        composer->restoreText(QStringLiteral("Queued but not accepted."));
        composer->requestSend();
        QTRY_COMPARE_WITH_TIMEOUT(client.source.pendingOperationCount().value_or(-1), 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(client.window.statusText().contains(
                                     QStringLiteral("1 change waiting to sync")), 3000);
        QVERIFY2(composer->errorText().isEmpty(),
                 "a durably queued offline edit was reported as a submission failure");
        QVERIFY2(composer->text().isEmpty(), "the queued contribution remained in the composer");
        QCOMPARE(shownBodies(client.window),
                 (QStringList{QStringLiteral("Accepted before disconnect."),
                              QStringLiteral("Queued but not accepted.")}));
        QCOMPARE(client.store.committedSeq(conversation), acceptedPrefix);
        QCOMPARE(client.transport.connectionState(), ConnectionState::Offline);
    }

    // A new window, with a fresh source and writer and an unconnected socket,
    // must read the local snapshot and make the durable queued count visible.
    Client reopened(clientDirectory);
    QVERIFY2(reopened.problem.isEmpty(), qPrintable(reopened.problem));
    QCOMPARE(reopened.transport.connectionState(), ConnectionState::Offline);
    QCOMPARE(reopened.source.pendingOperationCount().value_or(-1), 1);
    QVERIFY2(reopened.window.statusText().contains(QStringLiteral("WebSocket: disconnected")),
             qPrintable(reopened.window.statusText()));
    QVERIFY2(reopened.window.statusText().contains(QStringLiteral("1 change waiting to sync")),
             qPrintable(reopened.window.statusText()));
    reopened.window.show();
    reopened.window.openConversationIn(conversation);
    QCOMPARE(shownBodies(reopened.window), QStringList{QStringLiteral("Accepted before disconnect.")});
    QCOMPARE(reopened.transport.connectionState(), ConnectionState::Offline);
}

QTEST_MAIN(tst_offline_window)
#include "tst_offline_window.moc"
