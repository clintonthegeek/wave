// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Inverter.h"

#include "wave/Canonical.h"
#include "wave/EventStore.h"

#include <QList>

namespace Wave
{

namespace
{

/// §4.5.1: an insert's inverse is a tombstone, **not** an erasure. The block row
/// survives so that anything anchored to it keeps resolving, and undoing an insert
/// leaves a tombstone visible to anyone inspecting history — which is correct for a
/// log, and is the asymmetry §4.5 calls out.
Operation tombstone(const BlockId &block)
{
    return SetDeleted{block, true};
}

/// A compensating edit expects the post-original revision and restores the
/// previous body/format; revisions continue monotonically.
Operation restoreBody(const ReplaceBody &original, const BlockProjection &row)
{
    // §4.6, as corrected: `expected_revision` is the revision *the original
    // produced*, not the one before it. The inverse is a new operation applied on
    // top of the post-original state, so its precondition has to match that state
    // or it is rejected as stale. `row` comes from the projection as of
    // `event.seq - 1`, so the post-original revision is `row.revision + 1` — the
    // original bumped it by exactly one.
    //
    // An earlier version of the spec said "the revision before the original", and
    // following it faithfully produced an inverse that could never apply to a first
    // edit. The spec was wrong, not the arithmetic.
    return ReplaceBody{original.block, Revision{row.revision.value + 1}, row.body, row.bodyFormat};
}

/// §4.7: "Inverse carries the previous thread and position."
///
/// Restore visible placement using a surviving neighbour. Tombstones cannot be
/// named in a new placement intent. Prefer the live predecessor, otherwise the
/// live successor; if neither exists the block is alone in the visible thread.
std::optional<InsertIntent> previousIntent(const ProjectionState &before,
                                           const BlockProjection &row)
{
    const QList<BlockId> ordered = before.threadOrder(row.thread);
    const qsizetype at = ordered.indexOf(row.id);
    for (qsizetype i = at - 1; i >= 0; --i) {
        if (!before.block(ordered.at(i))->deleted) {
            return InsertIntent::after(ordered.at(i));
        }
    }
    for (qsizetype i = at + 1; i < ordered.size(); ++i) {
        if (!before.block(ordered.at(i))->deleted) {
            return InsertIntent::before(ordered.at(i));
        }
    }
    return std::nullopt;
}

/// Which of §5's three kinds of object an event is about. §11's conflict rule is
/// stated in terms of "the same object", so naming the three kinds once is what
/// keeps `invert` and `touchesSameObject` from drifting apart.
enum class ObjectKind { Conversation, Participant, Block };

std::variant<ConversationId, Actor, BlockId> objectOf(const Event &event)
{
    if (event.type() == OperationType::CreateConversation
        || event.type() == OperationType::RenameConversation) {
        return event.conversation;
    }
    return std::visit(
        [](const auto &payload) -> std::variant<ConversationId, Actor, BlockId> {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, AddParticipant> || std::is_same_v<T, RemoveParticipant>) {
                return payload.participant;
            } else if constexpr (std::is_same_v<T, InsertBlock> || std::is_same_v<T, ReplaceBody>
                                 || std::is_same_v<T, MoveBlock> || std::is_same_v<T, SetDeleted>) {
                return payload.block;
            } else if constexpr (std::is_same_v<T, ApplyDelta>) {
                return payload.block;
            } else {
                return Actor{};
            }
        },
        event.operation);
}

ObjectKind kindOf(const std::variant<ConversationId, Actor, BlockId> &object)
{
    return std::visit(
        [](const auto &held) {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, ConversationId>) {
                return ObjectKind::Conversation;
            } else if constexpr (std::is_same_v<T, Actor>) {
                return ObjectKind::Participant;
            } else {
                return ObjectKind::Block;
            }
        },
        object);
}

/// `std::variant`'s own comparison would need every alternative to be comparable
/// with every other, and a `BlockId` is not comparable with an `Actor`. Three lines
/// of dispatch instead of a trait, and the kind check makes the mismatch explicit.
bool sameObject(const std::variant<ConversationId, Actor, BlockId> &a,
                const std::variant<ConversationId, Actor, BlockId> &b)
{
    if (kindOf(a) != kindOf(b)) {
        return false;
    }
    if (std::holds_alternative<ConversationId>(a)) {
        return std::get<ConversationId>(a) == std::get<ConversationId>(b);
    }
    if (std::holds_alternative<Actor>(a)) {
        return std::get<Actor>(a) == std::get<Actor>(b);
    }
    return std::get<BlockId>(a) == std::get<BlockId>(b);
}

} // namespace

// ---------------------------------------------------------------------------
// Inversion
// ---------------------------------------------------------------------------

InversionOutcome Inverter::invert(const Event &event, const ProjectionState &before)
{
    InversionOutcome outcome;
    outcome.seq = event.seq;
    outcome.object = objectOf(event);

    // §4.1 and §11: `conversation.create` is the one operation with no inverse. It is
    // terminal, and terminal means *discarded* — the client removes the conversation
    // from its list without appending anything. That is not a failure, and reporting
    // it as one would tell the client to retry something that can never succeed.
    if (event.type() == OperationType::CreateConversation) {
        outcome.result = InverseResult::Terminal;
        return outcome;
    }

    outcome.result = InverseResult::Applied;

    std::visit(
        [&outcome, &before](const auto &payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, RenameConversation>) {
                // §4.2: the previous title, which only the projection knows.
                outcome.inverse = RenameConversation{before.title};
            } else if constexpr (std::is_same_v<T, AddParticipant>) {
                // A grant may update an existing role. Restore it when present;
                // only a genuinely new membership is inverted by a removal.
                const auto *previous = before.participant(payload.participant);
                outcome.inverse = previous && previous->isMember()
                    ? Operation{AddParticipant{payload.participant, previous->role}}
                    : Operation{RemoveParticipant{payload.participant}};
            } else if constexpr (std::is_same_v<T, RemoveParticipant>) {
                // §4.4: `add_participant` with the participant's previous role, which
                // the row still carries after the removal.
                const auto *row = before.participant(payload.participant);
                const Role role = row != nullptr ? row->role : Role::Participant;
                outcome.inverse = AddParticipant{payload.participant, role};
            } else if constexpr (std::is_same_v<T, InsertBlock>) {
                outcome.inverse = tombstone(payload.block);
            } else if constexpr (std::is_same_v<T, ReplaceBody>) {
                const auto *row = before.block(payload.block);
                // A block that was not there before cannot have a previous body, so
                // the honest answer is that the inversion does not apply. Reporting
                // `Conflict` rather than throwing is the §11 direction: the client
                // marks it conflicted.
                outcome.result = row != nullptr ? InverseResult::Applied : InverseResult::Conflict;
                outcome.inverse = restoreBody(payload, row != nullptr ? *row : BlockProjection{});
            } else if constexpr (std::is_same_v<T, MoveBlock>) {
                const auto *row = before.block(payload.block);
                if (row == nullptr) {
                    outcome.result = InverseResult::Conflict;
                    outcome.inverse =
                        MoveBlock{payload.block, std::nullopt, std::nullopt, std::nullopt};
                    return;
                }
                outcome.inverse = MoveBlock{payload.block,
                                            std::optional<ThreadId>{row->thread},
                                            std::nullopt,
                                            previousIntent(before, *row)};
            } else if constexpr (std::is_same_v<T, SetDeleted>) {
                // A repeated setter may be a no-op: restore the actual prior value.
                const auto *previous = before.block(payload.block);
                if (!previous) {
                    outcome.result = InverseResult::Conflict;
                }
                outcome.inverse = SetDeleted{payload.block, previous ? previous->deleted : payload.deleted};
            } else if constexpr (std::is_same_v<T, ApplyDelta>) {
                if (!payload.format) {
                    outcome.result = InverseResult::Conflict;
                    return;
                }
                FormatMutation inverse = *payload.format;
                inverse.action = FormatMutationAction::SetDeleted;
                inverse.deleted = payload.format->action == FormatMutationAction::Create
                    ? true : !payload.format->deleted;
                inverse.startBoundary.clear();
                inverse.endBoundary.clear();
                inverse.target.clear();
                outcome.inverse = ApplyDelta{payload.block, payload.documentEpoch, {}, std::nullopt, inverse};
            }
        },
        event.operation);

    return outcome;
}

InversionOutcome Inverter::invert(const Event &event, const EventStore &store)
{
    // §4.6: the projection as of `seq - 1`. Replaying to get it is honest and, at
    // stage 1, cheap; T-501's snapshot cache is the reason to be clever later, and it
    // replaces this one line without changing anything above it.
    const ProjectionState before =
        ConversationProjection::replayTo(store, event.conversation, Seq{event.seq.value - 1});
    InversionOutcome outcome = invert(event, before);

    // §11: "Inversion of an operation restores state only if no later event touched
    // the same object; otherwise it reports Conflict." Checking that here rather than
    // leaving it to the caller is the difference between a rule and a suggestion —
    // the pure overload below has no later events to look at, so a caller who used it
    // would silently get `Applied` for an inversion that would discard somebody
    // else's edit.
    if (outcome.result == InverseResult::Applied) {
        for (const Event &later : store.eventsAfter(event.conversation, event.seq)) {
            bool placementChanged = false;
            if (const auto *move = std::get_if<MoveBlock>(&outcome.inverse)) {
                if (move->positionIntent && move->positionIntent->namesNeighbour()) {
                    const auto target = objectOf(later);
                    placementChanged = std::holds_alternative<BlockId>(target)
                        && std::get<BlockId>(target) == move->positionIntent->neighbour();
                }
            }
            if (touchesSameObject(outcome, later) || placementChanged) {
                outcome.result = InverseResult::Conflict;
                break;
            }
        }
    }
    return outcome;
}

// ---------------------------------------------------------------------------
// §11's conflict test
// ---------------------------------------------------------------------------

bool Inverter::touchesSameObject(const InversionOutcome &subject, const Event &later)
{
    // §11, read literally and applied conservatively. "Touched the same object" is
    // not "changed the same field": a rename after the rename you are undoing, a
    // `block.move` after the `block.insert` you are undoing, a `set_deleted` after
    // the `replace_body` — each of those counts. Reporting `Conflict` when the
    // inverse would in fact have been safe costs somebody one confirmation;
    // reporting `Applied` when it would not costs them content.
    //
    // A `conversation.create` and a `conversation.rename` both name the
    // conversation, which is right: §5 makes a conversation's identity immutable, so
    // the only thing a later event about it can be is a change of title.
    return sameObject(subject.object, objectOf(later));
}

// ---------------------------------------------------------------------------
// §7.2 step 5, §7.3
// ---------------------------------------------------------------------------

Reconciliation Inverter::reconciliationFor(const OperationOutcome &outcome,
                                            const Operation &operation)
{
    if (std::holds_alternative<Applied>(outcome)) {
        return Reconciliation::Accept;
    }
    if (std::holds_alternative<Failed>(outcome)) {
        return Reconciliation::Retry;
    }
    if (std::holds_alternative<Refusal>(outcome) || !isInvertible(operationType(operation))) {
        return Reconciliation::Discard;
    }
    return Reconciliation::Rollback;
}

Reconciliation Inverter::reconciliationFor(const InversionOutcome &inversion)
{
    switch (inversion.result) {
    case InverseResult::Applied: return Reconciliation::Rollback;
    case InverseResult::Conflict: return Reconciliation::Conflict;
    case InverseResult::Terminal: return Reconciliation::Discard;
    }
    return Reconciliation::Conflict;
}

} // namespace Wave
