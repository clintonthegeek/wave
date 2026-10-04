// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Operation.h"
#include "wave/Types.h"

/// The event envelope of §2, as a value.
///
/// An event is the unit of atomicity — never an operation. Wave's reply
/// creation mutated two documents with the spec silent on atomicity, leaving
/// both halves valid when orphaned; one envelope carrying one operation cannot
/// be half-applied.
///
/// This is a plain value type and it is not the event log. Nothing here opens a
/// file, assigns a sequence number, or decides what is durable: that is T-006,
/// and the log is canonical. Deriving `eventId`, `historyHash` and `prevHash` is
/// T-006's canonicalisation, not this header's business — which is why the
/// fields exist but nothing in wavecore fills them in.
namespace Wave
{

struct Event
{
    /// `sha256(canonical(event))` truncated to 128 bits. A content hash (§1.1),
    /// so a resend is recognisable as a resend.
    EventId id;
    ConversationId conversation;
    /// Host-assigned, monotonic, never reused. Ordering is by seq and never by
    /// time: `occurredAt` is a client clock and is informational only, so a
    /// skewed client cannot affect visible state.
    Seq seq;
    Actor actor;
    qint64 occurredAt = 0;
    /// The host's clock, authoritative for anything that needs a timestamp
    /// anyone can trust.
    qint64 recordedAt = 0;

    Operation operation;

    /// 21 bytes, §9.1. The chain is what makes a bare `seq` cursor
    /// insufficient: the two ends can disagree about the past without the
    /// sequence numbers disagreeing.
    HistoryHash historyHash;
    HistoryHash prevHash;

    OperationType type() const { return operationType(operation); }

    friend bool operator==(const Event &, const Event &) = default;
};

} // namespace Wave
