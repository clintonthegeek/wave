# T-505: interruption tests

**Status:** complete · **Task:** T-505 · **Governing:** ROADMAP Stage 5,
ADRs 0016–0017, protocol §7.5, and the [stage 5–8 sequencing plan](2026-10-10-stages5-8-sequencing.md#stage-5-local-first-after-an-online-crdt-gate).

## Contract under test

The server event log remains canonical. The local queue is the recovery record
for exact immutable batches. A batch whose local transaction did not commit
must not reach the host; once committed, it survives process death. A batch
accepted by the host but whose acknowledgement is lost must be retried with the
same id and payload and must not create a second event. Membership is checked
again by the host, while the sender must stop uploading as soon as current
membership excludes the conversation. Independent offline edits merge only
after each client catches up to the same accepted prefix.

## Fixtures

1. Inject a queue insert/commit failure and prove the batch is absent and never
   submitted. Separately terminate a client immediately after the durable queue
   call returns, reopen its local store, and prove the committed batch is
   recoverable.
2. Use a real WebSocket host and two clients. Drop the response frame after the
   host commits the batch, restart the client, and verify exact retry returns
   the retained receipt without another accepted event.
3. Revoke a disconnected participant, reconnect it, and prove the membership
   refresh prevents upload while preserving the queued work locally.
4. Have two clients edit the same block while offline, restart both from disk,
   reconnect in sequence, and compare both visible documents and the host's
   canonical event history.
5. Exercise a terminal host outcome and prove dependent batches remain blocked
   behind the retained conflict record.

## Evidence

Use real client/server sockets for delivery, lost acknowledgement, membership,
and convergence. Use SQLite transaction failure injection for the uncommitted
queue boundary and abrupt child-process exit after commit for restart recovery.
Run focused fixtures, full offscreen dev CTest with loopback enabled, release
configure/build, and `git diff --check`. Do not describe a clean process restart
as power-loss testing: SQLite's commit return is the boundary this fixture can
prove without hardware power-cut equipment.

- `anUncommittedQueueBatchIsNeverSubmitted`: an SQLite trigger aborts queue
  insertion; no durable row or host event appears.
- `aCommittedQueueBatchSurvivesAbruptProcessExit`: a child exits with
  `std::_Exit` immediately after `enqueueOutgoingBatch` returns, and a fresh
  store reads the identical pending batch.
- `aLostAcknowledgementRetriesTheSameBatchAfterRestart`: disconnect the
  response path after host commit; the local batch returns to pending, then the
  restarted client retries it and the host remains at the same accepted seq.
- `twoOfflineWritersMergeAfterBothRestart`: two clients edit the same accepted
  prefix offline, restart, catch up and send in sequence; both views and event
  ids, sequences, hashes and payloads match the host.
- `aRevokedParticipantKeepsQueuedWorkWithoutUploading`: refreshed empty
  membership prevents upload and keeps the local edit pending.
- `aTerminalHostRejectionBlocksLaterQueuedBatches` and
  `aTerminalHostRefusalBlocksLaterQueuedBatches`: both terminal outcomes remain
  durable and stop a dependent batch from leapfrogging.
- Existing `ingestRefusesAGapAndWritesNothing` fails closed on a missing event
  sequence without a partial cache write.
- `wave.db` and `local.db` explicitly set `PRAGMA synchronous = FULL`; the
  abrupt-exit fixture proves process-crash recovery after SQLite reports commit,
  not hardware power-loss recovery.
- Full offscreen dev CTest passed 17/17 with loopback enabled. Release preset
  configure/build and `git diff --check` passed.
