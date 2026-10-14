// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationSnapshotCodec.h"

#include <QBuffer>
#include <QDataStream>
#include <QCryptographicHash>

namespace Wave
{
namespace
{
constexpr quint16 kVersion = 2;
constexpr quint32 kMaxRows = 100'000;
constexpr qsizetype kMaxBytes = 16 * 1024 * 1024;
const QByteArray kMagic = QByteArrayLiteral("WVCS");

void configure(QDataStream &stream)
{
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setByteOrder(QDataStream::BigEndian);
}

void writeBlock(QDataStream &s, const BlockSummary &b)
{
    s << b.id.value << b.body << b.author.address << qint64(b.revision.value) << b.deleted
      << quint32(b.formattedRuns.size());
    for (const auto &run : b.formattedRuns)
        s << run.text << run.linkTarget << run.bold << run.italic;
    s << quint32(b.attachments.size());
    for (const AttachmentReference &attachment : b.attachments)
        s << attachment.digest() << attachment.mediaType() << attachment.size() << attachment.name();
    s << b.checklist.has_value();
    if (b.checklist) {
        s << b.checklist->label << quint32(b.checklist->items.size());
        for (const ChecklistItem &item : b.checklist->items)
            s << item.id << item.text << item.checked;
    }
    s << b.unsupportedBody << b.canonicalBody << quint32(b.subConversations.size());
    for (const SubConversationLink &link : b.subConversations)
        s << link.conversation.value << link.position.token();
}

bool readBlock(QDataStream &s, BlockSummary &b)
{
    QString id;
    QString author;
    qint64 revision = 0;
    quint32 count = 0;
    s >> id >> b.body >> author >> revision >> b.deleted >> count;
    if (s.status() != QDataStream::Ok || id.isEmpty() || author.isEmpty() || revision < 0
        || count > kMaxRows)
        return false;
    b.id = BlockId{id};
    b.author = Actor{author};
    b.revision = Revision{revision};
    b.formattedRuns.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        InlineFormatRun run;
        s >> run.text >> run.linkTarget >> run.bold >> run.italic;
        if (s.status() != QDataStream::Ok)
            return false;
        b.formattedRuns.append(std::move(run));
    }
    s >> count;
    if (s.status() != QDataStream::Ok || count > kMaxRows)
        return false;
    b.attachments.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        QString digest;
        QString mediaType;
        qint64 size = -1;
        QString name;
        s >> digest >> mediaType >> size >> name;
        const auto attachment = AttachmentReference::create(digest, mediaType, size, name);
        if (s.status() != QDataStream::Ok || !attachment)
            return false;
        b.attachments.append(*attachment);
    }
    bool hasChecklist = false;
    s >> hasChecklist;
    if (s.status() != QDataStream::Ok)
        return false;
    if (hasChecklist) {
        ChecklistData checklist;
        s >> checklist.label >> count;
        if (s.status() != QDataStream::Ok || checklist.label.isEmpty() || count == 0 || count > 200)
            return false;
        checklist.items.reserve(count);
        for (quint32 i = 0; i < count; ++i) {
            ChecklistItem item;
            s >> item.id >> item.text >> item.checked;
            if (s.status() != QDataStream::Ok || item.id.isEmpty() || item.text.isEmpty())
                return false;
            checklist.items.append(std::move(item));
        }
        b.checklist = std::move(checklist);
    }
    quint32 linkCount = 0;
    s >> b.unsupportedBody >> b.canonicalBody >> linkCount;
    if (s.status() != QDataStream::Ok || linkCount > kMaxRows)
        return false;
    b.subConversations.reserve(linkCount);
    for (quint32 i = 0; i < linkCount; ++i) {
        QString conversation;
        QByteArray position;
        s >> conversation >> position;
        if (s.status() != QDataStream::Ok || conversation.isEmpty())
            return false;
        b.subConversations.append(SubConversationLink{ConversationId{conversation},
                                                       Position::fromToken(position)});
    }
    return true;
}

void writeView(QDataStream &s, const ConversationView &v)
{
    s << v.id.value << v.title << v.creator.address << qint64(v.lastActivity.value)
      << qint64(v.headActivity.value) << v.archived << quint32(v.participants.size());
    for (const auto &participant : v.participants)
        s << participant;
    s << quint32(v.threads.size());
    for (const auto &thread : v.threads) {
        s << thread.id.value << thread.anchorBlock.has_value();
        if (thread.anchorBlock)
            s << thread.anchorBlock->value;
        s << thread.anchorPosition.token();
        if (const auto *offset = std::get_if<ResolvedOffset>(&thread.positionResolution))
            s << quint8(0) << qint64(offset->offset);
        else
            s << quint8(static_cast<quint8>(std::get<AnchorStatus>(thread.positionResolution))) << qint64(0);
        s << quint32(thread.blocks.size());
        for (const auto &block : thread.blocks)
            writeBlock(s, block);
    }
}

bool readView(QDataStream &s, ConversationView &v)
{
    QString id;
    QString creator;
    qint64 last = 0;
    qint64 head = 0;
    quint32 count = 0;
    s >> id >> v.title >> creator >> last >> head >> v.archived >> count;
    if (s.status() != QDataStream::Ok || id.isEmpty() || creator.isEmpty() || last < 0
        || head < last || count > kMaxRows)
        return false;
    v.id = ConversationId{id};
    v.creator = Actor{creator};
    v.lastActivity = Seq{last};
    v.headActivity = Seq{head};
    v.participants.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        QString participant;
        s >> participant;
        if (s.status() != QDataStream::Ok || participant.isEmpty())
            return false;
        v.participants.append(std::move(participant));
    }
    s >> count;
    if (s.status() != QDataStream::Ok || count > kMaxRows)
        return false;
    v.threads.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        ThreadSummary thread;
        QString threadId;
        bool hasAnchor = false;
        QString anchor;
        QByteArray position;
        quint8 tag = 0;
        qint64 offset = 0;
        quint32 blockCount = 0;
        s >> threadId >> hasAnchor;
        if (hasAnchor)
            s >> anchor;
        s >> position >> tag >> offset >> blockCount;
        if (s.status() != QDataStream::Ok || threadId.isEmpty() || (hasAnchor && anchor.isEmpty())
            || tag > static_cast<quint8>(AnchorStatus::Gone) || offset < 0 || blockCount > kMaxRows)
            return false;
        thread.id = ThreadId{threadId};
        if (hasAnchor)
            thread.anchorBlock = BlockId{anchor};
        thread.anchorPosition = Position::fromToken(position);
        if (tag == 0)
            thread.positionResolution = ResolvedOffset{static_cast<qsizetype>(offset)};
        else
            thread.positionResolution = static_cast<AnchorStatus>(tag);
        thread.blocks.reserve(blockCount);
        for (quint32 j = 0; j < blockCount; ++j) {
            BlockSummary block;
            if (!readBlock(s, block))
                return false;
            thread.blocks.append(std::move(block));
        }
        v.threads.append(std::move(thread));
    }
    return s.status() == QDataStream::Ok;
}
} // namespace

QByteArray encodeConversationSnapshot(const Actor &actor,
                                     const ConversationView &view,
                                     const QByteArray &historyHash)
{
    if (actor.isNull() || view.id.value.isEmpty() || historyHash.size() != 21)
        return {};
    QByteArray viewBytes;
    QDataStream viewStream(&viewBytes, QIODevice::WriteOnly);
    configure(viewStream);
    writeView(viewStream, view);
    if (viewStream.status() != QDataStream::Ok || viewBytes.size() > kMaxBytes)
        return {};
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    configure(stream);
    stream.writeRawData(kMagic.constData(), kMagic.size());
    stream << kVersion << actor.address << view.id.value << qint64(view.headActivity.value)
           << historyHash << viewBytes
           << QCryptographicHash::hash(viewBytes, QCryptographicHash::Sha256);
    if (stream.status() != QDataStream::Ok || bytes.size() > kMaxBytes)
        return {};
    return bytes;
}

bool decodeConversationSnapshot(const QByteArray &bytes,
                               const Actor &actor,
                               const ConversationId &conversation,
                               Seq frontier,
                               const QByteArray &historyHash,
                               ConversationView &view)
{
    if (bytes.isEmpty() || bytes.size() > kMaxBytes || historyHash.size() != 21)
        return false;
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly))
        return false;
    QDataStream stream(&buffer);
    configure(stream);
    char magic[4]{};
    if (stream.readRawData(magic, 4) != 4 || QByteArray(magic, 4) != kMagic)
        return false;
    quint16 version = 0;
    QString storedActor;
    QString storedConversation;
    qint64 storedSeq = -1;
    QByteArray storedHash;
    QByteArray viewBytes;
    QByteArray checksum;
    stream >> version >> storedActor >> storedConversation >> storedSeq >> storedHash >> viewBytes >> checksum;
    if (stream.status() != QDataStream::Ok || version != kVersion || storedActor != actor.address
        || storedConversation != conversation.value || storedSeq != frontier.value
        || storedHash != historyHash || viewBytes.isEmpty() || checksum.size() != 32
        || checksum != QCryptographicHash::hash(viewBytes, QCryptographicHash::Sha256)
        || !buffer.atEnd())
        return false;
    QBuffer viewBuffer;
    viewBuffer.setData(viewBytes);
    if (!viewBuffer.open(QIODevice::ReadOnly))
        return false;
    QDataStream viewStream(&viewBuffer);
    configure(viewStream);
    ConversationView decoded;
    if (!readView(viewStream, decoded) || !viewBuffer.atEnd() || decoded.id != conversation
        || decoded.headActivity != frontier || decoded.lastActivity != frontier)
        return false;
    view = std::move(decoded);
    return true;
}

} // namespace Wave
