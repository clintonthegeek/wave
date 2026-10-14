// SPDX-License-Identifier: GPL-3.0-or-later
// Reproducible, disposable local capacity probe for T-1105. This is deliberately
// not a CTest: it reports timings and accepts an explicitly bounded workload.

#include "wave/AttachmentBlobStore.h"
#include "wave/ConversationWriter.h"
#include "wave/Document.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/LogCache.h"
#include "wave/StoreConversationSource.h"
#include "wave/shell/ShellWindow.h"
#include "ConversationPane.h"

#include <KLocalizedString>
#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QStorageInfo>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <optional>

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

qint64 treeBytes(const QString &path)
{
    qint64 bytes = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        bytes += it.fileInfo().size();
    }
    return bytes;
}

qint64 peakRssKiB()
{
    QFile status(QStringLiteral("/proc/self/status"));
    if (!status.open(QIODevice::ReadOnly))
        return -1;
    const QList<QByteArray> lines = status.readAll().split('\n');
    for (const QByteArray &line : lines) {
        if (line.startsWith("VmHWM:")) {
            const QList<QByteArray> fields = line.simplified().split(' ');
            if (fields.size() >= 2)
                return fields.at(1).toLongLong();
        }
    }
    return -1;
}

std::optional<Failed> openStores(EventStore &store, LocalStore &local,
                                 AttachmentBlobStore &blobs)
{
    if (const auto failure = store.open())
        return failure;
    if (const auto failure = local.open())
        return failure;
    return blobs.open();
}

QString cpuModel()
{
    QFile cpu(QStringLiteral("/proc/cpuinfo"));
    if (!cpu.open(QIODevice::ReadOnly))
        return QStringLiteral("unavailable");
    for (const QByteArray &line : cpu.readAll().split('\n')) {
        if (line.startsWith("model name"))
            return QString::fromUtf8(line.mid(line.indexOf(':') + 1).trimmed());
    }
    return QStringLiteral("unavailable");
}

qint64 totalMemoryKiB()
{
    QFile memory(QStringLiteral("/proc/meminfo"));
    if (!memory.open(QIODevice::ReadOnly))
        return -1;
    for (const QByteArray &line : memory.readAll().split('\n')) {
        if (line.startsWith("MemTotal:")) {
            const QList<QByteArray> fields = line.simplified().split(' ');
            if (fields.size() >= 2)
                return fields.at(1).toLongLong();
        }
    }
    return -1;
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

void printFailure(const QString &message)
{
    QTextStream(stderr) << "capacity probe failed: " << message << Qt::endl;
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    KLocalizedString::setApplicationDomain("wave");
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Disposable local T-1105 capacity probe"));
    parser.addHelpOption();
    const auto option = [&parser](const QString &name, const QString &description,
                                  const QString &defaultValue) {
        parser.addOption(QCommandLineOption(name, description, QStringLiteral("n"), defaultValue));
    };
    option(QStringLiteral("conversations"), QStringLiteral("number of conversations"), QStringLiteral("2"));
    option(QStringLiteral("events"), QStringLiteral("plain-text contributions per conversation"), QStringLiteral("20"));
    option(QStringLiteral("body-bytes"), QStringLiteral("UTF-8 bytes per plain-text contribution"), QStringLiteral("128"));
    option(QStringLiteral("users"), QStringLiteral("participants per conversation, including owner"), QStringLiteral("2"));
    option(QStringLiteral("attachments"), QStringLiteral("typed attachment contributions"), QStringLiteral("2"));
    option(QStringLiteral("attachment-bytes"), QStringLiteral("bytes per attachment"), QStringLiteral("1048576"));
    parser.addOption(QCommandLineOption(QStringLiteral("data-dir"),
        QStringLiteral("retain generated stores under this disposable directory"), QStringLiteral("path")));
    parser.process(app);

    bool valid = true;
    const auto number = [&parser, &valid](const QString &name) {
        bool ok = false;
        const qint64 value = parser.value(name).toLongLong(&ok);
        valid = valid && ok;
        return value;
    };
    const qint64 conversations = number(QStringLiteral("conversations"));
    const qint64 eventsPerConversation = number(QStringLiteral("events"));
    const qint64 bodyBytes = number(QStringLiteral("body-bytes"));
    const qint64 users = number(QStringLiteral("users"));
    const qint64 attachmentCount = number(QStringLiteral("attachments"));
    const qint64 attachmentSize = number(QStringLiteral("attachment-bytes"));
    if (!valid || conversations < 1 || conversations > 1000
        || eventsPerConversation < 1 || eventsPerConversation > 10000
        || bodyBytes < 1 || bodyBytes > 1024 * 1024
        || users < 1 || users > 1000 || attachmentCount < 0 || attachmentCount > 1000
        || attachmentSize < 0 || attachmentSize > 25LL * 1024 * 1024) {
        printFailure(QStringLiteral("workload is outside the safe argument bounds; see --help"));
        return 2;
    }

    // /tmp is often a small tmpfs. Keep the default disposable fixture beside
    // this build if the system temp volume is cramped; the explicit --data-dir
    // remains available for a separate benchmark volume.
    const QString appTempTemplate = QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("wave-t1105-XXXXXX"));
    QTemporaryDir temporary(appTempTemplate);
    const QString directory = parser.isSet(QStringLiteral("data-dir"))
        ? QDir::cleanPath(parser.value(QStringLiteral("data-dir"))) : temporary.path();
    if (directory.isEmpty() || (!parser.isSet(QStringLiteral("data-dir")) && !temporary.isValid())) {
        printFailure(QStringLiteral("cannot create isolated temporary state"));
        return 2;
    }
    QDir().mkpath(directory);
    if (parser.isSet(QStringLiteral("data-dir"))
        && !QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::System
                                      | QDir::NoDotAndDotDot).isEmpty()) {
        printFailure(QStringLiteral("--data-dir must name an empty disposable directory"));
        return 2;
    }
    const QStorageInfo storage(directory);
    const qint64 requestedBlobBytes = attachmentCount * attachmentSize;
    const qint64 generatedEvents = conversations * (1 + (users - 1)
        + eventsPerConversation) + attachmentCount;
    const qint64 requestedTextBytes = conversations * eventsPerConversation * bodyBytes;
    const qint64 estimate = requestedBlobBytes + requestedTextBytes * 3
        + generatedEvents * 8192 + 128LL * 1024 * 1024;
    if (!storage.isValid()) {
        printFailure(QStringLiteral("cannot determine available disk space for the workload"));
        return 2;
    }
    if (estimate > storage.bytesAvailable()) {
        printFailure(QStringLiteral("estimated workload needs %1 bytes; only %2 bytes are available")
                         .arg(estimate)
                         .arg(storage.bytesAvailable()));
        return 2;
    }

    const Actor owner{QStringLiteral("owner@capacity.invalid")};
    const Host host{QStringLiteral("capacity.invalid")};
    QList<ConversationId> conversationIds;
    QList<BlockId> firstBlocks;
    QList<qint64> appendSamples;
    QList<qint64> attachmentSamples;
    QList<qint64> participantSamples;
    QElapsedTimer startupTimer;
    qint64 startupMs = 0;
    qint64 measuredEvents = 0;
    qint64 participantCount = 0;
    qint64 attachmentBytesTotal = 0;

    {
        EventStore store(QDir(directory).filePath(QStringLiteral("wave.db")));
        LocalStore local(directory);
        AttachmentBlobStore blobs(QDir(directory).filePath(QStringLiteral("attachments")));
        if (const auto failure = openStores(store, local, blobs)) {
            printFailure(failure->reason);
            return 2;
        }
        LogCache cache(store);
        LocalTransport transport(store, &cache);
        transport.setActor(owner);
        transport.setAttachmentBlobStore(&blobs);
        StoreConversationSource source(store, &cache, &transport, local);
        source.setActor(owner);
        ConversationWriter writer(&transport);
        writer.setActor(owner);

        startupTimer.start();
        for (qint64 c = 0; c < conversations; ++c) {
            const auto made = writer.createConversation(host, QStringLiteral("Capacity %1").arg(c + 1));
            if (!made) {
                printFailure(writer.lastError());
                return 2;
            }
            conversationIds.append(*made);
            ++measuredEvents;
            for (qint64 u = 1; u < users; ++u) {
                QElapsedTimer timer;
                timer.start();
                if (!writer.addParticipant(*made,
                        Actor{QStringLiteral("user-%1@capacity.invalid").arg(u)}, Role::Participant)) {
                    printFailure(writer.lastError());
                    return 2;
                }
                participantSamples.append(timer.nsecsElapsed() / 1000);
                ++participantCount;
                ++measuredEvents;
            }
            for (qint64 e = 0; e < eventsPerConversation; ++e) {
                const QString body = QStringLiteral("event %1 ").arg(e)
                    + QString(bodyBytes, QLatin1Char('x'));
                QElapsedTimer timer;
                timer.start();
                const auto block = writer.appendToRoot(*made, body);
                appendSamples.append(timer.nsecsElapsed() / 1000);
                if (!block) {
                    printFailure(writer.lastError());
                    return 2;
                }
                if (e == 0 && c == 0)
                    firstBlocks.append(*block);
                ++measuredEvents;
            }
        }

        for (qint64 i = 0; i < attachmentCount; ++i) {
            const QByteArray bytes = attachmentBytes(attachmentSize, static_cast<int>(i));
            const auto reference = AttachmentReference::fromBytes(
                QStringLiteral("application/octet-stream"),
                QStringLiteral("payload-%1.bin").arg(i), bytes);
            if (!reference || blobs.stage(*reference, bytes)) {
                printFailure(QStringLiteral("could not stage synthetic attachment bytes"));
                return 2;
            }
            TypedNode node;
            node.kind = TypedNodeKind::Attachment;
            node.attachment = *reference;
            const BlockBody body = BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {node});
            QElapsedTimer timer;
            timer.start();
            const auto block = writer.appendTypedToRoot(conversationIds.at(i % conversationIds.size()),
                body.canonicalBody(), BodyFormat::waveBlocksJson());
            attachmentSamples.append(timer.nsecsElapsed() / 1000);
            if (!block) {
                printFailure(writer.lastError());
                return 2;
            }
            attachmentBytesTotal += bytes.size();
            ++measuredEvents;
        }
        qint64 observedEvents = 0;
        for (const ConversationId &conversation : conversationIds)
            observedEvents += store.committedSeq(conversation).value;
        if (observedEvents != measuredEvents) {
            printFailure(QStringLiteral("synthetic seed event count did not match canonical history"));
            return 2;
        }
        startupMs = startupTimer.elapsed();
    }

    QElapsedTimer reopenTimer;
    EventStore store(QDir(directory).filePath(QStringLiteral("wave.db")));
    LocalStore local(directory);
    AttachmentBlobStore blobs(QDir(directory).filePath(QStringLiteral("attachments")));
    reopenTimer.start();
    if (const auto failure = openStores(store, local, blobs)) {
        printFailure(failure->reason);
        return 2;
    }
    const qint64 warmReopenMs = reopenTimer.elapsed();
    LogCache cache(store);
    LocalTransport transport(store, &cache);
    transport.setActor(owner);
    transport.setAttachmentBlobStore(&blobs);
    StoreConversationSource source(store, &cache, &transport, local);
    source.setActor(owner);
    ConversationWriter writer(&transport);
    writer.setActor(owner);

    QElapsedTimer pageTimer;
    qint64 pageCount = 0;
    qint64 pageEvents = 0;
    pageTimer.start();
    for (const ConversationId &conversation : conversationIds) {
        Seq cursor = NoSeq;
        while (true) {
            const QList<Event> events = store.eventsAfterPage(conversation, cursor, 8);
            if (events.isEmpty())
                break;
            cursor = events.last().seq;
            pageEvents += events.size();
            ++pageCount;
            if (events.size() < 8)
                break;
        }
    }
    const qint64 pageReadMs = pageTimer.elapsed();

    QElapsedTimer viewTimer;
    viewTimer.start();
    const std::optional<ConversationView> measuredView = source.conversation(conversationIds.first());
    const qint64 sourceViewMs = viewTimer.elapsed();
    if (!measuredView) {
        printFailure(source.lastError());
        return 2;
    }
    qint64 renderedBlockCount = 0;
    for (const ThreadSummary &thread : measuredView->threads)
        renderedBlockCount += thread.blocks.size();

    QElapsedTimer renderTimer;
    MainWindow window(&source, &writer);
    window.resize(1280, 900);
    window.show();
    app.processEvents();
    renderTimer.start();
    window.openConversationIn(conversationIds.first());
    app.processEvents();
    const qint64 renderMs = renderTimer.elapsed();

    QJsonArray typingSamples;
    if (!firstBlocks.isEmpty()) {
        window.conversationPane()->beginEditing(firstBlocks.first());
        app.processEvents();
        const QList<QPlainTextEdit *> editors = window.findChildren<QPlainTextEdit *>();
        if (!editors.isEmpty()) {
            QPlainTextEdit *editor = editors.first();
            for (int i = 0; i < 64; ++i) {
                QElapsedTimer timer;
                timer.start();
                QKeyEvent press(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
                QCoreApplication::sendEvent(editor, &press);
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
                QCoreApplication::sendEvent(editor, &release);
                typingSamples.append(timer.nsecsElapsed() / 1000);
            }
            window.conversationPane()->cancelEdit(firstBlocks.first());
        }
    }

    QJsonArray typing;
    QList<qint64> typed;
    for (const QJsonValue &value : typingSamples)
        typed.append(value.toInteger());
    typing.append(distribution(typed));

    QJsonObject result{
        {QStringLiteral("mode"), QStringLiteral("local-store-and-shell; no network" )},
        {QStringLiteral("os"), QSysInfo::prettyProductName()},
        {QStringLiteral("kernel"), QSysInfo::kernelVersion()},
        {QStringLiteral("architecture"), QSysInfo::currentCpuArchitecture()},
        {QStringLiteral("build_id"), QStringLiteral(WAVE_T1105_BUILD_ID)},
        {QStringLiteral("build_type"), QStringLiteral(WAVE_T1105_BUILD_TYPE)},
        {QStringLiteral("compiler"), QStringLiteral(WAVE_T1105_COMPILER)},
        {QStringLiteral("cpu_model"), cpuModel()},
        {QStringLiteral("total_memory_kib"), totalMemoryKiB()},
        {QStringLiteral("filesystem_total_bytes"), storage.bytesTotal()},
        {QStringLiteral("filesystem_available_bytes_before_run"), storage.bytesAvailable()},
        {QStringLiteral("qt"), QString::fromLatin1(qVersion())},
        {QStringLiteral("dataset"), QJsonObject{
            {QStringLiteral("conversations"), conversations},
            {QStringLiteral("participants_per_conversation"), users},
            {QStringLiteral("participant_add_events"), participantCount},
            {QStringLiteral("plain_text_events_per_conversation"), eventsPerConversation},
            {QStringLiteral("body_bytes_requested"), bodyBytes},
            {QStringLiteral("typed_attachments"), attachmentCount},
            {QStringLiteral("attachment_bytes_each"), attachmentSize},
            {QStringLiteral("attachment_bytes_total"), attachmentBytesTotal},
            {QStringLiteral("canonical_event_count"), measuredEvents},
            {QStringLiteral("history_page_size"), 8}}},
        {QStringLiteral("timings"), QJsonObject{
            {QStringLiteral("seed_total_ms"), startupMs},
            {QStringLiteral("warm_process_reopen_and_projection_rebuild_ms"), warmReopenMs},
            {QStringLiteral("accepted_append_us"), distribution(appendSamples)},
            {QStringLiteral("participant_add_us"), distribution(participantSamples)},
            {QStringLiteral("attachment_block_us"), distribution(attachmentSamples)},
            {QStringLiteral("indexed_history_pages_ms"), pageReadMs},
            {QStringLiteral("indexed_history_page_count"), pageCount},
            {QStringLiteral("indexed_history_events_read"), pageEvents},
            {QStringLiteral("source_view_materialization_ms"), sourceViewMs},
            {QStringLiteral("source_view_block_count"), renderedBlockCount},
            {QStringLiteral("window_open_render_ms"), renderMs},
            {QStringLiteral("widget_key_insert_us"), typed.first()}}},
        {QStringLiteral("disk_bytes_after_seed"), treeBytes(directory)},
        {QStringLiteral("peak_rss_kib"), peakRssKiB()},
        {QStringLiteral("data_directory"), parser.isSet(QStringLiteral("data-dir"))
             ? directory : QStringLiteral("temporary; removed at exit")},
        {QStringLiteral("generated_utc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("interpretation"), QStringLiteral(
            "Local synchronous transport timings are not provider/WSS latency. "
            "No second-client catch-up or acceptance threshold is measured by this probe.")}
    };
    QTextStream(stdout) << QJsonDocument(result).toJson(QJsonDocument::Indented);
    if (!parser.isSet(QStringLiteral("data-dir")))
        temporary.remove();
    return 0;
}
