# T-502: durable outgoing batch queue

**Status:** complete · **Task:** T-502 · **Governing:** ADR 0016, protocol
§7.1–7.5 and storage §11.

## Contract

Persist one immutable batch envelope under `(actor, batch_id)` and its ordered
canonical operation payloads in one `local.db` transaction before submitting
to `WaveTransport`. Do not regenerate `batch_id`, reorder operations, rewrite
bytes, or reuse the id after restart. A producer reservation already committed
by the document adapter stays consumed if queue insertion fails. The writer
must then leave the editor's pending text visible as unsaved and must not send
the batch.

Transport failure returns a batch to `pending`; `applied`, `rejected`, and
`refused` are terminal local receipt states. Persist per-operation outcomes for
terminal responses. Repeated identical acknowledgements are idempotent. A
conflicting second terminal receipt is an integrity error and cannot rewrite
the first. Rejected/refused operation content remains available in the local
queue for explicit conflict handling. Queue replay after restart restores exact
operation values; T-503 owns reconnect ordering and resubmission.

Replace the unused alpha per-operation `outgoing` table (no compatibility
migration). Bound stored payload bytes with the ADR 0016 64 MiB / 10,000-batch
limits. Queue insertion counts the complete encoded batch, not rows separately.

## Implementation and tests

1. Add actor-scoped batch and ordered-operation rows with all-or-nothing insert,
   immutable retry reconstruction, monotonic attempt/receipt state, and a
   bounded versioned receipt codec.
2. Attach `LocalStore` to the production `ConversationWriter`; persist before
   submit and durably settle each host answer before clearing the in-memory
   pending record. A storage failure never reaches the transport.
3. Test process restart reconstruction, byte-identical payload reconstruction,
   injected transaction failure before submit, receipt-write failure, duplicate
   acknowledgement, conflicting acknowledgement, and preservation of terminal
   rejected work.
4. Keep existing host batch-id reuse/idempotency fixtures as the authority that
   a retry cannot create another canonical event.

## Gate

Targeted local-store/transport tests, full dev CTest, release build. The
`outgoingBatchSurvivesRestartAndTerminalReceiptsAreIdempotent` fixture verifies
the stored batch id, ordered payload bytes and reserved producer state through
a fresh `LocalStore`; `queuedTransportPersistsBeforeSendAndDuplicateAckDoesNotAppendAgain`
injects both enqueue and receipt persistence failures and proves a duplicate
acknowledgement does not append another event. Full CTest passes 16/16 and the
release build passes. T-503 will add automatic reconnect sending; this task
makes outgoing work durable and replayable.
