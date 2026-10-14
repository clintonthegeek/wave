# T-1001 — Rejected contribution recovery

Date: 2026-10-13. Status: investigating; runtime repair can proceed, durable UI
recovery requires a local interface/schema decision.

## Current contracts and reproduced path

- `ConversationPane::submitContribution` places text in `m_pending` before
  submitting. A terminal asynchronous receipt reaches
  `ConversationPane::onSubmissionResolved`, which removes the optimistic row.
- That handler restores a refused reply using its retained block anchor, but
  explicitly does not restore a root contribution. Thus an asynchronous
  rejection/refusal loses the only shell copy after the optimistic row is
  withdrawn. Synchronous failures restore the composer text.
- `LocalStore::outgoingBatches(actor)` retains immutable operation batches and
  terminal receipts. `QueuedWaveTransport` stops dependent work at a terminal
  receipt. ADR 0017 explicitly rejects exposing queue records to the GUI.
- ADR 0016 requires rejected/refused authored content to remain in local
  conflict/draft state until the user discards it or edits it into a new batch.
  There is no current local conflict API/schema; the outgoing queue is delivery
  authority and not a shell recovery surface.

## Runtime repair within existing behavior

1. Retain a failed root contribution in the pane's local pending/recovery data
   until its terminal receipt arrives.
2. On terminal failure, withdraw its optimistic row, restore the authored text
   into a usable composer/editor, and show only the transport-safe refusal
   message. Do not issue a submission from the recovery handler.
3. Exercise late rejection/refusal and late reply refusal through the actual
   pane/writer fake transport; assert no duplicate accepted event after a
   user-initiated retry and assert the new attempt has a distinct batch id.
4. Preserve and verify the existing immediate queue-persistence-failure path:
   text remains editable and is clearly unsaved.

### Current evidence

- `tst_shell aLateRefusalWithdrawsThePendingBlock
  aLateRefusalWithdrawsThePendingReply`: both pass. The root test asserts its
  words return to the composer, no automatic submission follows settlement,
  and a user-edited retry is submitted with a different batch id.
- `tst_optimistic anUncommittedQueueBatchIsNeverSubmitted`: passes with an
  isolated loopback host. It opens the conversation in the real window, injects
  a SQLite trigger that rejects the queue insert, then submits through the
  composer. The text remains editable, an error is shown, the queue has no row,
  and host history does not advance. Running without loopback permission fails
  at `SocketServer::listen(0)` with `Unknown error`; the approved focused run
  passes.
- Queue terminal records survive restart at the store layer, but cannot yet be
  presented/recovered by the shell without the boundary described below.

## Proposed durable recovery boundary — needs user planning before coding

Add a transport-neutral `ConversationRecovery` capability in `Wave::Core`,
injected at the composition root. It would expose actor-scoped, per-device
recovery drafts keyed by a local stable draft id, conversation, authored
content, optional reply anchor, failure category safe for display, and source
batch id. The GUI would list/open/edit/discard these drafts; choosing retry
would ask `ConversationWriter` to make a new batch id and retain the old draft
until that new batch is durably queued. It must never inspect or render
`StoredOutgoingBatch` or imply that recovered content is accepted history.

`Wave::Store` would implement the capability in `local.db`, with a transactional
versioned migration that adds a recovery-draft table and preserves all existing
read cursors, producer reservations, document undo metadata, queued batches and
receipts. Only after the recovery draft is committed may the terminal queue
record be eligible for cleanup; until then the queue remains the recovery
authority. If conversion fails, retain the terminal record and report the
recovery error. Restart tests must kill/reopen the store across each commit
boundary and prove no loss or duplicate retry. This changes a Core seam and
local schema, so first amend/replace ADR 0016/0017 as needed and specify the
interface and migration; do not implement it under the current no-GUI-queue
contract without that decision.

## Open decision for user

Choose whether to adopt this local recovery seam/schema, or explicitly defer
restart-accessible recovery and accept that terminal queue records remain
stored but unavailable to users through the current UI. The recommended choice
is the seam/schema: it satisfies ADR 0016 while preserving ADR 0017's storage
boundary. Before a schema implementation, review the proposed retention and
cleanup lifecycle, then add focused migration, restart and user-flow acceptance
checks to the governing ADR/spec.
