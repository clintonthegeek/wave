// SPDX-License-Identifier: GPL-3.0-or-later
// Disposable process client for the T-1102 stopped-state backup/restore gate.

#include "wave/AttachmentTransfer.h"
#include "wave/Document.h"
#include "wave/Operation.h"
#include "wave/WaveTransport.h"
#include "wave/wire/WebSocketTransport.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <variant>

namespace
{
using namespace Wave;
constexpr char kAttachmentBytes[] = "t1102 immutable attachment payload\0with binary";
constexpr auto kReceiptBatch = "00000000-0000-4000-8000-000000001102";
constexpr auto kReceiptBlock = "00000000-0000-4000-8000-000000001103";
constexpr auto kReceiptBody = "t1102 retained receipt marker";

int fail(const QString &message)
{
    QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return 2;
}

QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool applied(const QList<OperationOutcome> &outcomes)
{
    return !outcomes.isEmpty()
        && std::all_of(outcomes.cbegin(), outcomes.cend(), [](const OperationOutcome &outcome) {
               return std::holds_alternative<Applied>(outcome);
           });
}

bool configureCa(const QString &path)
{
    const auto authorities = QSslCertificate::fromPath(path);
    if (authorities.isEmpty())
        return false;
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    auto roots = tls.caCertificates();
    roots.append(authorities);
    tls.setCaCertificates(roots);
    QSslConfiguration::setDefaultConfiguration(tls);
    return true;
}

OperationBatch batch(const ConversationId &conversation, QList<Operation> operations)
{
    return OperationBatch::create(conversation, operations);
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = QCoreApplication::arguments();
    QTextStream out(stdout);
    if (args.size() < 2) {
        QTextStream(stderr) << "usage: t1102-client seed <wss> <alice> <bob> <carol> <host> <ca>\n"
                               "   or: t1102-client verify <wss> <actor> <root> <child> <root-seq> <root-hash> <child-seq> <child-hash> <digest> <batch-id> <root-block> <ca>\n"
                               "   or: t1102-client outsider <wss> <actor> <child> <ca>\n";
        return 64;
    }
    const QString mode = args.at(1);
    const bool isSeed = mode == QStringLiteral("seed");
    const bool isVerify = mode == QStringLiteral("verify");
    const bool isOutsider = mode == QStringLiteral("outsider");
    if ((!isSeed && !isVerify && !isOutsider)
        || (isSeed && args.size() != 8)
        || (isVerify && args.size() != 14)
        || (isOutsider && args.size() != 6))
        return fail(QStringLiteral("incorrect mode or argument count"));

    const int actorIndex = isSeed ? 3 : 3;
    const Actor actor{args.at(actorIndex)};
    const QString password = qEnvironmentVariable("WAVE_PASSWORD");
    if (password.isEmpty())
        return fail(QStringLiteral("WAVE_PASSWORD is required"));
    const int caIndex = isSeed ? 7 : (isVerify ? 13 : 5);
    if (!configureCa(args.at(caIndex)))
        return fail(QStringLiteral("test CA file is missing or invalid"));

    const QUrl url(args.at(2));
    if (url.scheme() != QStringLiteral("wss") || url.host().isEmpty())
        return fail(QStringLiteral("the process client requires a wss:// URL"));

    Wire::WebSocketTransport transport(url);
    transport.setCredentials(actor, password);
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &app, [&] {
        QTextStream(stderr) << "FAIL: timed out waiting for T-1102 service response\n";
        app.exit(3);
    });
    timeout.start(30000);
    bool started = false;
    int exitCode = 1;
    std::optional<ConversationId> root;
    std::optional<ConversationId> child;
    std::optional<BlockId> anchor;
    std::optional<AttachmentReference> attachment;
    bool rootRead = false;
    bool childRead = false;
    bool attachmentRead = false;
    bool receiptRetried = false;
    bool continuationAck = false;
    bool continuationEvent = false;
    bool rootHadAttachment = false;
    bool childHadBody = false;
    std::function<void()> maybeRetry;
    qint64 expectedRootSeq = 0;
    qint64 expectedChildSeq = 0;
    HistoryHash expectedRootHash;
    HistoryHash expectedChildHash;
    QString expectedDigest;
    QString expectedReceiptBatch;
    QString continuationBatchId;
    std::optional<Actor> bob;
    std::optional<Actor> carol;
    std::optional<Host> host;
    std::function<void(const OperationBatch &, std::function<void(QList<OperationOutcome>)>)> submit;
    std::function<bool(const QString &, const QList<OperationOutcome> &)> seedFailed;

    if (isSeed) {
        bob.emplace(args.at(4));
        carol.emplace(args.at(5));
        host.emplace(args.at(6));
        root.emplace(QStringLiteral("%1@%2").arg(newUuid().remove(QLatin1Char('-')), host->domain));
        child.emplace(QStringLiteral("%1@%2").arg(newUuid().remove(QLatin1Char('-')), host->domain));
        anchor.emplace(newUuid());
        submit = [&transport, &app](const OperationBatch &opBatch,
                                    std::function<void(QList<OperationOutcome>)> done) {
            auto connection = std::make_shared<QMetaObject::Connection>();
            *connection = QObject::connect(&transport, &WaveTransport::batchResolved, &app,
                [&transport, conversation = opBatch.conversation, id = opBatch.batchId,
                 done = std::move(done), connection](const ConversationId &resolvedConversation,
                    const QString &resolvedId, const QList<OperationOutcome> &outcomes) mutable {
                    if (resolvedConversation != conversation || resolvedId != id)
                        return;
                    QObject::disconnect(*connection);
                    done(outcomes);
                });
            transport.submit(opBatch);
        };
        seedFailed = [&app, &exitCode](const QString &where, const QList<OperationOutcome> &outcomes) {
            if (!applied(outcomes)) {
                QTextStream(stderr) << "FAIL: " << where << " was not accepted" << Qt::endl;
                exitCode = 4;
                app.exit(exitCode);
                return true;
            }
            return false;
        };
        QObject::connect(&transport, &WaveTransport::connectionStateChanged, &app,
            [&](ConnectionState state) mutable {
                if (state != ConnectionState::Online || started)
                    return;
                started = true;
                const CreateConversation create{*root, *host, QStringLiteral("T-1102 restore fixture"), std::nullopt};
                submit(batch(*root, {Operation{create}}),
                    [&, submit, seedFailed](QList<OperationOutcome> outcomes) mutable {
                    if (seedFailed(QStringLiteral("root conversation creation"), outcomes)) return;
                        submit(batch(*root, {Operation{AddParticipant{*bob, Role::Participant}},
                                         Operation{AddParticipant{*carol, Role::Participant}}}),
                        [&, submit, seedFailed](QList<OperationOutcome> members) mutable {
                        if (seedFailed(QStringLiteral("root membership"), members)) return;
                        InsertBlock insert;
                        insert.block = *anchor;
                        insert.parentThread = ThreadId{QStringLiteral("root")};
                        insert.positionIntent = InsertIntent::end();
                        insert.body = QStringLiteral("restore anchor original");
                        submit(batch(*root, {Operation{insert}}),
                            [&, submit, seedFailed](QList<OperationOutcome> inserted) mutable {
                            if (seedFailed(QStringLiteral("root anchor"), inserted)) return;
                            ReplaceBody edit{*anchor, Revision{1}, QStringLiteral("restore anchor edited")};
                            submit(batch(*root, {Operation{edit}}),
                                [&, submit, seedFailed](QList<OperationOutcome> edited) mutable {
                                if (seedFailed(QStringLiteral("root edit"), edited)) return;
                                transport.uploadAttachment(*root, QStringLiteral("application/octet-stream"),
                                    QStringLiteral("restore.bin"), QByteArray(kAttachmentBytes,
                                        sizeof(kAttachmentBytes) - 1),
                                    [&, submit, seedFailed](std::optional<AttachmentReference> reference,
                                                           QString error) mutable {
                                    if (!reference) {
                                        QTextStream(stderr) << "FAIL: attachment upload failed: " << error << Qt::endl;
                                        app.exit(4);
                                        return;
                                    }
                                    attachment = *reference;
                                    TypedNode node;
                                    node.kind = TypedNodeKind::Attachment;
                                    node.attachment = *reference;
                                    InsertBlock fileBlock;
                                    fileBlock.block = BlockId{newUuid()};
                                    fileBlock.parentThread = ThreadId{QStringLiteral("root")};
                                    fileBlock.positionIntent = InsertIntent::end();
                                    fileBlock.bodyFormat = BodyFormat::waveBlocksJson();
                                    fileBlock.body = BlockBody::fromNodes(fileBlock.bodyFormat, {node}).canonicalBody();
                                    submit(batch(*root, {Operation{fileBlock}}),
                                        [&, submit, seedFailed, reference = *reference](QList<OperationOutcome> fileOutcomes) mutable {
                                        if (seedFailed(QStringLiteral("attachment reference"), fileOutcomes)) return;
                                        const CreateConversation createChild{
                                            *child, *host, QStringLiteral("T-1102 private child"),
                                            ConversationAnchor{*root, Anchor{*anchor, Position::null()}}};
                                        submit(batch(*child, {Operation{createChild},
                                                             Operation{AddParticipant{*bob, Role::Participant}}}),
                                            [&, submit, seedFailed, reference](QList<OperationOutcome> childOutcomes) mutable {
                                            if (seedFailed(QStringLiteral("private child and invitation"), childOutcomes)) return;
                                            InsertBlock childBlock;
                                            childBlock.block = BlockId{newUuid()};
                                            childBlock.parentThread = ThreadId{QStringLiteral("root")};
                                            childBlock.positionIntent = InsertIntent::end();
                                            childBlock.body = QStringLiteral("restored private child payload");
                                            submit(batch(*child, {Operation{childBlock}}),
                                                [&, submit, seedFailed, reference](QList<OperationOutcome> childContent) mutable {
                                                if (seedFailed(QStringLiteral("private child content"), childContent)) return;
                                                InsertBlock marker;
                                                marker.block = BlockId{QString::fromLatin1(kReceiptBlock)};
                                                marker.parentThread = ThreadId{QStringLiteral("root")};
                                                marker.positionIntent = InsertIntent::end();
                                                marker.body = QString::fromLatin1(kReceiptBody);
                                                OperationBatch retained{*root, QString::fromLatin1(kReceiptBatch),
                                                                       {Operation{marker}}};
                                                submit(retained, [&, seedFailed, reference](QList<OperationOutcome> receipt) {
                                                    if (seedFailed(QStringLiteral("retained receipt fixture"), receipt)) return;
                                                    QObject::connect(&transport, &WaveTransport::operationsDelivered, &app,
                                                        [&, reference](const ConversationId &conversation, Seq, Seq to,
                                                            const QList<Event> &events, const HistoryHash &hash) {
                                                            if (conversation == *root) {
                                                                rootRead = true;
                                                                expectedRootSeq = to.value;
                                                                expectedRootHash = hash;
                                                                for (const Event &event : events)
                                                                    if (const auto *block = std::get_if<InsertBlock>(&event.operation))
                                                                        rootHadAttachment |= block->body.contains(reference.digest());
                                                            } else if (conversation == *child) {
                                                                childRead = true;
                                                                expectedChildSeq = to.value;
                                                                expectedChildHash = hash;
                                                                for (const Event &event : events)
                                                                    if (const auto *block = std::get_if<InsertBlock>(&event.operation))
                                                                        childHadBody |= block->body.contains(QStringLiteral("restored private child payload"));
                                                            }
                                                            if (rootRead && childRead && rootHadAttachment && childHadBody) {
                                                                QJsonObject json;
                                                                json.insert(QStringLiteral("root"), root->value);
                                                                json.insert(QStringLiteral("rootBlock"), anchor->value);
                                                                json.insert(QStringLiteral("child"), child->value);
                                                                json.insert(QStringLiteral("rootSeq"), expectedRootSeq);
                                                                json.insert(QStringLiteral("rootHash"), QString::fromLatin1(expectedRootHash.bytes().toHex()));
                                                                json.insert(QStringLiteral("childSeq"), expectedChildSeq);
                                                                json.insert(QStringLiteral("childHash"), QString::fromLatin1(expectedChildHash.bytes().toHex()));
                                                                json.insert(QStringLiteral("receiptBatch"), QString::fromLatin1(kReceiptBatch));
                                                                json.insert(QStringLiteral("receiptSeq"), expectedRootSeq);
                                                                json.insert(QStringLiteral("attachmentDigest"), reference.digest());
                                                                out << QString::fromUtf8(
                                                                           QJsonDocument(json).toJson(QJsonDocument::Compact))
                                                                    << Qt::endl;
                                                                exitCode = 0;
                                                                app.quit();
                                                            }
                                                        });
                                                        transport.subscribe(*root);
                                                        transport.subscribe(*child);
                                                    });
                                                });
                                            });
                                        });
                                    });
                                });
                            });
                        });
                    });
                });
    }

    if (isVerify) {
        root.emplace(args.at(4));
        child.emplace(args.at(5));
        bool rootSeqOk = false;
        bool childSeqOk = false;
        expectedRootSeq = args.at(6).toLongLong(&rootSeqOk);
        expectedRootHash = HistoryHash{QByteArray::fromHex(args.at(7).toLatin1())};
        expectedChildSeq = args.at(8).toLongLong(&childSeqOk);
        expectedChildHash = HistoryHash{QByteArray::fromHex(args.at(9).toLatin1())};
        expectedDigest = args.at(10);
        expectedReceiptBatch = args.at(11);
        if (!rootSeqOk || !childSeqOk || !expectedRootHash.isValid() || !expectedChildHash.isValid())
            return fail(QStringLiteral("invalid restore manifest sequence or hash"));
        QObject::connect(&transport, &WaveTransport::operationsDelivered, &app,
            [&](const ConversationId &conversation, Seq, Seq to,
                const QList<Event> &events, const HistoryHash &hash) {
                if (conversation == *root) {
                    if (rootRead && to.value == expectedRootSeq + 1 && receiptRetried) {
                        const bool hasContinuedEdit = std::any_of(events.cbegin(), events.cend(),
                            [](const Event &event) {
                                const auto *replacement = std::get_if<ReplaceBody>(&event.operation);
                                return replacement
                                    && replacement->body == QStringLiteral("restored producer continuation");
                            });
                        if (!hasContinuedEdit || !hash.isValid()) {
                            exitCode = 5;
                            QTextStream(stderr) << "FAIL: restored producer continuation event is missing" << Qt::endl;
                            app.exit(exitCode);
                            return;
                        }
                        continuationEvent = true;
                        if (continuationAck) {
                            exitCode = 0;
                            out << "PASS: restored root/child hashes, attachment bytes, duplicate receipt, and producer continuation at sequence "
                                << to.value << Qt::endl;
                            app.quit();
                        }
                        return;
                    }
                    if (to.value != expectedRootSeq || hash != expectedRootHash) {
                        exitCode = 5;
                        QTextStream(stderr) << "FAIL: restored root frontier/hash differs" << Qt::endl;
                        app.exit(exitCode);
                        return;
                    }
                    rootRead = true;
                    for (const Event &event : events)
                        if (const auto *block = std::get_if<InsertBlock>(&event.operation))
                            rootHadAttachment |= block->body.contains(expectedDigest);
                    if (!rootHadAttachment) {
                        exitCode = 5;
                        QTextStream(stderr) << "FAIL: root history does not reference restored attachment" << Qt::endl;
                        app.exit(exitCode);
                        return;
                    }
                    transport.downloadAttachment(*root, expectedDigest,
                        [&](std::optional<QByteArray> bytes, QString error) {
                            attachmentRead = bytes && *bytes == QByteArray(kAttachmentBytes, sizeof(kAttachmentBytes) - 1);
                            if (!attachmentRead) {
                                exitCode = 5;
                                QTextStream(stderr) << "FAIL: restored attachment mismatch: " << error << Qt::endl;
                                app.exit(exitCode);
                                return;
                            }
                            maybeRetry();
                        });
                } else if (conversation == *child) {
                    if (to.value != expectedChildSeq || hash != expectedChildHash) {
                        exitCode = 5;
                        QTextStream(stderr) << "FAIL: restored private child frontier/hash differs" << Qt::endl;
                        app.exit(exitCode);
                        return;
                    }
                    childRead = true;
                    for (const Event &event : events)
                        if (const auto *block = std::get_if<InsertBlock>(&event.operation))
                            childHadBody |= block->body.contains(QStringLiteral("restored private child payload"));
                    if (!childHadBody) {
                        exitCode = 5;
                        QTextStream(stderr) << "FAIL: restored child content is missing" << Qt::endl;
                        app.exit(exitCode);
                        return;
                    }
                    maybeRetry();
                }
            });
        QObject::connect(&transport, &WaveTransport::batchResolved, &app,
            [&](const ConversationId &conversation, const QString &batchId,
                const QList<OperationOutcome> &outcomes) {
                if (conversation != *root)
                    return;
                if (!continuationBatchId.isEmpty() && batchId == continuationBatchId) {
                    if (outcomes.size() != 1 || !std::holds_alternative<Applied>(outcomes.first())
                        || std::get<Applied>(outcomes.first()).seq.value != expectedRootSeq + 1) {
                        exitCode = 6;
                        QTextStream(stderr) << "FAIL: restored producer update was not accepted at the next sequence" << Qt::endl;
                        app.exit(exitCode);
                        return;
                    }
                    continuationAck = true;
                    if (continuationEvent) {
                        exitCode = 0;
                        out << "PASS: restored root/child hashes, attachment bytes, duplicate receipt, and producer continuation at sequence "
                            << expectedRootSeq + 1 << Qt::endl;
                        app.quit();
                    }
                    return;
                }
                if (batchId != expectedReceiptBatch)
                    return;
                if (outcomes.size() != 1 || !std::holds_alternative<Applied>(outcomes.first())
                    || std::get<Applied>(outcomes.first()).seq.value != expectedRootSeq) {
                    exitCode = 6;
                    QTextStream(stderr) << "FAIL: duplicate did not return its original accepted receipt" << Qt::endl;
                    app.exit(exitCode);
                    return;
                }
                receiptRetried = true;
                const ReplaceBody continuation{BlockId{args.at(12)}, Revision{2},
                    QStringLiteral("restored producer continuation")};
                const OperationBatch next = OperationBatch::create(*root, {Operation{continuation}});
                continuationBatchId = next.batchId;
                transport.submit(next);
            });
        QObject::connect(&transport, &WaveTransport::connectionStateChanged, &app,
            [&](ConnectionState state) {
                if (state == ConnectionState::Online && !started) {
                    started = true;
                    transport.subscribe(*root);
                    transport.subscribe(*child);
                }
            });
    }

    if (isOutsider) {
        child.emplace(args.at(4));
        bool sawContent = false;
        QObject::connect(&transport, &WaveTransport::operationsDelivered, &app,
            [&](const ConversationId &conversation, Seq, Seq, const QList<Event> &,
                const HistoryHash &) {
                if (conversation == *child)
                    sawContent = true;
            });
        QObject::connect(&transport, &WaveTransport::connectionProblem, &app,
            [&](ConnectionProblem problem) {
                if (!started) {
                    exitCode = 7;
                    QTextStream(stderr) << "FAIL: parent-only reader failed before subscription" << Qt::endl;
                    app.exit(exitCode);
                    return;
                }
                if (problem == ConnectionProblem::AuthenticationRejected) {
                    if (sawContent) {
                        exitCode = 8;
                        QTextStream(stderr) << "FAIL: parent-only reader received private child content" << Qt::endl;
                    } else {
                        exitCode = 0;
                        out << "PASS: parent-only reader was refused the private child without content" << Qt::endl;
                    }
                    app.quit();
                }
            });
        QObject::connect(&transport, &WaveTransport::connectionStateChanged, &app,
            [&](ConnectionState state) {
                if (state == ConnectionState::Online && !started) {
                    started = true;
                    transport.subscribe(*child);
                }
            });
    }

    maybeRetry = [&] {
        if (!isVerify || !rootRead || !childRead || !attachmentRead || receiptRetried)
            return;
        if (expectedReceiptBatch == QStringLiteral("-")) {
            receiptRetried = true;
            exitCode = 0;
            out << "PASS: restored root/child hashes and attachment bytes" << Qt::endl;
            app.quit();
            return;
        }
        InsertBlock marker;
        marker.block = BlockId{QString::fromLatin1(kReceiptBlock)};
        marker.parentThread = ThreadId{QStringLiteral("root")};
        marker.positionIntent = InsertIntent::end();
        marker.body = QString::fromLatin1(kReceiptBody);
        transport.submit(OperationBatch{*root, expectedReceiptBatch, {Operation{marker}}});
    };

    QObject::connect(&transport, &WaveTransport::connectionProblem, &app,
        [&](ConnectionProblem problem) {
            if (isVerify || isOutsider)
                return;
            if (exitCode != 0) {
                QTextStream(stderr) << "FAIL: WSS connection problem " << static_cast<int>(problem) << Qt::endl;
                exitCode = 9;
                app.exit(exitCode);
            }
        });
    transport.connectToHost();
    const int eventLoopResult = app.exec();
    transport.disconnectFromHost();
    return eventLoopResult == 0 ? exitCode : eventLoopResult;
}
