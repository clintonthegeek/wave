// SPDX-License-Identifier: GPL-3.0-or-later
// Authenticated multi-session capacity probe for T-1105. Every test account uses
// an independent WebSocketTransport; sessions do not share a client cache.

#include "wave/Document.h"
#include "wave/Operation.h"
#include "wave/WaveTransport.h"
#include "wave/wire/WebSocketTransport.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QTimer>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTextStream>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <optional>
#include <memory>
#include <sys/resource.h>
#include <vector>

using namespace Wave;

namespace
{

QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QJsonObject distribution(const QList<qint64> &samples)
{
    if (samples.isEmpty())
        return {{QStringLiteral("count"), 0}};
    QList<qint64> sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    const auto percentile = [&sorted](double p) {
        const qsizetype index = std::min(sorted.size() - 1,
            static_cast<qsizetype>(std::ceil(p * static_cast<double>(sorted.size()))) - 1);
        return sorted.at(std::max<qsizetype>(0, index));
    };
    return {{QStringLiteral("count"), sorted.size()},
            {QStringLiteral("p50_us"), percentile(0.50)},
            {QStringLiteral("p95_us"), percentile(0.95)},
            {QStringLiteral("max_us"), sorted.last()}};
}

bool configureCa(const QString &path)
{
    const QList<QSslCertificate> authorities = QSslCertificate::fromPath(path);
    if (authorities.isEmpty())
        return false;
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    QList<QSslCertificate> roots = tls.caCertificates();
    roots.append(authorities);
    tls.setCaCertificates(roots);
    QSslConfiguration::setDefaultConfiguration(tls);
    return true;
}

bool waitOnline(Wire::WebSocketTransport &transport)
{
    if (transport.connectionState() == ConnectionState::Online)
        return true;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    bool online = false;
    QObject::connect(&transport, &WaveTransport::connectionStateChanged, &loop,
                     [&](ConnectionState state) {
        if (state == ConnectionState::Online) {
            online = true;
            loop.quit();
        }
    });
    QObject::connect(&transport, &WaveTransport::connectionProblem, &loop,
                     [&](ConnectionProblem) { loop.quit(); });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(30000);
    transport.connectToHost();
    if (transport.connectionState() != ConnectionState::Online)
        loop.exec();
    return online || transport.connectionState() == ConnectionState::Online;
}

QList<OperationOutcome> submitAndWait(WaveTransport &transport,
                                      const OperationBatch &batch,
                                      qint64 *elapsedUs = nullptr,
                                      bool *timedOut = nullptr)
{
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QList<OperationOutcome> outcomes;
    bool answered = false;
    bool didTimeOut = false;
    const QMetaObject::Connection answer = QObject::connect(
        &transport, &WaveTransport::batchResolved, &loop,
        [&](const ConversationId &conversation, const QString &batchId,
            const QList<OperationOutcome> &resolved) {
            if (conversation != batch.conversation || batchId != batch.batchId)
                return;
            outcomes = resolved;
            answered = true;
            loop.quit();
        });
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&] {
        didTimeOut = true;
        loop.quit();
    });
    QElapsedTimer timer;
    timer.start();
    transport.submit(batch);
    if (!answered) {
        timeout.start(30000);
        loop.exec();
    }
    if (elapsedUs)
        *elapsedUs = timer.nsecsElapsed() / 1000;
    if (timedOut)
        *timedOut = didTimeOut;
    QObject::disconnect(answer);
    return outcomes;
}

std::optional<Seq> acceptedSequence(const QList<OperationOutcome> &outcomes)
{
    if (outcomes.size() != 1)
        return std::nullopt;
    if (const auto *applied = std::get_if<Applied>(&outcomes.first()))
        return applied->seq;
    return std::nullopt;
}

QString outcomeDescription(const QList<OperationOutcome> &outcomes, bool timedOut)
{
    if (timedOut)
        return QStringLiteral("no batch resolution within 30 seconds");
    if (outcomes.size() != 1)
        return QStringLiteral("received %1 operation outcomes").arg(outcomes.size());
    if (std::holds_alternative<Refusal>(outcomes.first()))
        return QStringLiteral("host refused the operation");
    if (const auto *rejected = std::get_if<Rejected>(&outcomes.first()))
        return QStringLiteral("operation rejected (%1)").arg(rejectionReasonId(rejected->reason));
    if (const auto *failed = std::get_if<Failed>(&outcomes.first()))
        return QStringLiteral("host failed the operation: %1").arg(failed->reason);
    return QStringLiteral("operation was not applied");
}

bool waitForCatchup(const QList<ConversationId> &conversations,
                    const QHash<QString, qint64> &frontiers,
                    Wire::WebSocketTransport &peer,
                    qint64 &elapsedUs,
                    qint64 &receivedEvents,
                    QString &diagnosis)
{
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QHash<QString, qint64> observed;
    for (const ConversationId &conversation : conversations)
        observed.insert(conversation.value, 0);
    QElapsedTimer timer;
    timer.start();
    bool historyMismatch = false;
    QObject::connect(&peer, &WaveTransport::historyMismatch, &loop,
                     [&](const ConversationId &, Seq, const HistoryHash &, const HistoryHash &) {
        historyMismatch = true;
    });
    QObject::connect(&peer, &WaveTransport::operationsDelivered, &loop,
                     [&](const ConversationId &conversation, Seq, Seq toSeq,
                         const QList<Event> &events, const HistoryHash &) {
        if (!observed.contains(conversation.value))
            return;
        observed[conversation.value] = std::max(observed.value(conversation.value),
                                                static_cast<qint64>(toSeq.value));
        receivedEvents += events.size();
        bool complete = true;
        for (const ConversationId &id : conversations)
            complete &= observed.value(id.value) >= frontiers.value(id.value);
        if (complete)
            loop.quit();
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    for (const ConversationId &conversation : conversations)
        peer.subscribe(conversation);
    timeout.start(120000);
    bool complete = true;
    for (const ConversationId &id : conversations)
        complete &= observed.value(id.value) >= frontiers.value(id.value);
    if (!complete)
        loop.exec();
    elapsedUs = timer.nsecsElapsed() / 1000;
    complete = true;
    for (const ConversationId &id : conversations)
        complete &= observed.value(id.value) >= frontiers.value(id.value);
    if (!complete) {
        QStringList progress;
        for (qsizetype i = 0; i < conversations.size(); ++i) {
            const ConversationId &id = conversations.at(i);
            progress.append(QStringLiteral("conversation %1: expected %2, received through %3")
                .arg(i + 1).arg(frontiers.value(id.value)).arg(observed.value(id.value)));
        }
        diagnosis = QStringLiteral("peer state %1; events delivered %2; history mismatch %3; %4")
            .arg(connectionStateId(peer.connectionState())).arg(receivedEvents)
            .arg(historyMismatch ? QStringLiteral("yes") : QStringLiteral("no"))
            .arg(progress.join(QStringLiteral("; ")));
    }
    return complete;
}

QByteArray attachmentBytes(qint64 size, int index)
{
    QByteArray bytes(size, Qt::Uninitialized);
    quint32 state = static_cast<quint32>(index) + 0x9e3779b9U;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        bytes[i] = static_cast<char>(state & 0xffU);
    }
    if (bytes.size() >= 4) {
        bytes[0] = static_cast<char>(index & 0xff);
        bytes[1] = static_cast<char>((index >> 8) & 0xff);
        bytes[2] = static_cast<char>((index >> 16) & 0xff);
        bytes[3] = static_cast<char>((index >> 24) & 0xff);
    }
    return bytes;
}

bool allApplied(const QList<OperationOutcome> &outcomes)
{
    return outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first());
}

bool uploadAndWait(Wire::WebSocketTransport &transport, const ConversationId &conversation,
                   const QString &name, const QByteArray &bytes,
                   std::optional<AttachmentReference> &reference, qint64 &elapsedUs)
{
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QString error;
    bool answered = false;
    QElapsedTimer timer;
    timer.start();
    transport.uploadAttachment(conversation, QStringLiteral("application/octet-stream"), name,
        bytes, [&](std::optional<AttachmentReference> uploaded, QString detail) {
            reference = std::move(uploaded);
            error = std::move(detail);
            answered = true;
            loop.quit();
        });
    if (!answered) {
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(60000);
        loop.exec();
    }
    elapsedUs = timer.nsecsElapsed() / 1000;
    return answered && reference.has_value() && error.isEmpty();
}

void fail(const QString &message)
{
    QTextStream(stderr) << "network capacity probe failed: " << message << Qt::endl;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = QCoreApplication::arguments();
    QTextStream out(stdout);
    if (args.size() != 12) {
        QTextStream(stderr) << "usage: t1105-network <wss-url> <owner> <peer> <host> "
                               "<users> <conversations> <events-per-conversation> <body-bytes> "
                               "<attachments> <attachment-bytes> <ca.pem>\n";
        return 64;
    }
    bool ok[6]{};
    const qint64 userCount = args.at(5).toLongLong(&ok[0]);
    const qint64 conversationsN = args.at(6).toLongLong(&ok[1]);
    const qint64 eventsPerConversation = args.at(7).toLongLong(&ok[2]);
    const qint64 bodyBytes = args.at(8).toLongLong(&ok[3]);
    const qint64 attachmentCount = args.at(9).toLongLong(&ok[4]);
    const qint64 attachmentSize = args.at(10).toLongLong(&ok[5]);
    if (!std::all_of(std::begin(ok), std::end(ok), [](bool value) { return value; })
        || userCount < 2 || userCount > 25
        || conversationsN < 1 || conversationsN > 1000
        || eventsPerConversation < 1 || eventsPerConversation > 1000
        || bodyBytes < 1 || bodyBytes > 1024 * 1024
        || attachmentCount < 0 || attachmentCount > 1000
        || attachmentSize < 0 || attachmentSize > 10LL * 1024 * 1024
        || (attachmentCount > 0 && attachmentSize == 0)
        || conversationsN * (eventsPerConversation + userCount) > 1050000
        || attachmentCount * attachmentSize > 10LL * 1024 * 1024 * 1024) {
        fail(QStringLiteral("workload is outside the safe argument bounds"));
        return 2;
    }
    const QUrl url(args.at(1));
    const Actor owner{args.at(2)};
    const Actor peerActor{args.at(3)};
    const Host host{args.at(4)};
    const QJsonArray credentialRows = QJsonDocument::fromJson(
        qgetenv("WAVE_CAPACITY_CLIENT_CREDENTIALS")).array();
    if (url.scheme() != QStringLiteral("wss") || owner.isNull() || peerActor.isNull()
        || host.isNull() || credentialRows.size() != userCount
        || !configureCa(args.at(11))) {
        fail(QStringLiteral("WSS endpoint, provisioned users, password environment or CA is invalid"));
        return 2;
    }

    std::vector<std::unique_ptr<Wire::WebSocketTransport>> userTransports;
    QList<Actor> userActors;
    QElapsedTimer connectTimer;
    connectTimer.start();
    for (qsizetype index = 0; index < credentialRows.size(); ++index) {
        const QJsonObject row = credentialRows.at(index).toObject();
        const Actor actor{row.value(QStringLiteral("actor")).toString()};
        const QString password = row.value(QStringLiteral("password")).toString();
        if (actor.isNull() || password.isEmpty()
            || (index == 0 && actor != owner) || (index == 1 && actor != peerActor)) {
            fail(QStringLiteral("authenticated client credential list is invalid"));
            return 2;
        }
        auto transport = std::make_unique<Wire::WebSocketTransport>(url);
        transport->setCredentials(actor, password);
        if (!waitOnline(*transport)) {
            fail(QStringLiteral("an authenticated service session could not connect"));
            return 3;
        }
        userActors.append(actor);
        userTransports.push_back(std::move(transport));
    }
    auto &ownerTransport = *userTransports.at(0);
    auto &peerTransport = *userTransports.at(1);
    const qint64 connectMs = connectTimer.elapsed();

    QList<ConversationId> conversations;
    QHash<QString, qint64> frontiers;
    QList<qint64> createSamples;
    QList<qint64> membershipSamples;
    QList<qint64> contributionSamples;
    QList<qint64> editSamples;
    QList<qint64> attachmentReferenceSamples;
    QList<qint64> uploadSamples;
    qint64 eventCount = 0;
    qint64 totalBlobBytes = 0;
    QList<BlockId> firstBlocks;
    QElapsedTimer seedTimer;
    seedTimer.start();
    for (qint64 c = 0; c < conversationsN; ++c) {
        const ConversationId conversation{QStringLiteral("%1@%2")
            .arg(newUuid().remove(QLatin1Char('-')), host.domain)};
        const CreateConversation create{conversation, host,
            QStringLiteral("Capacity conversation %1").arg(c + 1), std::nullopt};
        qint64 elapsedUs = 0;
        const auto created = acceptedSequence(submitAndWait(ownerTransport,
            OperationBatch::create(conversation, {Operation{create}}), &elapsedUs));
        createSamples.append(elapsedUs);
        if (!created) {
            fail(QStringLiteral("service did not accept conversation creation"));
            return 4;
        }
        ++eventCount;
        qint64 frontier = created->value;

        for (qint64 user = 1; user < userCount; ++user) {
            const Actor participant = userActors.at(static_cast<qsizetype>(user));
            const AddParticipant add{participant, Role::Participant};
            elapsedUs = 0;
            const auto admitted = acceptedSequence(submitAndWait(ownerTransport,
                OperationBatch::create(conversation, {Operation{add}}), &elapsedUs));
            membershipSamples.append(elapsedUs);
            if (!admitted) {
                fail(QStringLiteral("service did not accept authenticated participant membership"));
                return 4;
            }
            ++eventCount;
            frontier = admitted->value;
        }

        for (qint64 e = 0; e < eventsPerConversation; ++e) {
            InsertBlock insert;
            insert.block = BlockId{newUuid()};
            insert.parentThread = ThreadId{QStringLiteral("root")};
            insert.positionIntent = InsertIntent::end();
            insert.body = QStringLiteral("event %1 ").arg(e)
                + QString(bodyBytes, QLatin1Char('x'));
            insert.bodyFormat = BodyFormat::textPlain();
            elapsedUs = 0;
            bool timedOut = false;
            const auto outcomes = submitAndWait(ownerTransport,
                OperationBatch::create(conversation, {Operation{insert}}), &elapsedUs, &timedOut);
            const auto applied = acceptedSequence(outcomes);
            contributionSamples.append(elapsedUs);
            if (!applied) {
                fail(QStringLiteral("service did not accept a plain-text contribution: %1")
                         .arg(outcomeDescription(outcomes, timedOut)));
                return 4;
            }
            frontier = applied->value;
            if (e == 0)
                firstBlocks.append(insert.block);
            ++eventCount;
        }
        conversations.append(conversation);
        frontiers.insert(conversation.value, frontier);
    }

    for (qint64 i = 0; i < attachmentCount; ++i) {
        const ConversationId conversation = conversations.at(i % conversations.size());
        const QByteArray bytes = attachmentBytes(attachmentSize, static_cast<int>(i));
        std::optional<AttachmentReference> reference;
        qint64 elapsedUs = 0;
        if (!uploadAndWait(ownerTransport, conversation,
                           QStringLiteral("capacity-%1.bin").arg(i), bytes,
                           reference, elapsedUs)) {
            fail(QStringLiteral("service did not accept synthetic attachment bytes"));
            return 5;
        }
        uploadSamples.append(elapsedUs);
        TypedNode node;
        node.kind = TypedNodeKind::Attachment;
        node.attachment = *reference;
        const BlockBody body = BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {node});
        InsertBlock insert;
        insert.block = BlockId{newUuid()};
        insert.parentThread = ThreadId{QStringLiteral("root")};
        insert.positionIntent = InsertIntent::end();
        insert.body = body.canonicalBody();
        insert.bodyFormat = BodyFormat::waveBlocksJson();
        elapsedUs = 0;
        const auto applied = acceptedSequence(submitAndWait(ownerTransport,
            OperationBatch::create(conversation, {Operation{insert}}), &elapsedUs));
        attachmentReferenceSamples.append(elapsedUs);
        if (!applied) {
            fail(QStringLiteral("service did not accept the typed attachment reference"));
            return 5;
        }
        frontiers[conversation.value] = applied->value;
        ++eventCount;
        totalBlobBytes += bytes.size();
    }

    const ConversationId editedConversation = conversations.first();
    qint64 editedBlockRevision = 1;
    for (int sample = 0; sample < 20; ++sample) {
        const ReplaceBody replace{firstBlocks.first(), Revision{editedBlockRevision},
            QStringLiteral("edited body %1").arg(sample) + QString(bodyBytes, QLatin1Char('y')),
            BodyFormat::textPlain(), std::nullopt};
        qint64 elapsedUs = 0;
        const auto applied = acceptedSequence(submitAndWait(ownerTransport,
            OperationBatch::create(editedConversation, {Operation{replace}}), &elapsedUs));
        editSamples.append(elapsedUs);
        if (!applied) {
            fail(QStringLiteral("service did not accept a current-revision body edit"));
            return 5;
        }
        ++editedBlockRevision;
        frontiers[editedConversation.value] = applied->value;
        ++eventCount;
    }
    const qint64 seedMs = seedTimer.elapsed();

    qint64 catchupUs = 0;
    qint64 catchupEvents = 0;
    QString catchupDiagnosis;
    if (!waitForCatchup(conversations, frontiers, peerTransport, catchupUs, catchupEvents,
                        catchupDiagnosis)) {
        fail(QStringLiteral("peer did not receive each conversation's complete history: %1")
                 .arg(catchupDiagnosis));
        return 6;
    }
    if (catchupEvents < eventCount) {
        fail(QStringLiteral("peer catch-up omitted generated canonical events"));
        return 6;
    }

    qint64 additionalCatchupUs = 0;
    qint64 additionalCatchupEvents = 0;
    for (size_t index = 2; index < userTransports.size(); ++index) {
        qint64 elapsedUs = 0;
        qint64 received = 0;
        QString diagnosis;
        if (!waitForCatchup({conversations.first()}, frontiers, *userTransports.at(index),
                            elapsedUs, received, diagnosis)) {
            fail(QStringLiteral("authenticated peer could not catch up before fanout: %1")
                     .arg(diagnosis));
            return 6;
        }
        additionalCatchupUs += elapsedUs;
        additionalCatchupEvents += received;
    }

    QList<qint64> liveSamples;
    const ConversationId liveConversation = conversations.first();
    qint64 liveExpectedSeq = frontiers.value(liveConversation.value) + 1;
    // Each live sample uses a local monotonic timer; the callback is delivered to
    // this process's peer session as soon as the separate TLS connection receives it.
    for (int sample = 0; sample < 20; ++sample) {
        InsertBlock insert;
        insert.block = BlockId{newUuid()};
        insert.parentThread = ThreadId{QStringLiteral("root")};
        insert.positionIntent = InsertIntent::end();
        insert.body = QStringLiteral("live update %1").arg(sample);
        insert.bodyFormat = BodyFormat::textPlain();
        const qint64 expectedSeq = liveExpectedSeq++;
        QElapsedTimer timer;
        timer.start();
        QSet<qsizetype> deliveredUsers;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QList<QMetaObject::Connection> deliveredConnections;
        for (size_t userIndex = 1; userIndex < userTransports.size(); ++userIndex) {
            deliveredConnections.append(QObject::connect(
                userTransports.at(userIndex).get(), &WaveTransport::operationsDelivered, &loop,
                [&, userIndex](const ConversationId &conversation, Seq, Seq toSeq,
                               const QList<Event> &, const HistoryHash &) {
                    if (conversation == liveConversation && toSeq.value >= expectedSeq) {
                        deliveredUsers.insert(static_cast<qsizetype>(userIndex));
                        if (deliveredUsers.size() == static_cast<qsizetype>(userTransports.size() - 1))
                            loop.quit();
                    }
                }));
        }
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(30000);
        qint64 writeUs = 0;
        const auto applied = acceptedSequence(submitAndWait(ownerTransport,
            OperationBatch::create(liveConversation, {Operation{insert}}), &writeUs));
        if (!applied) {
            for (const auto &connection : deliveredConnections)
                QObject::disconnect(connection);
            fail(QStringLiteral("service refused a live-update timing contribution"));
            return 7;
        }
        if (deliveredUsers.size() != static_cast<qsizetype>(userTransports.size() - 1))
            loop.exec();
        for (const auto &connection : deliveredConnections)
            QObject::disconnect(connection);
        if (deliveredUsers.size() != static_cast<qsizetype>(userTransports.size() - 1)) {
            fail(QStringLiteral("not all authenticated peers received a live update"));
            return 7;
        }
        liveSamples.append(timer.nsecsElapsed() / 1000);
    }

    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const qint64 expectedHistory = eventCount;
    const QJsonObject result{
        {QStringLiteral("mode"), QStringLiteral("authenticated WSS service; independent sessions in one process")},
        {QStringLiteral("build_id"), QStringLiteral(WAVE_T1105_BUILD_ID)},
        {QStringLiteral("compiler"), QStringLiteral(WAVE_T1105_COMPILER)},
        {QStringLiteral("dataset"), QJsonObject{
            {QStringLiteral("conversations"), conversations.size()},
            {QStringLiteral("participants_per_conversation"), userCount},
            {QStringLiteral("authenticated_sessions"), static_cast<qint64>(userTransports.size())},
            {QStringLiteral("text_events_per_conversation"), eventsPerConversation},
            {QStringLiteral("body_bytes_requested"), bodyBytes},
            {QStringLiteral("typed_attachments"), attachmentCount},
            {QStringLiteral("attachment_bytes_each"), attachmentSize},
            {QStringLiteral("attachment_bytes_total"), totalBlobBytes},
            {QStringLiteral("canonical_event_count_before_live_samples"), eventCount},
            {QStringLiteral("history_page_events_received_by_peer"), catchupEvents}}},
        {QStringLiteral("timings"), QJsonObject{
            {QStringLiteral("authenticated_sessions_connect_ms"), connectMs},
            {QStringLiteral("authenticated_sessions_connected"), static_cast<qint64>(userTransports.size())},
            {QStringLiteral("seed_total_ms"), seedMs},
            {QStringLiteral("conversation_create_ack_us"), distribution(createSamples)},
            {QStringLiteral("membership_add_ack_us"), distribution(membershipSamples)},
            {QStringLiteral("edit_service_acceptance_us"), distribution(editSamples)},
            {QStringLiteral("attachment_reference_append_us"), distribution(attachmentReferenceSamples)},
            {QStringLiteral("contribution_append_us"), distribution(contributionSamples)},
            {QStringLiteral("attachment_upload_us"), distribution(uploadSamples)},
            {QStringLiteral("cold_peer_catchup_us"), catchupUs},
            {QStringLiteral("additional_users_first_conversation_catchup_total_us"), additionalCatchupUs},
            {QStringLiteral("additional_users_first_conversation_events_received"), additionalCatchupEvents},
            {QStringLiteral("cold_peer_events_per_second"), catchupUs > 0
                 ? (catchupEvents * 1000000 / catchupUs) : 0},
            {QStringLiteral("peer_live_update_us"), distribution(liveSamples)}}},
        {QStringLiteral("peak_rss_kib"), static_cast<qint64>(usage.ru_maxrss)},
        {QStringLiteral("correctness"), QJsonObject{
            {QStringLiteral("seeded_canonical_events"), expectedHistory},
            {QStringLiteral("peer_received_at_least_all_seeded_events"), catchupEvents >= expectedHistory},
            {QStringLiteral("live_samples_received_by_every_peer"), liveSamples.size()},
            {QStringLiteral("authenticated_peer_count"), static_cast<qint64>(userTransports.size() - 1)}}},
        {QStringLiteral("limitations"), QStringLiteral(
            "Authenticated clients are separate sessions in one process; "
            "the service and data root are real separate processes. This is not a "
            "fresh-operator deployment or user-approved capacity envelope.")}
    };
    out << QJsonDocument(result).toJson(QJsonDocument::Indented);
    for (const auto &transport : userTransports)
        transport->disconnectFromHost();
    return 0;
}
