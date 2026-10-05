// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationProjection.h"
#include "wave/Event.h"
#include "wave/Operation.h"

#include <QList>

#include <variant>

namespace Wave
{

/// §4's invertibility verdicts, as a type.
///
/// §11 puts the number in the checklist: "inverse(op) is computable for 7 of the 8
/// operations; `conversation.create` is terminal and is discarded, not reversed."
/// `Terminal` is that seventh-versus-eighth distinction, and the type keeps it
/// distinct from the other two on purpose:
///
///   * **`Applied`** — an inverse exists and nothing later touched the object it
///     would restore, so applying it returns the projection to its state before the
///     event. Seven of the eight.
///   * **`Conflict`** — a later event touched the same object. §11: the client marks
///     the object conflicted rather than corrupting it. **Not a failure**: the
///     inverse is still computable, it is just not safe to apply blindly.
///   * **`Terminal`** — no inverse exists. Exactly one operation, and "discarded"
///     not "failed" (§4.1).
///
/// A separate enumeration rather than a bool, because a caller that has to
/// distinguish three outcomes from one is a caller that will eventually collapse two.
enum class InverseResult : std::uint8_t {
    Applied,
    Conflict,
    Terminal,
};

/// §7.2 step 5 and §4.6's asymmetry, in one struct.
///
/// §4.6: "an inverse is computed by reading the projection as of `seq - 1`, which
/// every replica can reconstruct and every replica already has snapshots for."
/// So the inverse is **not carried in the operation** — halving the payload is worth
/// the difference — and it is not stored on the event either. It is computed, from
/// state, at the moment it is needed. Schema §2's `outgoing.inverse` column exists
/// to *inspect* the result at submit time, not to make it derivable from the log.
struct InversionOutcome
{
    InverseResult result = InverseResult::Terminal;

    /// Set when `result` is `Applied` or `Conflict`. A `Conflict` still carries the
    /// inverse it could not safely apply: §11 says report the conflict, not hide the
    /// computation, and a client that wants to show the user what happened needs it.
    Operation inverse;

    /// The event that was inverted. `NoSeq` for a terminal operation.
    Seq seq;

    /// The object the inversion is about: a conversation (a rename), a participant
    /// (a membership change) or a block. §11's "the same object" is about this, and
    /// `touchesSameObject` is the whole of that rule.
    std::variant<ConversationId, Actor, BlockId> object;

    friend bool operator==(const InversionOutcome &, const InversionOutcome &) = default;
};

/// §7.2 step 5: what reconciliation does with one submitted operation.
///
/// The distinction the spec cares about most is here, and it is a *type*
/// distinction rather than a comment. §7.3: "An authorisation failure is a refusal,
/// never a reversal, and the refusal response is a constant." A rollback is a
/// rendering operation on state the client already legitimately had; it is not an
/// authorisation mechanism and MUST NOT be used as one — applying-then-reversing a
/// membership change discloses that a conversation exists.
///
/// Reconciliation preserves provisional work on host failure, accepts committed
/// work, and never automatically applies an inverse reported as Conflict.
enum class Reconciliation : std::uint8_t {
    Accept,   // committed: reconcile provisional entries with host events
    Retry,    // host failed: preserve provisional work
    Rollback,
    Discard,
    Conflict, // preserve current state; ask for conflict resolution
};

/// Computes inverses against the log.
class Inverter
{
public:
    /// Pure inverse computation against the pre-event state. This overload
    /// cannot detect later changes; use the store overload for reconciliation.
    static InversionOutcome invert(const Event &event, const ProjectionState &before);

    /// Reconstructs the pre-event state and checks later changes to both the
    /// subject and any placement neighbour needed by the inverse.
    static InversionOutcome invert(const Event &event, const EventStore &store);

    /// §11's conflict test, stated once: did `later` touch the object `subject`
    /// is about? Deliberately literal and deliberately conservative — any later
    /// event about the same block, participant or conversation counts, even one that
    /// touched a different field of it. Reporting `Conflict` when the inverse would
    /// in fact have been safe costs the user a confirmation; reporting `Applied` when
    /// it would not has cost them content.
    static bool touchesSameObject(const InversionOutcome &subject, const Event &later);

    /// §7.3's discard-versus-rollback decision, from an outcome and the operation it
    /// answered. Never `Rollback` for a `Refusal`, and never `Rollback` for
    /// `conversation.create` — the two rules that make an authorisation failure a
    /// discard and a creation a discard, for reasons that have nothing to do with
    /// each other.
    static Reconciliation reconciliationFor(const OperationOutcome &outcome,
                                            const Operation &operation);

    /// Applied -> Rollback; Conflict -> Conflict (no automatic write);
    /// Terminal -> Discard.
    static Reconciliation reconciliationFor(const InversionOutcome &inversion);
};

} // namespace Wave
