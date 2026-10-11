# T-405 — Stage-4 real consumer convergence gate

**Status:** Complete · **Date:** 2026-10-11

## Objective

Prove that accepted CollabText updates cross the shipped protocol-v2 editor,
host authorization and canonical event log, then converge in two real windows
and replay identically after restart. Include concurrent same-block edits in
both host arrival orders and the interaction with replies, typed formatting,
rejected/deferred updates, ACLs, Unicode and historical cuts.

## Implementation path

1. Enable the `ConversationWriter` text-update factory for hosted clients, not
   only local mode. Keep editor code on the writer and `Document` seams.
   Generate the smallest UTF-16-safe replacement span so unchanged text remains
   shared across concurrent local edits.
2. Extend the real-window fixture with the same CollabText document factory,
   durable device-scoped identities and local history persistence as production.
3. Drive same-block concurrent edits from two open windows. Control host arrival
   order, assert each local edit renders optimistically, both contributions
   survive, and both windows agree on the result.
4. Reopen host log and fresh client caches; compare event IDs, history hashes,
   source head and historical cuts. Add mixed marker/format operations and
   refusal/deferred no-append checks at the consumer boundary.
5. Run the full dev suite with loopback access and release configure/build.

## Constraints

No offline outgoing queue or physical CRDT reclamation is part of this gate.
The server remains the ACL authority and canonical sequencer. Reader fixture
compatibility remains under T-408/T-410; no pre-adoption alpha migration is
required (ADR 0014).

## Completion record

**Done 2026-10-11.** Hosted windows now generate minimal UTF-16-safe updates
through `LogCache` and submit them through `ConversationWriter`. The real-window
test stages both updates from one verified prefix, controls host arrival order,
and runs both actor orders with the same edit intent. It verifies two durable
`block.apply_delta` events, both contributions in both windows, exact event IDs
and hashes on a fresh cache and after EventStore reopen, and the base body at a
historical cut. T-403/T-404/T-409 adapter tests and the event-log crash-prefix
suite cover host rejection, ACLs, markers, formatting, undo and typed replay.
All 16 dev CTest targets and the required-package release build pass.
