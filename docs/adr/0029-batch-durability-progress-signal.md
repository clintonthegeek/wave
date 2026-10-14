# ADR 0029: Batch durability progress signal

**Status:** Accepted · **Date:** 2026-10-14 · **Task:** T-1003  
**Amends:** ADR 0017's local pending-work progress contract only.

## Context

The shell needs to distinguish text that remains only in an editor from a
submission committed to the local outgoing queue. `ConversationSource` exposes
an aggregate pending-operation count, while ADR 0017 deliberately keeps queue
records below the shell boundary. The aggregate count cannot confirm that a
particular edit is durable, especially when several windows or submissions
change the queue concurrently.

## Decision

`WaveTransport` may emit a local-only `batchDurablyQueued(conversation,
batch_id)` signal immediately after the complete immutable batch transaction
commits. It contains no operation data or queue record. A `ConversationWriter`
forwards that notice only when the batch id belongs to one of its live
submissions. This lets the originating UI report durable local recovery without
learning the contents or enumerating the queue.

The signal does not mean the host received or accepted the batch. Only the
existing terminal `batchResolved` receipt establishes acceptance or rejection.
If no terminal receipt arrives, the batch remains retryable under its existing
id and bytes. A direct transport that has no local durable queue must not emit
the signal. The aggregate pending count remains a separate, global status hint.

No wire format, canonical event, batch identity rule, queue schema, or
reconnect behavior changes. This is an additive in-process seam signal.

## Alternatives rejected

- **Infer this batch from aggregate count changes:** concurrent submissions can
  produce the same count transition, so the UI could claim the wrong edit is
  durable.
- **Expose queue records or operation content:** violates ADR 0017's boundary
  and would make the shell depend on storage representation.
- **Call an in-flight write accepted:** no host receipt has established that.
