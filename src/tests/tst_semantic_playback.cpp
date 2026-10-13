// SPDX-License-Identifier: GPL-3.0-or-later
#include "PlaybackBar.h"
#include "wave/Canonical.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/LogCache.h"
#include "wave/StoreConversationSource.h"

#include <QDir>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>

using namespace Wave;

class tst_semantic_playback : public QObject {
  Q_OBJECT
private Q_SLOTS:
  void categoriesHeadFallbackReplayAndAuthorization();
  void controlsRequestEachSemanticKindAtTheCurrentPosition();
};

void tst_semantic_playback::categoriesHeadFallbackReplayAndAuthorization() {
  QTemporaryDir dir;
  QVERIFY2(dir.isValid(), "temporary test directory must be available");
  EventStore store(dir.filePath(QStringLiteral("wave.db")));
  QVERIFY2(!store.open(), "event store must open");
  LocalStore local(dir.path());
  QVERIFY2(!local.open(), "local state must open");
  LogCache cache(store);
  LocalTransport transport(store, &cache);
  StoreConversationSource source(store, &cache, &transport, local);
  const Actor owner{QStringLiteral("owner@example.net")};
  const Actor member{QStringLiteral("member@example.net")};
  source.setActor(owner);
  transport.setActor(owner);

  const ConversationId id{
      QStringLiteral("0123456789abcdef0123456789abcdef@example.net")};
  CreateConversation create;
  create.conversation = id;
  create.host = Host{QStringLiteral("example.net")};
  create.title = QStringLiteral("semantic playback");
  OperationBatch batch = OperationBatch::create(id, {create});
  transport.submit(batch);
  QCOMPARE(store.lastSeq(id).value, 1);

  AddParticipant add{member, Role::Participant};
  batch = OperationBatch::create(id, {add});
  transport.submit(batch);
  QCOMPARE(store.lastSeq(id).value, 2);

  InsertBlock insert;
  insert.block =
      BlockId{QStringLiteral("00000000-4000-4000-8000-000000000001")};
  insert.parentThread = ThreadId{QStringLiteral("root")};
  insert.body = QStringLiteral("first");
  batch = OperationBatch::create(id, {insert});
  transport.submit(batch);
  QCOMPARE(store.lastSeq(id).value, 3);

  ReplaceBody edit;
  edit.block = insert.block;
  edit.expectedRevision = FirstRevision;
  edit.body = QStringLiteral("edited");
  batch = OperationBatch::create(id, {edit});
  transport.submit(batch);
  QCOMPARE(store.lastSeq(id).value, 4);

  auto result = source.nextSemanticEvent(id, Seq{1},
                                         SemanticEventKind::ParticipantChange);
  QVERIFY2(result.has_value(), "member can query semantic history");
  QCOMPARE(result->match, std::optional<Seq>(Seq{2}));
  result =
      source.nextSemanticEvent(id, Seq{1}, SemanticEventKind::Contribution);
  QCOMPARE(result->match, std::optional<Seq>(Seq{3}));
  const auto historical = source.conversation(id, *result->match);
  QVERIFY2(historical.has_value(),
           "semantic target must use ordinary historical playback");
  QCOMPARE(historical->lastActivity, Seq{3});
  QCOMPARE(historical->threads.first().blocks.first().body,
           QStringLiteral("first"));
  QCOMPARE(historical, source.conversation(id, *result->match));
  result = source.nextSemanticEvent(id, Seq{1}, SemanticEventKind::Edit);
  QCOMPARE(result->match, std::optional<Seq>(Seq{4}));
  result = source.nextSemanticEvent(id, Seq{4}, SemanticEventKind::Edit);
  QVERIFY2(result.has_value(), "no-match still returns authorized head");
  QVERIFY(!result->match.has_value());
  QCOMPARE(result->authorizedHead, Seq{4});

  // A new source has an empty derived index and must rebuild it from history.
  StoreConversationSource restarted(store, &cache, &transport, local);
  restarted.setActor(owner);
  result = restarted.nextSemanticEvent(id, Seq{1}, SemanticEventKind::Edit);
  QCOMPARE(result->match, std::optional<Seq>(Seq{4}));

  // A private child has an independent event sequence and ACL. Parent-only
  // members cannot query it, and child events do not advance parent playback.
  const Actor childMember{QStringLiteral("child@example.net")};
  const ConversationId child{
      QStringLiteral("fedcba9876543210fedcba9876543210@example.net")};
  const CreateConversation childCreate{
      child, Host{QStringLiteral("example.net")},
      QStringLiteral("private child"),
      ConversationAnchor{id, Anchor{insert.block, Position::null()}}};
  transport.setActor(owner);
  batch = OperationBatch::create(
      child, {childCreate, AddParticipant{childMember, Role::Participant}});
  transport.submit(batch);

  source.setActor(member);
  result = source.nextSemanticEvent(id, Seq{4},
                                    SemanticEventKind::ParticipantChange);
  QVERIFY(result.has_value());
  QVERIFY(!result->match.has_value());
  QCOMPARE(result->authorizedHead, Seq{4});
  QVERIFY2(!source.nextSemanticEvent(child, Seq{0},
                                     SemanticEventKind::ParticipantChange),
           "parent-only participant must not receive a private child's "
           "sequence or head");
  source.setActor(childMember);
  result = source.nextSemanticEvent(child, Seq{1},
                                    SemanticEventKind::ParticipantChange);
  QVERIFY(result.has_value());
  QCOMPARE(result->match, std::optional<Seq>(Seq{2}));

  // Current membership is checked before the result/head can be disclosed.
  source.setActor(member);
  QVERIFY(source.nextSemanticEvent(id, Seq{1}, SemanticEventKind::Contribution)
              .has_value());
  transport.setActor(owner);
  RemoveParticipant remove{member};
  batch = OperationBatch::create(id, {remove});
  transport.submit(batch);
  source.setActor(member);
  QVERIFY2(!source.nextSemanticEvent(id, Seq{0}, SemanticEventKind::Edit)
                .has_value(),
           "revoked member receives neither match nor head");
}

void tst_semantic_playback::
    controlsRequestEachSemanticKindAtTheCurrentPosition() {
  PlaybackBar bar;
  bar.setRange(Seq{10}, Seq{4});
  SemanticEventKind requestedKind = SemanticEventKind::Edit;
  Seq requestedAfter;
  int requests = 0;
  connect(&bar, &PlaybackBar::semanticEventRequested, &bar,
          [&](SemanticEventKind kind, const Seq &after) {
            requestedKind = kind;
            requestedAfter = after;
            ++requests;
          });
  bar.nextEditButton()->click();
  QCOMPARE(requests, 1);
  QCOMPARE(requestedKind, SemanticEventKind::Edit);
  QCOMPARE(requestedAfter, Seq{4});
  bar.nextContributionButton()->click();
  QCOMPARE(requests, 2);
  QCOMPARE(requestedKind, SemanticEventKind::Contribution);
  bar.nextParticipantChangeButton()->click();
  QCOMPARE(requests, 3);
  QCOMPARE(requestedKind, SemanticEventKind::ParticipantChange);
}

QTEST_MAIN(tst_semantic_playback)
#include "tst_semantic_playback.moc"
