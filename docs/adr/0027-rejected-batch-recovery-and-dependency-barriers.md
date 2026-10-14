# ADR 0027: Rejected-batch recovery and dependency barriers

**Status:** Accepted · **Date:** 2026-10-13 · **Task:** T-1001
**Amends:** ADRs 0016–0017 recovery/conflict and terminal-barrier behavior;
protocol §7.5; local schema §12

## Context

ADRs 0016–0017 correctly require immutable client batches, exact-id retries for
temporary failures, withdrawal of terminally rejected optimistic state, and a
stop at a rejected predecessor. They do not define how a user can resolve that
stop after restart. The local queue retains the operation bytes, but it is a
delivery mechanism rather than a shell API. Re-enqueueing a retry behind the
rejected batch would leave it blocked; allowing later batches to pass could
orphan replies or edits.

The user selected an explicit, durable recovery experience. Dependent work must
remain recoverable when a predecessor is discarded. The design must keep local
recovery outside accepted history, preserve transport/store independence, and
survive a crash at every resolution boundary.

## Decision

### Recovery item and user actions

The durable outgoing batch remains immutable. A typed local recovery projection
identifies its actor, conversation, source batch, authored operation content,
terminal category and dependency status. It is local device state and is never
sent to the host or represented as an accepted event. Refusal content remains
constant and carries no target or membership detail.

The user can inspect a terminal item, edit its authored contribution, submit a
replacement, or discard it. Submission creates a new UUID batch id. It does not
retry or rewrite the terminal batch. The replacement is linked to its source and
occupies that source's logical queue position. The old receipt is retained.
Retries of a replacement after a temporary failure use that replacement's exact
id and bytes. A replacement rejected by the host becomes the next open recovery
item in the same logical position.

Discard is an explicit, durable local decision; it does not mean “pretend this
batch applied.” The discarded item remains as an audit tombstone in local
recovery state. Every later batch in the same conversation is conservatively
considered dependent until proven otherwise by a future protocol. Discarding a
predecessor therefore leaves its dependent suffix blocked and recoverable, in
order. The next dependent batch is presented as needing user resolution; it is
not uploaded automatically. The user can edit/rebase its content into a new
batch or discard it, after which the next dependent item becomes actionable.
This repeats until the suffix is empty or a replacement has been accepted.
There is no “release suffix” action in this version.

If the predecessor is replaced and the replacement is accepted, later batches
may resume in original order. The sender still submits one batch at a time and
the host remains the final validator. A dependent batch that the host rejects
becomes another recovery item. For an inserted block, replacement preserves
the original block identity when that is necessary to keep later replies
attached; user-edited content does not change the identity of its logical
target.

### Atomicity and ordering

Add a local recovery-resolution relation keyed by `(actor, source_batch_id)`.
Its disposition is `open`, `replaced` (with a replacement batch id), or
`discarded`. Absence is interpreted as `open` for a rejected/refused terminal
batch. A replacement row records a logical predecessor link; its `created_at`
does not move it behind existing dependants in the pump order.

The store performs “enqueue replacement and link source” in one transaction.
The transaction verifies that the source exists, is terminal, has no existing
resolution, and that the replacement uses a fresh id, same actor and
conversation. The immutable replacement bytes and linkage commit together.
Discard is a single transaction that changes an open terminal item to
`discarded`. Repeated identical actions are idempotent; conflicting actions
fail closed. On crash, either the source remains open or the committed
replacement/discard is visible—never a lost item or two actionable copies.

The pump walks conversation batches in dependency order. Applied rows advance.
An unresolved rejected/refused row stops. A replaced row is followed
immediately by its linked replacement; descendants advance only if it becomes
applied. A discarded row remains a barrier: the first later unresolved batch
becomes the next recovery item and no later batch is sent. In particular,
terminal resolution is not equivalent to predecessor success.

### Interface boundary

Add `ConversationRecovery` as a separate `Wave::Core` capability. It provides
actor-scoped recovery reads and local recovery change notifications as typed
values; it exposes no SQL or `StoredOutgoingBatch` type. The composition root
injects the store-backed implementation into the shell.

Recovery submission and discard are queue-resolution operations, so add
explicit recovery methods to `WaveTransport`. The durable queue decorator
implements them transactionally and emits settlement correlated by batch id.
`ConversationWriter` receives the source recovery id plus the replacement
operation batch assembled through its normal operation-writing path. It does
not learn the store or transport implementation. A user edit submitted from a
recovery item is optimistic only after the local replacement transaction
commits; failure leaves the recovery item and editor content available.

The recovery read model identifies operation content and dependency status,
not a serialized store row. It must support contribution text and reply anchor
identity, and preserve typed document operations byte-for-byte when the user
chooses an unedited retry. Refusal is represented by the existing constant
`Refusal`; only closed, non-sensitive rejection categories may be displayed.

### Schema and compatibility

Increment `local.db` to version 7. Keep `outgoing_batch` rows, operation bytes,
receipts, producer reservations, snapshots and read cursors intact. Add only the
resolution/linkage metadata. Migration is additive, transactional, and treats
all existing rejected/refused rows without a resolution as open recoveries.
Existing pending batches retain order. Do not change `wave.db`, server history,
the network protocol, operation encoding, accepted event playback, or unread
state.

ADR 0016 remains binding for snapshot and immutable-batch rules. This ADR
supersedes its underspecified terminal conflict disposition. ADR 0017 remains
binding for reconnect/catch-up and one-in-flight progress; this ADR refines its
terminal stop rule to allow only an explicitly linked replacement at the same
logical position, and keeps a discarded predecessor as a barrier.

## Consequences

- Rejected work is inspectable and actionable after application restart.
- Users explicitly decide what happens to failed content. The client never
  retries a terminal batch under a new id without their action.
- Discard cannot silently erase or upload dependent work. A suffix may require
  several user decisions, which is conservative but can be cumbersome.
- The local queue grows by small disposition/linkage metadata. Terminal source
  content remains available until local recovery is explicitly resolved and
  retained according to the local data policy.
- Tests must interrupt every handoff, reopen `local.db`, and prove exact host
  history plus the full recoverable suffix. Two implementation instances do not
  prove recovery unless the test covers a root contribution, dependent reply,
  replacement, discard, and restart.

## Alternatives rejected

- **Defer restart recovery:** leaves ADR 0016's user-recoverable-content
  requirement unsatisfied and strands terminal barriers in the UI.
- **Append a retry behind the rejected row:** the queue pump cannot reach it.
- **Let later work pass after discard:** can submit an orphan reply or edit a
  block that never existed in accepted history.
- **Release all later work on discard:** treats a local discard as predecessor
  success and has the same orphan risk.
- **Expose store queue records to the shell:** couples widgets to delivery
  schema and risks rendering unaccepted edits as canonical history.
- **Automatically rebase under a fresh id:** changes user intent and may bypass
  a changed authorization decision.
