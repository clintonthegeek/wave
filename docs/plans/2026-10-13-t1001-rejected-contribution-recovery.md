# T-1001 — Rejected contribution recovery

Date: 2026-10-13. Status: implementation in progress under [ADR 0027](../adr/0027-rejected-batch-recovery-and-dependency-barriers.md).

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
5. **Partially covered.** Add restart and host-history tests for root rejection plus dependent reply,
   replacement acceptance, predecessor discard and successive dependent
   recoveries. Interrupt between every queue/disposition transaction and
   restart. Confirm accepted history contains one valid chain or no orphan.
6. **Partially covered.** Run focused Qt tests, the full required CTest suite, dev/release builds and
   a driven real-window recovery flow. Preserve the existing queue-commit
   failure test.

## Existing evidence retained

- Late root and reply refusal regressions pass; root text returns to the
  composer, no automatic retry occurs, and a user retry gets a distinct id.
- The real-window queue-commit failure test verifies text remains editable and
  unsaved, is absent from durable queue rows and does not advance host history.
- Terminal rejection/refusal integration tests prove later same-conversation
  batches do not reach the host.

The queue migration, typed projection, replacement/discard barriers and orphan
prevention tests pass. The shell suite passes 190/190 and all 17 CTest targets
that do not require loopback listeners pass. The unrestricted run fails eight
loopback-listener tests because the current environment refuses ephemeral socket
binds. T-1001 remains open until a real-window recovery/restart flow is exercised
against the real local store and the host-history/restart matrix is complete.
