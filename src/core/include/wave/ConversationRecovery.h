// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Operation.h"
#include "wave/Refusal.h"

#include <QList>
#include <QObject>
#include <QString>

#include <variant>

namespace Wave
{

/// Why this local batch is present in the user's recovery view.
enum class RecoveryItemState : std::uint8_t {
    ActionRequired,       ///< Terminal rejection/refusal, or first item after discard.
    WaitingOnPredecessor, ///< Later immutable work retained behind an unresolved item.
    ReplacementPending,   ///< Explicit replacement saved locally and awaiting host receipt.
};

/// A typed projection of locally retained user work. It is not conversation
/// history and must never be folded into the accepted view, unread count or log.
struct ConversationRecoveryItem
{
    Actor actor;
    OperationBatch batch;
    QList<OperationOutcome> outcomes;
    RecoveryItemState state = RecoveryItemState::ActionRequired;
    QString blockingBatchId;
};

using ConversationRecoveryItems = std::variant<QList<ConversationRecoveryItem>, Failed>;

/// Actor-scoped read capability for rejected local work. Implementations may
/// project immutable batches from a local queue, but the shell receives only
/// protocol vocabulary and never storage rows or SQL details (ADR 0027).
class ConversationRecovery : public QObject
{
    Q_OBJECT

public:
    explicit ConversationRecovery(QObject *parent = nullptr);
    ~ConversationRecovery() override;

    virtual ConversationRecoveryItems items(const Actor &actor) const = 0;
    virtual QString describe() const = 0;

Q_SIGNALS:
    void recoveryItemsChanged();
};

} // namespace Wave
