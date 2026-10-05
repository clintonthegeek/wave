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

/// §4.6: the inverse carries the previous body, the previous format, and
/// `expected_revision` set to the revision *before* the original. The original
/// expected `r`; the block is now at `r + 1`; restoring the text therefore has to
/// claim `r - 1`.
///
/// That last field is the whole argument of §4.6. Wave's `deleteCharacters`
/// operation *carried* the deleted characters, so its inverse was derivable from the
/// operation alone; we do not need that, and halving the payload is worth the
/// difference. It is also why the inverse cannot be a property of the event and has
/// to be computed against state.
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
/// The previous *thread* is a fact in the projection. The previous *position* is not:
/// an event records intent and the projection records the resolved key (§1.2a), so
/// the intent that was in force is not written down anywhere. The honest
/// reconstruction is the neighbour the block currently sits immediately before —
/// "after that block" is equivalent to "before the one that follows it", and unlike a
/// resolved key it stays true if the neighbour moves. A block alone in its thread has
/// no neighbour, which is exactly what a null intent means (CE-1 rule 6a).
std::optional<InsertIntent> previousIntent(const ProjectionState &before,
                                           const BlockProjection &row)
{
    const QList<BlockId> ordered = before.threadOrder(row.thread);
    const qsizetype at = ordered.indexOf(row.id);
    if (at <= 0) {
        return std::nullopt;
    }
    return InsertIntent::before(ordered.at(at - 1));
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
                // §4.3: "the inverse is `conversation.remove_participant`". §4.3 also
                // insists the removal "MUST NOT be treated as a rollback of a grant
                // for authorisation purposes", and what keeps that true here is
                // producing a genuine `RemoveParticipant` operation rather than an
                // undo flag: what gets appended is a membership change with its own
                // authorisation check, not a rendering repair wearing its clothes.
                outcome.inverse = RemoveParticipant{payload.participant};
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
                // §4.8: trivially itself with the flag negated, which is the entire
                // reason it is a setter and not a `delete` (§3.2).
                outcome.inverse = SetDeleted{payload.block, !payload.deleted};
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
            if (touchesSameObject(outcome, later)) {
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
    if (std::holds_alternative<Refusal>(outcome)) {
        // §7.3: "An authorisation failure is a refusal, never a reversal." No inverse
        // is computed, nothing is rolled back, and nothing about the target reaches
        // the client — including whether there was a target.
        return Reconciliation::Discard;
    }
    if (!isInvertible(operationType(operation))) {
        // §4.1: terminal. Discarded, not reversed — and for a completely different
        // reason than a refusal, which is why the type does not merge them.
        return Reconciliation::Discard;
    }
    // §7.3's `Failed` is deliberately *not* here. A host error is not a verdict on
    // the operation, and §7.2 step 3's own instruction is to keep the provisional
    // application and retry; rolling back would lose an edit because a socket was
    // busy. The inverse is already computed by then, so applying it if the client
    // gives up is correct — but that is the client's decision, not this one's.
    return Reconciliation::Rollback;
}

Reconciliation Inverter::reconciliationFor(const InversionOutcome &inversion)
{
    // A conflict is still a rollback *with a mark on it*: apply the computed inverse
    // and flag the object as conflicted, which is what §11 asks for ("reports
    // Conflict and the client marks the object conflicted rather than corrupting
    // it"). Terminal has nothing to apply.
    return inversion.result == InverseResult::Terminal ? Reconciliation::Discard
                                                       : Reconciliation::Rollback;
}

} // namespace Wave
