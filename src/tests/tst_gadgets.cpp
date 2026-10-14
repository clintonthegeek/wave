// SPDX-License-Identifier: GPL-3.0-or-later

#include "ConversationBody.h"
#include "ConversationComposer.h"
#include "ConversationPane.h"
#include "PlaybackBar.h"

#include "wave/ConversationProjection.h"
#include "wave/ConversationWriter.h"
#include "wave/Document.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/StoreConversationSource.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#include "wave/wire/WebSocketTransport.h"

#include <KLocalizedString>
#include <QCheckBox>
#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QInputDialog>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QPixmap>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <memory>

using namespace Wave;

namespace {
bool waitFor(const std::function<bool()> &predicate, int timeoutMs = 6000) {
  QElapsedTimer timer;
  timer.start();
  while (!predicate() && timer.elapsed() < timeoutMs)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
  return predicate();
}

const BlockSummary *findBlock(const ConversationView &view,
                              const BlockId &block) {
  for (const ThreadSummary &thread : view.threads) {
    const auto found =
        std::find_if(thread.blocks.cbegin(), thread.blocks.cend(),
                     [&block](const BlockSummary &candidate) {
                       return candidate.id == block;
                     });
    if (found != thread.blocks.cend())
      return &*found;
  }
  return nullptr;
}

void fillChecklistDialog(const QString &label, const QStringList &items,
                         const QString &renameFirst = {}, bool removeSecond = false)
{
  QTimer::singleShot(0, [label, items, renameFirst, removeSecond] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog)
      return;
    if (auto *editor = dialog->findChild<QLineEdit *>(
            QStringLiteral("checklistLabelEditor")))
      editor->setText(label);
    auto *add = dialog->findChild<QPushButton *>(
        QStringLiteral("checklistAddItemButton"));
    auto *list = dialog->findChild<QListWidget *>(
        QStringLiteral("checklistItemsEditor"));
    if (!renameFirst.isEmpty() && list && list->count() > 0) {
      list->setCurrentRow(0);
      QTimer::singleShot(0, [renameFirst] {
        auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        if (!input)
          return;
        if (auto *editor = input->findChild<QLineEdit *>())
          editor->setText(renameFirst);
        input->accept();
      });
      if (auto *rename = dialog->findChild<QPushButton *>(
              QStringLiteral("checklistRenameItemButton")))
        rename->click();
    }
    if (removeSecond && list && list->count() > 1) {
      list->setCurrentRow(1);
      if (auto *remove = dialog->findChild<QPushButton *>(
              QStringLiteral("checklistRemoveItemButton")))
        remove->click();
    }
    for (const QString &text : items) {
      QTimer::singleShot(0, [text] {
        auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        if (!input)
          return;
        if (auto *editor = input->findChild<QLineEdit *>())
          editor->setText(text);
        input->accept();
      });
      if (add)
        add->click();
    }
    dialog->accept();
  });
}
} // namespace

class GadgetTests final : public QObject {
  Q_OBJECT

private Q_SLOTS:
  void initTestCase() { KLocalizedString::setApplicationDomain("wave"); }

  void checklistFixtureAndUnsupportedHistoryArePreserved() {
    QFile file(QString::fromUtf8(WAVE_STAGE8_FIXTURE_PATH));
    QVERIFY2(file.open(QIODevice::ReadOnly),
             "the Stage-8 fixture must be readable");
    const QJsonDocument fixture = QJsonDocument::fromJson(file.readAll());
    QVERIFY2(fixture.isObject(), "the Stage-8 fixture must be an object");
    const QJsonObject validNode = fixture.object()
                                      .value(QStringLiteral("gadgets"))
                                      .toObject()
                                      .value(QStringLiteral("valid"))
                                      .toObject();
    const QJsonArray invalidCases = fixture.object()
                                        .value(QStringLiteral("gadgets"))
                                        .toObject()
                                        .value(QStringLiteral("invalid"))
                                        .toArray();
    const QString encoded = QString::fromUtf8(
        QJsonDocument(QJsonArray{validNode}).toJson(QJsonDocument::Compact));
    QString error;
    const auto parsed = BlockBody::fromCanonicalBody(
        BodyFormat::waveBlocksJson(), encoded, &error);
    QVERIFY2(parsed.has_value(), qPrintable(error));
    QVERIFY2(!parsed->hasUnsupportedNodes(),
             "the registered checklist/v1 node must be supported");
    QCOMPARE(parsed->nodes().size(), 1);
    QVERIFY2(parsed->nodes().first().checklist.has_value(),
             "the fixture node must parse into checklist/v1 state");
    QCOMPARE(parsed->nodes().first().checklist->label, QStringLiteral("Tasks"));
    QCOMPARE(parsed->nodes().first().checklist->items.size(), 2);
    QCOMPARE(parsed->nodes().first().checklist->items.at(1).checked, true);

    const QString futureBody = QStringLiteral(
        "[ { \"type\":\"gadget\", \"version\":2, "
        "\"app\":\"checklist/v1\", \"label\":\"Tasks\", \"items\":[] } ]");
    const auto unsupported = BlockBody::fromCanonicalBody(
        BodyFormat::waveBlocksJson(), futureBody, &error);
    QVERIFY2(unsupported.has_value(), qPrintable(error));
    QVERIFY2(unsupported->hasUnsupportedNodes(),
             "an unknown historical version must be readable as unsupported");
    QCOMPARE(unsupported->canonicalBody(), futureBody);

    QJsonObject duplicate = validNode;
    QJsonArray duplicateItems =
        duplicate.value(QStringLiteral("items")).toArray();
    const QJsonArray duplicateIds =
        invalidCases.at(0).toObject().value(QStringLiteral("ids")).toArray();
    QJsonObject first = duplicateItems.at(0).toObject();
    first.insert(QStringLiteral("id"), duplicateIds.at(0));
    duplicateItems.replace(0, first);
    QJsonObject second = duplicateItems.at(1).toObject();
    second.insert(QStringLiteral("id"), duplicateIds.at(1));
    duplicateItems.replace(1, second);
    duplicate.insert(QStringLiteral("items"), duplicateItems);
    const QString invalid = QString::fromUtf8(
        QJsonDocument(QJsonArray{duplicate}).toJson(QJsonDocument::Compact));
    QVERIFY2(!BlockBody::fromCanonicalBody(BodyFormat::waveBlocksJson(),
                                           invalid, &error),
             "duplicate stable item ids must be rejected by the closed schema");

    QJsonObject unknownApp = validNode;
    unknownApp.insert(
        QStringLiteral("app"),
        invalidCases.at(1).toObject().value(QStringLiteral("app")).toString());
    const QString unknownAppBody = QString::fromUtf8(
        QJsonDocument(QJsonArray{unknownApp}).toJson(QJsonDocument::Compact));
    const auto unknownAppRead = BlockBody::fromCanonicalBody(
        BodyFormat::waveBlocksJson(), unknownAppBody, &error);
    QVERIFY2(unknownAppRead && unknownAppRead->hasUnsupportedNodes(),
             "a historical unregistered app must render as preserved "
             "unsupported content");

    const int oversizedCount =
        invalidCases.at(2).toObject().value(QStringLiteral("count")).toInt();
    QJsonArray tooManyItems;
    const QJsonObject item =
        validNode.value(QStringLiteral("items")).toArray().first().toObject();
    for (int i = 0; i < oversizedCount; ++i)
      tooManyItems.append(item);
    QJsonObject tooMany = validNode;
    tooMany.insert(QStringLiteral("items"), tooManyItems);
    const QString oversized = QString::fromUtf8(
        QJsonDocument(QJsonArray{tooMany}).toJson(QJsonDocument::Compact));
    QVERIFY2(!BlockBody::fromCanonicalBody(BodyFormat::waveBlocksJson(),
                                           oversized, &error),
             "the fixture's over-limit item count must be refused");
  }

  void unsupportedHistoricalBodyRendersWithoutAnEditor() {
    const QString raw = QStringLiteral(
        "[ { \"type\":\"gadget\", \"version\":9, "
        "\"app\":\"checklist/v1\", \"label\":\"Future\", \"items\":[] } ]");
    ConversationBody body;
    ThreadSummary thread;
    thread.id = ThreadId{QStringLiteral("root")};
    BlockSummary block;
    block.id = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000086")};
    block.author = Actor{QStringLiteral("alice@waves.local")};
    block.unsupportedBody = raw;
    block.canonicalBody = raw;
    thread.blocks.append(block);
    body.renderThreads({thread});
    QCOMPARE(body.displayedBody(block.id),
             raw);
    QVERIFY2(!body.startEditing(block.id),
             "unknown historical gadget content must not open the text editor");
    QCOMPARE(
        body.findChildren<QCheckBox *>(QStringLiteral("checklistItem")).size(),
        0);
  }

  void twoClientsReplayRenderAndReplaceTheSameChecklist() {
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(),
             "the gadget gate needs an isolated provider directory");
    const QString eventPath = directory.filePath(QStringLiteral("wave.db"));
    const Actor alice{QStringLiteral("alice@waves.local")};
    const Actor bob{QStringLiteral("bob@waves.local")};
    const Actor outsider{QStringLiteral("outsider@waves.local")};
    const BlockId block{QStringLiteral("00000000-0000-4000-8000-000000000084")};
    ConversationId conversation;
    Seq createdAt;
    Seq editedAt;
    std::optional<BlockId> addedChecklistBlock;

    {
      EventStore store(eventPath);
      QVERIFY2(!store.open(), "the canonical event store must open");
      LocalTransport local(store);
      Server::UserStore users(directory.path());
      QVERIFY2(!users.open(), "the user store must open");
      QVERIFY2(users
                   .createUser(alice, QStringLiteral("Alice"),
                               QStringLiteral("alice-password"))
                   .has_value(),
               "Alice's test identity must be provisioned");
      QVERIFY2(users
                   .createUser(bob, QStringLiteral("Bob"),
                               QStringLiteral("bob-password"))
                   .has_value(),
               "Bob's test identity must be provisioned");
      QVERIFY2(users
                   .createUser(outsider, QStringLiteral("Outsider"),
                               QStringLiteral("outsider-password"))
                   .has_value(),
               "the non-member test identity must be provisioned");

      local.setActor(alice);
      ConversationWriter ownerWriter(&local);
      ownerWriter.setActor(alice);
      const auto created =
          ownerWriter.createConversation(Host{QStringLiteral("waves.local")},
                                         QStringLiteral("Shared checklist"));
      QVERIFY2(created.has_value(), "Alice must create the shared document");
      conversation = *created;
      QVERIFY2(ownerWriter.addParticipant(conversation, bob, Role::Participant),
               "Bob must be admitted before either client subscribes");

      Server::SocketServer server(store, users, local);
      quint16 port = 0;
      QVERIFY2(!server.listen(0, &port), "the host must listen on loopback");
      const QUrl url(QStringLiteral("ws://127.0.0.1:%1").arg(port));
      Wire::WebSocketTransport aliceClient(url);
      Wire::WebSocketTransport bobClient(url);
      aliceClient.setCredentials(alice, QStringLiteral("alice-password"));
      bobClient.setCredentials(bob, QStringLiteral("bob-password"));
      aliceClient.connectToHost();
      bobClient.connectToHost();
      QVERIFY2(waitFor([&] {
                 return aliceClient.connectionState() ==
                            ConnectionState::Online &&
                        bobClient.connectionState() == ConnectionState::Online;
               }),
               "both consumers must authenticate as independent clients");

      QList<Event> aliceEvents;
      QList<Event> bobEvents;
      QObject::connect(&aliceClient, &WaveTransport::operationsDelivered,
                       &aliceClient,
                       [&aliceEvents](const ConversationId &, Seq, Seq,
                                      const QList<Event> &events) {
                         aliceEvents.append(events);
                       });
      QObject::connect(&bobClient, &WaveTransport::operationsDelivered,
                       &bobClient,
                       [&bobEvents](const ConversationId &, Seq, Seq,
                                    const QList<Event> &events) {
                         bobEvents.append(events);
                       });
      aliceClient.subscribe(conversation);
      bobClient.subscribe(conversation);

      Wire::WebSocketTransport outsiderClient(url);
      outsiderClient.setCredentials(outsider,
                                    QStringLiteral("outsider-password"));
      outsiderClient.connectToHost();
      QVERIFY2(
          waitFor([&] {
            return outsiderClient.connectionState() == ConnectionState::Online;
          }),
          "the non-member fixture must authenticate before its read is tested");
      QList<Event> outsiderEvents;
      QObject::connect(&outsiderClient, &WaveTransport::operationsDelivered,
                       &outsiderClient,
                       [&outsiderEvents](const ConversationId &, Seq, Seq,
                                         const QList<Event> &events) {
                         outsiderEvents.append(events);
                       });
      outsiderClient.subscribe(conversation);
      QVERIFY2(waitFor([&] {
                 return outsiderClient.connectionState() ==
                        ConnectionState::Offline;
               }),
               "the host must refuse and close a non-member subscription");
      QVERIFY2(outsiderEvents.isEmpty(), "a non-member client must receive no "
                                         "event containing the checklist body");

      QFile file(QString::fromUtf8(WAVE_STAGE8_FIXTURE_PATH));
      QVERIFY2(file.open(QIODevice::ReadOnly),
               "the checklist fixture must remain available");
      const QJsonDocument fixture = QJsonDocument::fromJson(file.readAll());
      const QJsonObject node = fixture.object()
                                   .value(QStringLiteral("gadgets"))
                                   .toObject()
                                   .value(QStringLiteral("valid"))
                                   .toObject();
      const QJsonObject adjacentText{{QStringLiteral("type"), QStringLiteral("text")},
                                    {QStringLiteral("text"), QStringLiteral("Keep this note")}};
      const QString body = QString::fromUtf8(
          QJsonDocument(QJsonArray{adjacentText, node}).toJson(QJsonDocument::Compact));
      InsertBlock insert;
      insert.block = block;
      insert.parentThread = ThreadId{QStringLiteral("root")};
      insert.positionIntent = InsertIntent::end();
      insert.body = body;
      insert.bodyFormat = BodyFormat::waveBlocksJson();
      QList<OperationOutcome> insertOutcomes;
      QObject::connect(
          &aliceClient, &WaveTransport::batchResolved, &aliceClient,
          [&insertOutcomes](const ConversationId &, const QString &,
                            const QList<OperationOutcome> &outcomes) {
            insertOutcomes = outcomes;
          });
      aliceClient.submit(
          OperationBatch::create(conversation, {Operation{insert}}));
      QVERIFY2(waitFor([&] { return !insertOutcomes.isEmpty(); }),
               "the typed checklist insert must receive a host outcome");
      const auto *insertRejected =
          std::get_if<Rejected>(&insertOutcomes.first());
      QVERIFY2(
          std::holds_alternative<Applied>(insertOutcomes.first()),
          qPrintable(
              insertRejected
                  ? QStringLiteral("the host rejected checklist/v1: %1")
                        .arg(insertRejected->detail)
                  : QStringLiteral(
                        "the host refused the registered checklist/v1 write")));
      createdAt = store.lastSeq(conversation);
      QVERIFY2(
          waitFor([&] {
            return std::any_of(
                       aliceEvents.cbegin(), aliceEvents.cend(),
                       [&block](const Event &event) {
                         return event.type() == OperationType::InsertBlock &&
                                std::get<InsertBlock>(event.operation).block ==
                                    block;
                       }) &&
                   std::any_of(
                       bobEvents.cbegin(), bobEvents.cend(),
                       [&block](const Event &event) {
                         return event.type() == OperationType::InsertBlock &&
                                std::get<InsertBlock>(event.operation).block ==
                                    block;
                       });
          }),
          "both authenticated clients must receive the canonical checklist "
          "event");

      InsertBlock futureInsert = insert;
      futureInsert.block =
          BlockId{QStringLiteral("00000000-0000-4000-8000-000000000085")};
      futureInsert.body = QStringLiteral(
          "[{\"type\":\"gadget\",\"version\":2,"
          "\"app\":\"checklist/v1\",\"label\":\"Tasks\",\"items\":[]}]");
      QList<OperationOutcome> futureOutcomes;
      QObject::connect(
          &aliceClient, &WaveTransport::batchResolved, &aliceClient,
          [&futureOutcomes](const ConversationId &, const QString &,
                            const QList<OperationOutcome> &outcomes) {
            futureOutcomes = outcomes;
          });
      aliceClient.submit(
          OperationBatch::create(conversation, {Operation{futureInsert}}));
      QVERIFY2(
          waitFor([&] { return !futureOutcomes.isEmpty(); }),
          "the host must answer a write using an unsupported gadget version");
      QVERIFY2(std::holds_alternative<Rejected>(futureOutcomes.first()),
               "unknown historical nodes are preserved for readers but "
               "rejected on writes");
      QCOMPARE(store.lastSeq(conversation), createdAt);

      LocalStore localState(directory.path());
      QVERIFY2(!localState.open(), "the local read state must open");
      StoreConversationSource source(store, nullptr, nullptr, localState);
      source.setActor(alice);
      const auto aliceView = source.conversation(conversation);
      QVERIFY2(aliceView.has_value(), "Alice must read her shared checklist");
      source.setActor(bob);
      const auto bobView = source.conversation(conversation);
      QVERIFY2(bobView.has_value(), "Bob must read the same shared checklist");
      const BlockSummary *aliceSummary = findBlock(*aliceView, block);
      const BlockSummary *bobSummary = findBlock(*bobView, block);
      QVERIFY2(
          aliceSummary && bobSummary,
          "both members' read views must contain the inserted checklist block");
      QCOMPARE(aliceSummary->checklist, bobSummary->checklist);

      ConversationWriter aliceWriter(&aliceClient);
      aliceWriter.setActor(alice);
      ConversationWriter bobWriter(&bobClient);
      bobWriter.setActor(bob);
      ConversationPane alicePane;
      ConversationPane bobPane;
      alicePane.setLocalActor(alice);
      bobPane.setLocalActor(bob);
      alicePane.setWriter(&aliceWriter);
      bobPane.setWriter(&bobWriter);
      alicePane.setConversation(aliceView);
      bobPane.setConversation(bobView);
      alicePane.resize(900, 700);
      bobPane.resize(900, 700);
      alicePane.show();
      bobPane.show();
      QCoreApplication::processEvents();
      const auto aliceChecks = alicePane.body()->findChildren<QCheckBox *>(
          QStringLiteral("checklistItem"));
      const auto bobChecks = bobPane.body()->findChildren<QCheckBox *>(
          QStringLiteral("checklistItem"));
      QCOMPARE(aliceChecks.size(), 2);
      QCOMPARE(bobChecks.size(), 2);
      const auto aliceItemLabels = alicePane.body()->findChildren<QLabel *>(
          QStringLiteral("checklistItemLabel"));
      QCOMPARE(aliceItemLabels.size(), 2);
      QCOMPARE(aliceItemLabels.at(0)->text(), QStringLiteral("Review"));
      QCOMPARE(aliceChecks.at(1)->isChecked(), true);
      const auto checklistFits = [&] {
        QWidget *checklist = alicePane.body()->findChild<QWidget *>(QStringLiteral("checklistGadget"));
        if (!checklist || !checklist->isVisible()) return false;
        QWidget *row = checklist->parentWidget();
        for (QWidget *item : checklist->findChildren<QWidget *>()) {
          if (!item->isVisible()) continue;
          const QRect bounds(item->mapTo(row, QPoint()), item->size());
          if (!row->rect().contains(bounds)) return false;
        }
        return true;
      };
      QTRY_VERIFY2_WITH_TIMEOUT(checklistFits(),
          "the block row must visibly contain every checklist checkbox and wrapped label", 3000);
      QTRY_VERIFY2_WITH_TIMEOUT(alicePane.playbackBar()->mapTo(&alicePane, QPoint()).y() < 150,
          "the playback bar must stay in the compact header instead of below a large empty stretch", 3000);


      aliceChecks.at(0)->click();
      QVERIFY2(waitFor([&] { return store.lastSeq(conversation) > createdAt; }),
               "a native checklist toggle must submit a whole typed body "
               "replacement");
      editedAt = store.lastSeq(conversation);

      source.setActor(alice);
      const auto latestAliceView = source.conversation(conversation);
      QVERIFY2(latestAliceView.has_value(), "Alice must re-read the accepted toggle");
      alicePane.setConversation(latestAliceView);
      auto *editOriginal = alicePane.body()->findChild<QPushButton *>(
          QStringLiteral("editChecklistButton"));
      QVERIFY2(editOriginal, "the native checklist must expose its edit action");
      const QString originalItemId = aliceSummary->checklist->items.first().id;
      fillChecklistDialog(QStringLiteral("Release tasks"), {QStringLiteral("Announce")},
                          QStringLiteral("Review build"), true);
      editOriginal->click();
      QVERIFY2(waitFor([&] { return store.lastSeq(conversation) > editedAt; }),
               "renaming, removing and adding checklist items must submit a typed replacement");
      editedAt = store.lastSeq(conversation);
      source.setActor(alice);
      const auto editedAliceView = source.conversation(conversation);
      QVERIFY2(editedAliceView.has_value(), "Alice must read her accepted checklist edit");
      const BlockSummary *editedSummary = findBlock(*editedAliceView, block);
      QVERIFY2(editedSummary && editedSummary->checklist,
               "the edited checklist must remain a registered typed node");
      QCOMPARE(editedSummary->checklist->label, QStringLiteral("Release tasks"));
      QCOMPARE(editedSummary->checklist->items.size(), 2);
      QCOMPARE(editedSummary->checklist->items.first().id, originalItemId);
      QCOMPARE(editedSummary->checklist->items.first().text, QStringLiteral("Review build"));
      QVERIFY2(editedSummary->canonicalBody.contains(QStringLiteral("Keep this note")),
               "editing a checklist must preserve the adjacent typed text node");

      // Bob still holds revision one. His stale native toggle is refused, and
      // the renderer restores the host state instead of inventing a merge.
      bobChecks.at(1)->click();
      QVERIFY2(
          waitFor([&] { return !bobPane.composer()->errorText().isEmpty(); }),
          "a stale checklist replacement must be reported to its editor");
      QCOMPARE(bobPane.body()
                   ->findChildren<QCheckBox *>(QStringLiteral("checklistItem"))
                   .at(1)
                   ->isChecked(),
               true);
      QCOMPARE(store.lastSeq(conversation), editedAt);

      ChecklistData bobAttempt = *findBlock(*bobView, block)->checklist;
      bobAttempt.label = QStringLiteral("Bob's unsaved checklist");
      bobPane.submitChecklist(block, bobAttempt);
      QVERIFY2(waitFor([&] {
                 return bobPane.composer()->statusText().contains(QStringLiteral("reopen your draft"));
               }), qPrintable(QStringLiteral("a stale replacement must leave the attempted checklist available to reopen; status: %1; error: %2")
                                  .arg(bobPane.composer()->statusText(), bobPane.composer()->errorText())));
      source.setActor(bob);
      const auto refreshedBobView = source.conversation(conversation);
      QVERIFY2(refreshedBobView.has_value(), "Bob must refresh after the host reports a stale revision");
      bobPane.setConversation(refreshedBobView);
      bool recoveredDialog = false;
      QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        auto *labelEditor = dialog ? dialog->findChild<QLineEdit *>(
                                        QStringLiteral("checklistLabelEditor")) : nullptr;
        auto *itemsEditor = dialog ? dialog->findChild<QListWidget *>(
                                        QStringLiteral("checklistItemsEditor")) : nullptr;
        recoveredDialog = labelEditor && itemsEditor
            && labelEditor->text() == QStringLiteral("Bob's unsaved checklist")
            && itemsEditor->count() == bobAttempt.items.size();
        if (dialog)
          dialog->reject();
      });
      auto editButtons = bobPane.body()->findChildren<QPushButton *>(
          QStringLiteral("editChecklistButton"));
      QVERIFY2(!editButtons.isEmpty(), "Bob must still have an edit affordance for the checklist");
      editButtons.first()->click();
      QVERIFY2(recoveredDialog,
               "the reopened editor must contain Bob's rejected label and item data");

      auto *newChecklist = alicePane.findChild<QPushButton *>(
          QStringLiteral("createChecklistButton"));
      QVERIFY2(newChecklist && newChecklist->isEnabled(),
               "a writable head view must offer checklist creation");
      fillChecklistDialog(QStringLiteral("Launch"),
                          {QStringLiteral("Review build"), QStringLiteral("Ship release")});
      newChecklist->click();
      QVERIFY2(waitFor([&] { return store.lastSeq(conversation) > editedAt; }),
               "creating a checklist through the native dialog must append a typed block");
      editedAt = store.lastSeq(conversation);
      source.setActor(alice);
      const auto createdChecklistView = source.conversation(conversation);
      QVERIFY2(createdChecklistView.has_value(), "Alice must see her newly created checklist");
      alicePane.setConversation(createdChecklistView);
      for (const ThreadSummary &thread : createdChecklistView->threads) {
        for (const BlockSummary &candidate : thread.blocks) {
          if (candidate.checklist && candidate.id != block) {
            addedChecklistBlock = candidate.id;
            QCOMPARE(candidate.checklist->label, QStringLiteral("Launch"));
            QCOMPARE(candidate.checklist->items.size(), 2);
            QCOMPARE(candidate.checklist->items.at(1).text, QStringLiteral("Ship release"));
          }
        }
      }
      QVERIFY2(addedChecklistBlock.has_value(),
               "the native creation flow must add an independent checklist block");
      source.setActor(bob);
      const auto bobCreatedChecklistView = source.conversation(conversation);
      QVERIFY2(bobCreatedChecklistView.has_value(), "Bob must read the created checklist");
      const BlockSummary *bobCreatedChecklist = findBlock(*bobCreatedChecklistView,
                                                           *addedChecklistBlock);
      QVERIFY2(bobCreatedChecklist && bobCreatedChecklist->checklist,
               "the second authenticated user must receive the typed checklist");
      QCOMPARE(bobCreatedChecklist->checklist->label, QStringLiteral("Launch"));
      const QString capturePath = qEnvironmentVariable("WAVE_CHECKLIST_CAPTURE");
      if (!capturePath.isEmpty())
        QVERIFY2(alicePane.grab().save(capturePath), "the native checklist capture must save");

      const QList<Event> log = store.eventsUpTo(conversation, editedAt);
      bool foundGadget = false;
      for (const Event &event : log) {
        if (const auto *inserted = std::get_if<InsertBlock>(&event.operation)) {
          if (inserted->block != block)
            continue;
          foundGadget = true;
          QVERIFY2(
              !inserted->body.contains(QStringLiteral("<html"),
                                       Qt::CaseInsensitive) &&
                  !inserted->body.contains(QStringLiteral("<script"),
                                           Qt::CaseInsensitive),
              "canonical gadget state must contain no HTML or script payload");
        }
      }
      QVERIFY2(foundGadget,
               "the canonical event log must retain the checklist insertion");
    }

    EventStore reopened(eventPath);
    QVERIFY2(!reopened.open(),
             "the canonical log must rebuild after host restart");
    QCOMPARE(reopened.lastSeq(conversation), editedAt);
    const auto finalPlayback =
        ConversationProjection::replayTo(reopened, conversation, editedAt);
    const BlockProjection *finalChecklistBlock = finalPlayback.block(block);
    QVERIFY2(finalChecklistBlock != nullptr,
             "playback at the final sequence must reconstruct the edited checklist");
    const auto finalChecklistBody = BlockBody::fromCanonicalBody(
        finalChecklistBlock->bodyFormat, finalChecklistBlock->body);
    QVERIFY2(finalChecklistBody.has_value(),
             "the final checklist edit must replay as a typed body");
    QCOMPARE(finalChecklistBody->nodes().last().checklist->label,
             QStringLiteral("Release tasks"));
    const auto beforeEdit =
        ConversationProjection::replayTo(reopened, conversation, createdAt);
    const BlockProjection *historicalBlock = beforeEdit.block(block);
    QVERIFY2(historicalBlock != nullptr,
             "historical playback must contain the checklist block");
    const auto historicalBody = BlockBody::fromCanonicalBody(
        historicalBlock->bodyFormat, historicalBlock->body);
    QVERIFY2(historicalBody.has_value(),
             "the earlier typed body must remain parseable");
    QCOMPARE(historicalBody->nodes().last().checklist->items.first().checked,
             false);

    LocalStore localState(directory.path());
    QVERIFY2(!localState.open(), "the reopened device state must be readable");
    StoreConversationSource source(reopened, nullptr, nullptr, localState);
    source.setActor(alice);
    const auto aliceView = source.conversation(conversation);
    QVERIFY2(aliceView.has_value(),
             "Alice must replay the checklist after restart");
    source.setActor(bob);
    const auto bobView = source.conversation(conversation);
    QVERIFY2(bobView.has_value(),
             "Bob must replay the same checklist after restart");
    const BlockSummary *aliceBlock = findBlock(*aliceView, block);
    const BlockSummary *bobBlock = findBlock(*bobView, block);
    QVERIFY2(aliceBlock && bobBlock, "both member sources must reconstruct the "
                                     "checklist block after restart");
    QCOMPARE(aliceBlock->checklist, bobBlock->checklist);
    QCOMPARE(aliceBlock->checklist->items.first().checked, true);
    const BlockSummary *aliceAddedChecklist = findBlock(*aliceView, *addedChecklistBlock);
    const BlockSummary *bobAddedChecklist = findBlock(*bobView, *addedChecklistBlock);
    QVERIFY2(aliceAddedChecklist && bobAddedChecklist,
             "restart must reconstruct Alice's new checklist for both participants");
    QCOMPARE(aliceAddedChecklist->checklist, bobAddedChecklist->checklist);
    QCOMPARE(aliceAddedChecklist->checklist->items.size(), 2);

    ConversationBody aliceBody;
    ConversationBody bobBody;
    aliceBody.renderThreads(aliceView->threads);
    bobBody.renderThreads(bobView->threads);
    QCOMPARE(
        aliceBody.findChildren<QCheckBox *>(QStringLiteral("checklistItem"))
            .size(),
        4);
    QCOMPARE(bobBody.findChildren<QCheckBox *>(QStringLiteral("checklistItem"))
                 .size(),
             4);
    source.setActor(outsider);
    QVERIFY2(!source.conversation(conversation),
             "a non-member must receive no checklist body");
  }
};

QTEST_MAIN(GadgetTests)
#include "tst_gadgets.moc"
