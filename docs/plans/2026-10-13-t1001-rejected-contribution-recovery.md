# T-1001 — Rejected contribution recovery

Date: 2026-10-13. Status: complete under [ADR 0027](../adr/0027-rejected-batch-recovery-and-dependency-barriers.md).

## Accepted behavior

The user chose explicit, restart-safe recovery. A rejected/refused batch is
withdrawn from the shared optimistic view and retained as a typed local recovery
item. Editing it creates a new immutable batch id linked atomically at the old
batch's logical queue position. A temporary failure retries the replacement's
exact bytes/id. Discard is a persistent barrier; later same-conversation batches
remain recoverable in original order and never upload automatically. Refusal
presentation is constant and reveals no remote state.

ADR 0027 amends ADRs 0016–0017 and protocol §7.5. Local schema version 7 adds
only recovery disposition/replacement linkage. `ConversationRecovery` is the
typed Core read capability; `WaveTransport` owns replacement/discard actions;
the local implementation sits behind these seams. The shell never names
`LocalStore`, SQL or `StoredOutgoingBatch`.

## Implementation order and status

1. **Implemented.** Add the version-7 additive migration and prove version-6 cursors, producer
   reservations, pending operation bytes and receipts survive open/restart.
2. **Implemented.** Add typed recovery values and store projection. Distinguish the open failed
   head from a dependent item behind a discarded head; expose only the first
   unresolved item in each conversation as actionable.
3. **Implemented.** Add atomic replacement/discard operations and queue pumping that follows a
   replacement at its predecessor's logical position. A discarded row remains
   a barrier. Settle every writer action by exact batch id.
4. **Implemented; scripted UI coverage only.** Surface local recoveries in the real conversation window. Let the user
   inspect, edit/rebase and submit into a new batch, or discard explicitly.
   Recovered work never appears in accepted conversation history. Refusal uses
   the constant refusal label.
5. **Complete.** Add restart and host-history tests for root rejection plus dependent reply,
   replacement acceptance, predecessor discard and successive dependent
   recoveries. SQLite triggers inject failures between replacement/discard
   transaction steps; reopening proves source/dependent preservation and the
   subsequent committed resolution.
6. **Complete.** Focused Qt tests, dev/release builds, full socket-enabled CTest,
   and a real-window flow backed by reopened `LocalStore` pass. The flow checks
   durable-before-optimistic rendering, a fresh replacement id, accepted root
   plus dependent reply, and discard with the dependent still withheld. The
   existing queue-commit failure test remains in the suite.

## Existing evidence retained

- Late root and reply refusal regressions pass; root text returns to the
  composer, no automatic retry occurs, and a user retry gets a distinct id.
- The real-window queue-commit failure test verifies text remains editable and
  unsaved, is absent from durable queue rows and does not advance host history.
- Terminal rejection/refusal integration tests prove later same-conversation
  batches do not reach the host.

The queue migration, typed projection, atomic replacement/discard barriers,
orphan prevention, optimistic overlay, and host-history/restart tests pass. The
full socket-enabled CTest suite passes 25/25; both dev and release builds pass.
T-1001 is complete; the next task is T-1002.
