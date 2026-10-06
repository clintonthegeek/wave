// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QString>

#include <optional>

#include <cstdint>
#include <variant>

/// A transport's answer to a batch, per §7.3.
///
/// This header is the load-bearing part of the transport seam. §7.3 says an
/// authorisation failure is a refusal, never a reversal, and that **a refusal
/// response MUST NOT include any state about the target conversation** — not its
/// existence, not its title, not its participant count, not whether the named
/// block exists. The conformance checklist restates it as the testable
/// property: *a refused response is byte-identical regardless of the reason*.
///
/// A comment is not a control. So `Refusal` has no public constructor, no
/// detail field, no message and no reason code with a payload: there is exactly
/// one refusal value in the process, and every refusal produces it. A transport
/// that wanted to leak a conversation's existence through an error string could
/// not express that here without changing this header — which is a reviewable,
/// breaking change rather than a smuggled string.
namespace Wave
{

/// The only refusal there is. Not a status code with a message attached: a
/// constant.
class Refusal
{
public:
    /// A closed enumeration that carries no information. One member, because
    /// one member is the only way to guarantee byte-identical refusals. Adding a
    /// second is a protocol amendment, not a code change.
    enum class Code : std::uint8_t {
        Denied = 0,
    };

    /// The single refusal value. Every implementation returns this same object.
    static const Refusal &instance();

    Code code() const { return Code::Denied; }

    /// The one fixed string. The detail — who asked, for what, against which
    /// conversation — goes to the host's logs and to nobody else (§7.3).
    QString reason() const;

    /// Two refusals are equal because there is only one.
    friend bool operator==(const Refusal &, const Refusal &) noexcept { return true; }

private:
    Refusal() = default;
};

/// The host assigned the operation a real sequence number and it is now in the
/// log. §7.2 step 3.
struct Applied
{
    Seq seq;

    friend bool operator==(const Applied &, const Applied &) = default;
};

/// Well-formed, authorised, and in conflict: a stale `expected_revision`, a
/// `block_id` that already exists, a named block in a position intent that is
/// gone. The client rolls back, shows the conflict, offers a reload (§7.3).
///
/// A detail string is permitted here precisely because a rejection implies the
/// actor was already entitled to the conversation's content. That is the whole
/// difference between this and `Refusal`.
struct Rejected
{
    enum class Reason : std::uint8_t {
        ConversationExists,   // §4.1 precondition
        BlockAlreadyExists,   // §4.0 precondition, `insert` only
        BlockMissing,         // §4.6, §4.7, §4.8 precondition
        BlockDeleted,         // §4.6, §4.7 precondition, and §4.5's new-anchor rule
        ThreadMissing,        // §4.5 precondition, `parent_thread_id` given
        NamedBlockMissing,    // §4.5.2, the neighbour a position intent names
        StaleRevision,        // §4.6, `expected_revision` no longer current
        MalformedIdentifier,  // §7.1, an identifier that is not the §1.1 shape
        MalformedPayload,     // §4.0, an unknown or missing field, or a bad one-of
        AmbiguousTarget,      // §4.5, not exactly one of parent_thread_id/anchor_block_id
        UnregisteredFormat,   // §4.5.3, a `body_format` outside the closed registry
        DuplicateEvent,       // §7.1, `event_by_id` already holds these exact bytes
        BatchAborted,         // sibling failed validation; nothing committed
        NotAMember,           // §4.4, removing somebody who is not a current member
    };

    Reason reason = Reason::StaleRevision;
    /// For the actor's own UI and the host's logs. A rejection implies
    /// authorisation, so nothing here can disclose something the actor was not
    /// already entitled to.
    QString detail;

    friend bool operator==(const Rejected &, const Rejected &) = default;
};

/// The host erred and a retry is meaningful. The client keeps its provisional
/// application and retries (§7.3). This is the one outcome with no risk either
/// way, which is why it is the only free-form string in the file.
struct Failed
{
    QString reason;
    bool retryMeaningful = true;

    friend bool operator==(const Failed &, const Failed &) = default;
};

/// Exactly one of these per submitted operation, in submission order (§7.2
/// step 4). A `std::variant` rather than an enum plus a struct, so that
/// constructing a `Refused` branch with a reason string does not compile.
using OperationOutcome = std::variant<Applied, Rejected, Refusal, Failed>;

/// Every alternative is comparable, so a whole batch of outcomes is comparable
/// too. Comparing two refusals being trivially true is the point of §7.3, not an
/// accident of the type: there is nothing else for them to be.

QString rejectionReasonId(Rejected::Reason reason);

/// The inverse, for a peer that sends a reason. Nothing for an id this build does not know —
/// see the implementation for why that is not an error to swallow.
std::optional<Rejected::Reason> rejectionReasonFromId(const QString &id, Rejected::Reason *out = nullptr);

} // namespace Wave
