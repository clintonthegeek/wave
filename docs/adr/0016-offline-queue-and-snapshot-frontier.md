# ADR 0016: Offline queue and accepted snapshot frontier

**Status:** Accepted · **Date:** 2026-10-11 · **Task:** T-500
**Amends:** protocol §7 and storage schema §2

## Context

Stage 5 must make offline edits durable without creating a second canonical
history. The existing local schema's `outgoing` table is a pre-implementation
placeholder: it has per-operation rows, no causal order or final batch receipt
mapping, and cannot distinguish an accepted snapshot from an optimistic view.
There is no installed user base and no released local data to preserve, so this
alpha layout can be replaced outright.

## Decision

The server `EventStore` remains canonical. A local snapshot covers only the
largest contiguous, verified, accepted event prefix and records its sequence and
history hash. A snapshot is usable only when its codec is supported and its
frontier matches the corresponding verified event prefix; otherwise rebuild it
from accepted events. A stale snapshot never advances the known frontier.

Pending writes are persisted as immutable, ordered batches. A batch has a UUIDv4
id, conversation id, ordered operation bytes, dependency order, creation time,
and state (`pending`, `in_flight`, `applied`, `rejected`, or `refused`). Batch
contents and id never change after first durable commit. Each item retains its
producer identity/counter range and stream scope. Counter reservations commit
before an operation is generated; a crash can consume counters but cannot reuse
them. The queue transaction that stores the complete batch is the boundary at
which the edit becomes recoverable after restart. Before that commit the text
is an unsaved editor draft and the UI must not claim it is queued; a process
crash before commit may lose it, as with any unsaved edit.

The visible client state is reconstructed as accepted snapshot + accepted
events after its frontier + pending batches in local dependency order. Pending
work never receives a fabricated Wave sequence or enters accepted history,
unread state, playback, or the event hash chain. A failure to persist the queue
must not be reported as queued; preserve the editor draft and explain that it
has not been saved for offline delivery.

On reconnect, verify/catch up the accepted event stream through a contiguous
frontier before uploading pending batches. Upload in dependency order, one
batch at a time per conversation. A host acknowledgement maps by `(actor,
batch_id)` to the final per-operation receipt; it may settle only that batch.
Out-of-order or duplicate acknowledgements are harmless: a settled batch is
idempotently ignored, while later dependent batches wait until their earlier
prerequisites settle. The exact batch id and bytes are retried after timeout or
connection loss. A host receipt is retained indefinitely for now, including
rejections/refusals, so retry after process death or backup restoration returns
the original result and cannot append a second event. Host failures are not
final receipts.

Authorization is reevaluated by the host for every first submission. Local
membership is only a display/cache fact; it cannot authorize queued work. If a
batch is rejected or refused, remove it from the shared optimistic overlay and
keep its user-authored content in a local conflict/draft state until the user
discards it or edits it into a new batch with a new id. Do not automatically
resubmit under a new id. The refusal response remains constant and reveals no
conversation state. Content already cached while authorized remains local to
that device; this ADR does not claim remote revocation can erase it.

Local queue limits are 64 MiB of encoded pending batch bytes and 10,000 pending
batches per device. Reaching either quota blocks creation of additional durable
queue work, leaves the editor draft intact, and shows unsaved/pending status;
the client never silently drops or coalesces an immutable batch. The bounds are
normative and may be lowered only by a visible local policy, never raised
silently. Server receipt retention is intentionally unbounded until a future
protocol can prove a retry horizon; no time-based receipt expiry is allowed.

## Consequences

- T-501 snapshots only accepted state; pending work stays independently
  replayable and can be withdrawn without touching accepted events.
- T-502 may replace the alpha local queue and snapshot tables without an alpha
  migration. It must atomically persist each complete batch and retain reserved
  producer counters across crashes.
- T-503 catches up before upload and serializes dependent batches per
  conversation. Concurrent operations from independent devices still merge
  through the document engine; the host remains the membership and sequence
  authority.
- T-505 must interrupt at queue commit, send/ack, refusal and membership-change
  boundaries, restart from disk, and compare accepted history plus visible
  pending state.
- A missing accepted sequence is a synchronization gap, not permission to
  apply later events. Catch-up must repair it or stop upload.

## Alternatives rejected

- **Treat queued work as accepted events in `wave.db`:** violates canonical
  history, host-assigned sequence and playback/unread semantics.
- **Snapshot accepted and pending state together:** a corrupt cache could make
  unaccepted work appear canonical and rollback would depend on unsafe inverse
  application.
- **Drop old batch receipts after a timer:** a sleeping device can retry after
  expiry and create duplicate effects. There is no safe retry horizon today.
- **Automatically rebase rejected batches under new ids:** changes the user's
  submitted intent and can bypass a changed authorization decision.
- **Migrate the alpha local schema:** no release or user data exists; migration
  code would preserve an unimplemented placeholder rather than a contract.
