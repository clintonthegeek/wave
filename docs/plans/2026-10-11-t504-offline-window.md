# T-504: open cached conversations offline

**Status:** complete 2026-10-12 · **Task:** T-504 · **Governing:** ROADMAP Stage 5,
ADR 0016 and protocol §7.5.

## Contract

Opening and reading a conversation uses the verified local accepted prefix and
the actor-scoped `local.db` snapshot. It must not require a live `WaveTransport`
or attempt a request as a side effect. Durable pending batches remain separate
from accepted history and must be reported as waiting to sync; they must never
be labeled accepted or assigned a Wave sequence. An unsaved editor draft is
distinct from a durably queued batch and must keep its failure explanation.

## Implementation and tests

1. Expose the durable queued-operation count through the `ConversationSource`
   seam and refresh the status when a batch answer changes queue state.
2. Show a localized “change(s) waiting to sync” indicator in the real window;
   report count lookup failure as unavailable rather than claiming zero.
3. Use the real WebSocket client, queue decorator, stores, source, writer and
   window. Seed a verified accepted prefix and its local snapshot, open the
   window without connecting its socket, submit a batch, close the client, and
   reopen a new window without connecting.
4. Assert cached accepted content is rendered, the pending batch survives in
   `local.db`, pending content does not appear as accepted, and the disconnected
   state plus queued count are both clear to the user.

## Gate

Run the targeted real-window integration test, full dev CTest with loopback
enabled, release build and `git diff --check`. T-503 remains later in the build
order: it will add catch-up and safe retry behavior without changing the offline
read guarantee.

**Evidence:** `tst_offline_window` exercises a real WebSocket transport that is
never connected during either window lifetime. It seeds accepted history through
the host, queues an offline edit durably, closes the first client, and verifies
that a fresh window shows the accepted cached view, disconnected status and
pending-operation count. Full dev CTest passed 17/17 with loopback enabled;
`cmake --preset release` and `CCACHE_DISABLE=1 cmake --build --preset release
-j 10` passed; `git diff --check` passed.
