// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Operation.h"

#include <QUuid>

namespace Wave
{

OperationType operationType(const Operation &operation)
{
    return std::visit(
        [](const auto &payload) -> OperationType
        {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, CreateConversation>)
            {
                return OperationType::CreateConversation;
            }
            else if constexpr (std::is_same_v<T, RenameConversation>)
            {
                return OperationType::RenameConversation;
            }
            else if constexpr (std::is_same_v<T, AddParticipant>)
            {
                return OperationType::AddParticipant;
            }
            else if constexpr (std::is_same_v<T, RemoveParticipant>)
            {
                return OperationType::RemoveParticipant;
            }
            else if constexpr (std::is_same_v<T, InsertBlock>)
            {
                return OperationType::InsertBlock;
            }
            else if constexpr (std::is_same_v<T, ReplaceBody>)
            {
                return OperationType::ReplaceBody;
            }
            else if constexpr (std::is_same_v<T, MoveBlock>)
            {
                return OperationType::MoveBlock;
            }
            else if constexpr (std::is_same_v<T, SetDeleted>)
            {
                return OperationType::SetDeleted;
            }
            else if constexpr (std::is_same_v<T, ApplyDelta>)
            {
                return OperationType::ApplyDelta;
            }
        },
        operation);
}

bool isInvertible(OperationType type)
{
    // Eight of nine. `conversation.create` is terminal: you cannot un-create a
    // shared object other people may already have seen, so an optimistic
    // application of it is discarded rather than reversed (§4.1, §11).
    return type != OperationType::CreateConversation;
}

OperationBatch OperationBatch::create(const ConversationId &conversation, const QList<Operation> &operations)
{
    // A fresh submission is distinct even across processes/devices. Persist this
    // id with outgoing work; a retry sends the same batch, never a new create().
    return OperationBatch{conversation, QUuid::createUuid().toString(QUuid::WithoutBraces), operations};
}

} // namespace Wave
