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

## Durable recovery is a model decision — do not code the schema yet

The existing store already durably retains the immutable rejected batch and
receipt. A second copy of its text is avoidable. A candidate design is a
transport-neutral `ConversationRecovery` capability in `Wave::Core`, injected
at the composition root. It exposes typed actor-scoped local recovery records
and open/edit/discard actions. Its implementation projects content from
terminal outgoing records without exposing `StoredOutgoingBatch` or letting the
GUI treat unaccepted work as history. A local versioned migration adds only the
recovery disposition/linkage needed to make those records actionable while
preserving cursors, producer reservations, undo metadata and receipts.

There is a second coupled decision the first draft missed: merely enqueueing a
new batch behind a rejected one cannot work. `QueuedWaveTransport::pump` stops
at the rejected/refused batch forever. Letting later batches leapfrog would
violate their dependency order. Therefore retry must create a fresh batch id
while explicitly resolving the old queue barrier, and the queue must place the
retry at the failed batch's dependency position (or represent an equivalent
predecessor link). The handoff must be one local transaction: retain the
terminal source receipt, enqueue the new immutable batch and link it to that
source, then allow dependent batches only after the replacement settles. A
crash at any point must show either the old recovery item or its linked retry,
never neither and never two actionable copies.

This is not hypothetical queue behavior. The protocol §7.4 explicitly says
later dependent batches remain local conflicts, and the passing integration
fixtures `aTerminalHostRejectionBlocksLaterQueuedBatches` and
`aTerminalHostRefusalBlocksLaterQueuedBatches` assert a terminal first batch
plus a later `Pending` batch with no new host event. They prove the safety stop;
they do not implement or specify how a user resolves the stop. There is no
fixture for a recovery edit, explicit discard, replacement ordering or restart
during that handoff.

The implementation plan after the decision must define the discard case too.
Discarding a rejected batch cannot automatically release later work that may
refer to its absent block. Either mark dependent batches as blocked recovery
items as well, or define and prove a narrower dependency rule. It must not
silently upload them. Retry tests need a rejected root insert followed by a
reply/edit dependent on that block, a user-edited retry with a new batch id,
restart at each handoff boundary and exact final accepted history.

Candidate API/data shape: recovery item identity `(actor, sourceBatchId,
operationIndex)`; typed authored operation content and refusal/rejection
category safe to display; disposition `open`, `replaced-by(newBatchId)` or
`discarded`; plus explicit local dependency links. A detailed migration and
interface specification must amend ADR 0016/0017 and name compatibility/replay
rules before implementation. Do not route GUI code through Store types.

### Candidate storage and queue algorithm for review

Keep `outgoing_batch` immutable. A version-7 `local.db` migration could add a
small `outgoing_recovery_resolution` table keyed by `(actor, source_batch_id)`
with disposition and optional `replacement_batch_id`; absence means open. It
references existing queue rows and does not copy operation bytes, receipts,
producer state or read cursors. The Core recovery seam returns typed recovery
items from the store implementation, with rejection reason codes only and a
constant refusal label. This table is local per-device state and never enters
the protocol or accepted log.

The queue pump would walk the existing `(created_at, batch_id)` order. An
unresolved rejected/refused row remains a hard stop. An explicitly replaced
row follows its replacement at that logical position; only after the
replacement is applied may the pump continue to later rows. The replacement
has its own fresh immutable batch id, and retrying an inserted root paragraph
should retain the original block id so queued replies can still name it. An
explicitly discarded row is skipped only after the user's discard action;
later batches then submit in their existing order and any invalid dependency
receives a host rejection and becomes its own recovery item. A replacement
that is rejected becomes the next open recovery item in the chain. Store must
atomically enqueue/link a replacement or mark a source discarded so process
death cannot reopen the old item or strand a new batch.

This does not yet decide the clean interface for that atomic action. Options
are a recovery-aware `WaveTransport` submission method, a separate local
outgoing-queue capability injected into `ConversationWriter`, or folding
recovery read/resolve into a broader local client-state seam. The decision
must keep queue/storage types out of the shell and preserve the rule that the
writer never learns its transport/store implementation. A design task should
select one boundary before implementation.

The decision packet should make these two user flows passable on paper before
implementation: (1) reject a root contribution with a queued reply depending
on its block, edit/retry the contribution under a new batch id, then deliver
the reply after the replacement is accepted; (2) discard that contribution and
keep the dependent reply visibly recoverable without uploading it. Include
restart after every local transaction boundary and assert the host log has one
root/reply chain or neither, never an orphan reply or duplicate root.

The recommendation above is a candidate, not an accepted architecture. The
exact seam and whether explicit discard releases later existing batches still
need a decision; agents must not treat the proposed table or pump algorithm as
binding until the ADR/spec amendment is accepted.

## Open decision for user

Choose whether T-1001 should include a fully actionable, restart-safe local
recovery queue with explicit predecessor/discard semantics, or defer that
capability and amend ADR 0016 to state that retained terminal queue records are
not user-recoverable in this release. Recommendation: implement recovery, but
first approve a short design session for dependency/discard semantics; a
simple extra table is insufficient. Then write the ADR/spec and migration
before changing the schema. The current runtime fix does not yet handle
multiple simultaneous pending root submissions because existing writer
settlement signals omit batch identity; include exact batch correlation in the
same design so a late receipt recovers only its own authored content.
