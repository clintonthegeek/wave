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
/// So there are two things a client can do, and they are not the same thing:
///
///   * `Rollback` — a rejection. The actor was entitled, the projection is wrong,
///     and applying the stored inverse is the correct rendering repair.
///   * `Discard` — a refusal, or a terminal operation. The optimistic application is
///     removed. There is no inverse to apply and, for a refusal, applying anything
///     would be the reversal the spec forbids.
enum class Reconciliation : std::uint8_t {
    Rollback,
    Discard,
};

/// Computes inverses against the log.
class Inverter
{
public:
    /// The inverse of `event`, computed against the projection as of `event.seq - 1`,
    /// **and** reported as `Conflict` if any later event touched the same object
    /// (§11). This is the overload callers want: it is the only one that can honour
    /// the conflict rule, and a caller that used the pure overload would silently get
    /// `Applied` for an inversion that discards somebody else's edit.
    ///
    /// The pure overload below computes only the operation; it cannot see later
    /// events, so its result is `Applied` whenever the operation itself is invertible.
    /// Use this one unless you are testing the arithmetic.
    ///
    /// §4.6 says where the inverse comes from and this is that place: the state
    /// *before* the event, which the caller got by replaying. Passing it in rather
    /// than reading it here is what lets a test construct the situation §11 describes
    /// — an inverse, and a later event touching the same object — without a database.
    static InversionOutcome invert(const Event &event, const ProjectionState &before);

    /// The inverse of `event`, with the state before it reconstructed from `store`.
    ///
    /// Convenience over `replayTo`, and the shape a client actually has at
    /// reconcile time. A batch's inverses are computed from *one* replay to the
    /// batch's first `seq - 1` and then folded forward, rather than by replaying the
    /// log once per operation.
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

    /// The same decision for an inversion: a `Conflict` is still rolled back if the
    /// inverse is safe to apply, and is marked conflicted if not. `Terminal` is a
    /// discard.
    static Reconciliation reconciliationFor(const InversionOutcome &inversion);
};

} // namespace Wave
