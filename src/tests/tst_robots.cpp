// SPDX-License-Identifier: GPL-3.0-or-later

#include "wave/Canonical.h"
#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/LocalTransport.h"
#include "wave/server/SocketServer.h"
#include "wave/server/UserStore.h"
#include "wave/wire/WebSocketTransport.h"

#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace Wave;

class RobotTests final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void scopedRobotSubmitsAsItsCredentialActorAndRevocationIsImmediate()
    {
        QTemporaryDir directory;
        QVERIFY2(directory.isValid(), "robot test needs an isolated provider directory");
        const QString wavePath = directory.filePath(QStringLiteral("wave.db"));
        const QString actorName = QStringLiteral("robot@waves.local");
        const Actor owner{QStringLiteral("owner@waves.local")};
        const Actor robot{actorName};
        ConversationId shared;
        QList<Event> acceptedBeforeRestart;
        QString currentSecret;
        QString initialSecret;

        {
            EventStore store(wavePath);
            QVERIFY2(!store.open(), "robot event store must open");
            LocalTransport local(store);
            local.setActor(owner);
            Server::UserStore users(directory.path());
            QVERIFY2(!users.open(), "robot credential store must open");
            QVERIFY2(users.createUser(owner, QStringLiteral("Owner"), QStringLiteral("owner-password"))
                         .has_value(),
                     "human owner account must be provisioned");

            ConversationWriter ownerWriter(&local);
            ownerWriter.setActor(owner);
            const auto created = ownerWriter.createConversation(
                Host{QStringLiteral("waves.local")}, QStringLiteral("Robot scope"));
            QVERIFY2(created.has_value(),
                     "owner must create the credential's admitted conversation");
            shared = *created;
            QVERIFY2(ownerWriter.addParticipant(shared, robot, Role::Participant),
                     "robot must be admitted through the ordinary participant event");
            const auto unadmittedCreated = ownerWriter.createConversation(
                Host{QStringLiteral("waves.local")}, QStringLiteral("Unadmitted"));
            QVERIFY2(unadmittedCreated.has_value(),
                     "an unadmitted in-scope conversation must exist for the role check");
            const ConversationId actualUnadmitted = *unadmittedCreated;
            QVERIFY2(actualUnadmitted != shared,
                     "the unadmitted fixture must have its own conversation id");
            const auto outOfScopeCreated = ownerWriter.createConversation(
                Host{QStringLiteral("waves.local")}, QStringLiteral("Out of scope"));
            QVERIFY2(outOfScopeCreated.has_value(),
                     "an out-of-scope conversation must exist for the credential check");
            const ConversationId actualOutOfScope = *outOfScopeCreated;
            QVERIFY2(actualOutOfScope != actualUnadmitted,
                     "the out-of-scope fixture must have its own conversation id");

            const auto provisioned = users.issueRobotCredential(
                robot, {shared, actualUnadmitted},
                {OperationType::InsertBlock, OperationType::RenameConversation});
            QVERIFY2(provisioned.has_value(), qPrintable(users.lastError()));
            currentSecret = provisioned->secret;
            initialSecret = currentSecret;
            QVERIFY2(currentSecret.size() == 64,
                     "the one-time secret must carry 256 random bits as lowercase hex");

            Server::SocketServer server(store, users, local);
            server.enableStageEightTestMode(true);
            quint16 port = 0;
            QVERIFY2(!server.listen(0, &port), "robot test server must listen on loopback");
            const QUrl url(QStringLiteral("ws://127.0.0.1:%1").arg(port));

            auto connectRobot = [&](const QString &secret) {
                auto client = std::make_unique<Wire::WebSocketTransport>(url);
                client->setRobotCredentials(provisioned->id, secret);
                client->connectToHost();
                return client;
            };
            auto waitFor = [](const std::function<bool()> &predicate, int timeout = 5000) {
                QElapsedTimer timer;
                timer.start();
                while (!predicate() && timer.elapsed() < timeout)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                return predicate();
            };
            auto submitAndWait = [&waitFor](Wire::WebSocketTransport &client,
                                            const ConversationId &conversation,
                                            const QList<Operation> &operations,
                                            QList<OperationOutcome> *outcomes) {
                QObject::connect(&client, &WaveTransport::batchResolved, &client,
                    [outcomes](const ConversationId &, const QString &,
                               const QList<OperationOutcome> &resolved) {
                        *outcomes = resolved;
                    });
                client.submit(OperationBatch::create(conversation, operations));
                return waitFor([&] { return !outcomes->isEmpty()
                                           || client.connectionState() == ConnectionState::Offline; });
            };

            QString wrongSecret = currentSecret;
            wrongSecret[0] = wrongSecret.at(0) == QLatin1Char('0')
                ? QLatin1Char('1') : QLatin1Char('0');
            auto invalidClient = connectRobot(wrongSecret);
            int unexpectedMembership = 0;
            QObject::connect(invalidClient.get(), &WaveTransport::membershipAnnounced,
                             invalidClient.get(), [&unexpectedMembership](const auto &) {
                                 ++unexpectedMembership;
                             });
            QVERIFY2(waitFor([&] {
                         return invalidClient->connectionState() != ConnectionState::Offline;
                     }),
                     "the invalid credential fixture never attempted a socket connection");
            QVERIFY2(waitFor([&] {
                         return invalidClient->connectionState() == ConnectionState::Offline;
                     }),
                     "an invalid robot secret must be refused");
            QCOMPARE(unexpectedMembership, 0);

            auto client = connectRobot(currentSecret);
            QVERIFY2(waitFor([&] { return client->connectionState() == ConnectionState::Online; }),
                     "a valid robot credential must establish a service session");
            QVERIFY2(!client->hasToken(),
                     "a robot session must not be converted into a reusable human bearer token");

            QList<OperationOutcome> ownerOnly;
            QVERIFY2(submitAndWait(*client, shared,
                                   {Operation{RenameConversation{QStringLiteral("forbidden rename")}}},
                                   &ownerOnly),
                     "the owner-only operation must receive an answer");
            QCOMPARE(ownerOnly.size(), 1);
            QVERIFY2(std::holds_alternative<Refusal>(ownerOnly.first()),
                     "credential scope cannot elevate the robot's participant role");

            auto unscopedOperationClient = connectRobot(currentSecret);
            QVERIFY2(waitFor([&] {
                         return unscopedOperationClient->connectionState() == ConnectionState::Online;
                     }),
                     "the robot must reconnect before its operation-scope check");
            QList<OperationOutcome> outsideOperations;
            QVERIFY2(submitAndWait(*unscopedOperationClient, shared,
                                   {Operation{MoveBlock{}}}, &outsideOperations),
                     "an operation outside the credential allowlist must be refused");
            QVERIFY2(waitFor([&] {
                         return unscopedOperationClient->connectionState() == ConnectionState::Offline;
                     }),
                     "an out-of-scope operation must not receive an accepted batch receipt");

            QList<OperationOutcome> outside;
            QVERIFY2(submitAndWait(*client, actualOutOfScope,
                                   {Operation{InsertBlock{}}}, &outside),
                     "an out-of-scope request must be refused and close the service session");
            QVERIFY2(waitFor([&] { return client->connectionState() == ConnectionState::Offline; }),
                     "an out-of-scope request must not remain authenticated");

            auto unadmittedClient = connectRobot(currentSecret);
            QVERIFY2(waitFor([&] { return unadmittedClient->connectionState() == ConnectionState::Online; }),
                     "the robot must be able to authenticate again after a refused connection");
            QList<OperationOutcome> notMember;
            QVERIFY2(submitAndWait(*unadmittedClient, actualUnadmitted,
                                   {Operation{InsertBlock{}}}, &notMember),
                     "an unadmitted robot must be refused despite the credential object scope");
            QVERIFY2(waitFor([&] {
                         return unadmittedClient->connectionState() == ConnectionState::Offline;
                     }),
                     "the host must refuse an unadmitted object's id before returning a receipt");

            auto appendBody = [&](Wire::WebSocketTransport &transport, const QString &body,
                                  QList<OperationOutcome> *outcomes) {
                InsertBlock insert;
                insert.block = BlockId{QUuid::createUuid().toString(QUuid::WithoutBraces).toLower()};
                insert.parentThread = ThreadId{QStringLiteral("root")};
                insert.positionIntent = InsertIntent::end();
                insert.body = body;
                return submitAndWait(transport, shared, {Operation{insert}}, outcomes);
            };
            auto admitted = connectRobot(currentSecret);
            QVERIFY2(waitFor([&] { return admitted->connectionState() == ConnectionState::Online; }),
                     "the service principal must reconnect before its in-scope edit");
            QList<OperationOutcome> firstApplied;
            QVERIFY2(appendBody(*admitted, QStringLiteral("robot contribution"), &firstApplied),
                     "an in-scope participant edit must receive a receipt");
            QVERIFY2(firstApplied.size() == 1 && std::holds_alternative<Applied>(firstApplied.first()),
                     "the host must accept the in-scope robot contribution");

            const auto rotated = users.rotateRobotCredential(provisioned->id);
            QVERIFY2(rotated.has_value(), qPrintable(users.lastError()));
            auto oldSecretClient = connectRobot(currentSecret);
            QVERIFY2(waitFor([&] { return oldSecretClient->connectionState() == ConnectionState::Offline; }),
                     "the pre-rotation secret must no longer authenticate a new connection");

            currentSecret = rotated->secret;
            auto afterRotation = connectRobot(currentSecret);
            QVERIFY2(waitFor([&] { return afterRotation->connectionState() == ConnectionState::Online; }),
                     "the rotated secret must authenticate its existing credential identity");
            QList<OperationOutcome> secondApplied;
            QVERIFY2(appendBody(*afterRotation, QStringLiteral("after rotation"), &secondApplied),
                     "a rotated robot credential must preserve its scope");
            QVERIFY2(secondApplied.size() == 1 && std::holds_alternative<Applied>(secondApplied.first()),
                     "the rotated credential's in-scope contribution must be accepted");

            QVERIFY2(users.revokeRobotCredential(provisioned->id),
                     "credential revocation must be recorded");
            const Seq beforeRevokedSubmit = store.committedSeq(shared);
            QList<OperationOutcome> revokedAttempt;
            QVERIFY2(submitAndWait(*afterRotation, shared,
                                   {Operation{RenameConversation{QStringLiteral("after revoke")}}},
                                   &revokedAttempt),
                     "the already-open socket must receive revocation before its next submission");
            QVERIFY2(waitFor([&] { return afterRotation->connectionState() == ConnectionState::Offline; }),
                     "revocation must terminate the service session");
            QCOMPARE(store.committedSeq(shared), beforeRevokedSubmit);
            QVERIFY2(!users.authenticateRobot(provisioned->id, currentSecret),
                     "a revoked credential must not authenticate a fresh connection");

            acceptedBeforeRestart = store.eventsAfter(shared, NoSeq);
            QCOMPARE(acceptedBeforeRestart.size(), 4);
            for (const Event &event : acceptedBeforeRestart) {
                if (event.type() == OperationType::InsertBlock) {
                    QVERIFY2(event.actor == robot,
                             "accepted robot edits must be attributed to the credential actor");
                } else {
                    QVERIFY2(event.actor == owner,
                             "the robot must not be attributed to the owner's setup events");
                }
                const QByteArray payload = Canonical::payloadBytes(event.operation);
                QVERIFY2(!payload.contains(currentSecret.toLatin1()),
                         "robot secret material must never enter canonical event payloads");
                QVERIFY2(!payload.contains(initialSecret.toLatin1()),
                         "a rotated robot secret must never enter canonical event payloads");
            }
            admitted->disconnectFromHost();
            unscopedOperationClient->disconnectFromHost();
            unadmittedClient->disconnectFromHost();
            client->disconnectFromHost();
        }

        EventStore restarted(wavePath);
        QVERIFY2(!restarted.open(), "canonical events must replay after a provider restart");
        const QList<Event> replayed = restarted.eventsAfter(shared, NoSeq);
        QCOMPARE(replayed.size(), acceptedBeforeRestart.size());
        for (qsizetype i = 0; i < replayed.size(); ++i) {
            QCOMPARE(replayed.at(i).id, acceptedBeforeRestart.at(i).id);
            QCOMPARE(replayed.at(i).seq, acceptedBeforeRestart.at(i).seq);
            QCOMPARE(replayed.at(i).actor, acceptedBeforeRestart.at(i).actor);
            QCOMPARE(Canonical::payloadBytes(replayed.at(i).operation),
                     Canonical::payloadBytes(acceptedBeforeRestart.at(i).operation));
        }
    }
};

QTEST_GUILESS_MAIN(RobotTests)
#include "tst_robots.moc"
