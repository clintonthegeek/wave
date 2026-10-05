// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Operation.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>

namespace Wave
{

OperationType operationType(const Operation &operation)
{
    return std::visit(
        [](const auto &payload) -> OperationType {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, CreateConversation>) {
                return OperationType::CreateConversation;
            } else if constexpr (std::is_same_v<T, RenameConversation>) {
                return OperationType::RenameConversation;
            } else if constexpr (std::is_same_v<T, AddParticipant>) {
                return OperationType::AddParticipant;
            } else if constexpr (std::is_same_v<T, RemoveParticipant>) {
                return OperationType::RemoveParticipant;
            } else if constexpr (std::is_same_v<T, InsertBlock>) {
                return OperationType::InsertBlock;
            } else if constexpr (std::is_same_v<T, ReplaceBody>) {
                return OperationType::ReplaceBody;
            } else if constexpr (std::is_same_v<T, MoveBlock>) {
                return OperationType::MoveBlock;
            } else if constexpr (std::is_same_v<T, SetDeleted>) {
                return OperationType::SetDeleted;
            }
        },
        operation);
}

bool isInvertible(OperationType type)
{
    // Seven of eight. `conversation.create` is terminal: you cannot un-create a
    // shared object other people may already have seen, so an optimistic
    // application of it is discarded rather than reversed (§4.1, §11).
    return type != OperationType::CreateConversation;
}

namespace
{

/// Provisional canonical rendering, used only to derive a `batch_id` (§7.1).
///
/// It is provisional on purpose: T-002 owns the frozen form and nothing has
/// ever persisted a batch id, so there is nothing to be compatible with yet. The
/// only properties it has to have right today are determinism within a process
/// and across processes (hence no pointers, no addresses, no hash iteration
/// order), so that a batch retried from a restored backup hashes the same.
void writeCanonical(QDataStream &out, const Operation &operation)
{
    std::visit(
        [&out, &operation](const auto &payload) {
            using T = std::decay_t<decltype(payload)>;
            out << quint8(operationType(operation));
            if constexpr (std::is_same_v<T, CreateConversation>) {
                out << payload.conversation.value << payload.host.domain << payload.title;
                out << bool(payload.anchor.has_value());
                if (payload.anchor) {
                    out << payload.anchor->conversation.value << payload.anchor->anchor.block.value
                        << QByteArray(payload.anchor->anchor.position.token());
                }
            } else if constexpr (std::is_same_v<T, RenameConversation>) {
                out << payload.title;
            } else if constexpr (std::is_same_v<T, AddParticipant>) {
                out << payload.participant.address << quint8(payload.role);
            } else if constexpr (std::is_same_v<T, RemoveParticipant>) {
                out << payload.participant.address;
            } else if constexpr (std::is_same_v<T, InsertBlock> || std::is_same_v<T, MoveBlock>) {
                out << payload.block.value;
                out << bool(payload.parentThread.has_value());
                if (payload.parentThread) {
                    out << payload.parentThread->value;
                }
                out << bool(payload.anchorBlock.has_value());
                if (payload.anchorBlock) {
                    out << payload.anchorBlock->value;
                }
                out << bool(payload.positionIntent.has_value());
                if (payload.positionIntent) {
                    out << quint8(payload.positionIntent->kind()) << payload.positionIntent->neighbour().value;
                }
                if constexpr (std::is_same_v<T, InsertBlock>) {
                    out << payload.body << payload.bodyFormat.id() << quint8(payload.attrs.kind);
                    out << bool(payload.attrs.level.has_value());
                    if (payload.attrs.level) {
                        out << qint64(*payload.attrs.level);
                    }
                    out << payload.attrs.marker << payload.attrs.lang;
                }
            } else if constexpr (std::is_same_v<T, ReplaceBody>) {
                out << payload.block.value << qint64(payload.expectedRevision.value) << payload.body
                    << payload.bodyFormat.id();
            } else if constexpr (std::is_same_v<T, SetDeleted>) {
                out << payload.block.value << payload.deleted;
            }
        },
        operation);
}

QByteArray canonicalBatchBytes(const ConversationId &conversation, const QList<Operation> &operations)
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    // Pinned so that a future Qt cannot change the serialisation underneath a
    // batch id that is already on disk.
    out.setVersion(QDataStream::Qt_6_0);
    out.setByteOrder(QDataStream::BigEndian);
    out << conversation.value << quint32(operations.size());
    for (const auto &operation : operations) {
        writeCanonical(out, operation);
    }
    return bytes;
}

} // namespace

OperationBatch OperationBatch::create(const ConversationId &conversation, const QList<Operation> &operations)
{
    // Per-process submission counter. Monotonic and never reused within a process,
    // which is all §7.1 asks: a retry reuses the *batch object's* id, and two
    // separate submissions of identical bytes must not collide.
    //
    // This is not a workaround for a weak hash. It is the correct semantics: a
    // batch id names a submission, and content alone cannot do that, because the
    // same operations are legitimately sent twice with different intent.
    static quint64 submissionCounter = 0;
    const quint64 submission = ++submissionCounter;

    OperationBatch batch;
    batch.conversation = conversation;
    batch.operations = operations;

    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(submission));
    hash.addData(canonicalBatchBytes(conversation, operations));
    batch.batchId = QString::fromLatin1(hash.result().toHex());

    return batch;
}

} // namespace Wave
