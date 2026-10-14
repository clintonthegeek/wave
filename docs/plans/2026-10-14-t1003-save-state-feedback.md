# T-1003 — Make save, pending and cancel behavior explicit

**Status:** Complete · **Date:** 2026-10-14  
**Governing:** ADRs 0016–0017, Stage-3 commit-on-pause plan, protocol §7.5.

## Objective

Show the difference between text still only in an editor, a batch committed to
the local durable queue, a host-accepted change, a retryable wait, and a final
rejection. Explain edit and contribution keyboard gestures in place. Keep
connection availability as its own status and never imply Escape undoes accepted
history or that unsent text is safe after a crash.

## Existing behavior and gap

- Block editing commits after 750 ms idle, on blur, or on Enter; Shift+Enter
  inserts a newline. Escape discards only the current editor text unless a pause
  submission is already in flight.
- The editor currently has no placeholder or help text. Autosave acceptance is
  silent; rejection/offline failure uses the composer's error label.
- `MainWindow` already reports aggregate durable queued operation counts and
  connection state separately. `ConversationSource::pendingOperationCount()`
  does not identify which write was queued and must stay aggregate-only.
- `QueuedWaveTransport` durably commits a complete batch before emitting its
  existing `pendingWorkChanged()`. That signal has no batch identity, so it
  cannot safely confirm a particular edit to its editor.

## Decision to implement

Add a local-only, payload-free batch durability notification on `WaveTransport`
and forward it from `ConversationWriter` only for a batch owned by that writer.
The notification carries conversation and immutable batch id, not operation
bytes or queue records. The editor can then say “Saved on this device; waiting
for the host” for its own batch. Its later batch settlement changes that state
to accepted or rejected. If the host is disconnected while the batch remains
durable, it stays retryable and the separate window connection indicator
continues to describe connectivity. Direct, non-queued transports never claim
local durability.

No wire frame, queue schema, operation semantics, autosave timing, or undo
behavior changes. Aggregate pending counts remain available only through the
read seam. A separate ADR records this additive local progress signal.

## Steps and acceptance evidence

1. Add the batch-correlated local durability signal at the queue commit boundary
   and forward it through `ConversationWriter` only to its originating call.
2. Add a visible editor help hint for 750 ms pause/blur autosave, Enter, Shift+Enter,
   and Escape's “unsent text only” scope. Keep errors and connection status
   distinguishable from save state.
3. Show active edit states: unsaved while local text differs from the last
   accepted body; waiting-to-sync only after the matching durable queue signal;
   accepted only after the matching host receipt; retryable while durably queued
   without a terminal receipt; rejected with the existing recovery path and
   retained text. Clear status when the editor closes or content returns to the
   accepted body.
4. Preserve existing root/reply Enter and Shift+Enter help. Clarify in the
   editor's text that Enter saves the paragraph and Escape discards only the
   unsent local edit; if an autosave is already sent, Escape cannot recall it.
5. Test actual key gestures and signal ordering, including an offline durable
   queue, later host acceptance, unsaved Escape, Escape after submission,
   retryable disconnection and final rejection. Assert the visible status never
   claims durability before the queue transaction or acceptance before receipt.
6. Drive a real window against durable storage and capture the waiting/saved
   states; run dev/release builds and full CTest.

## Boundaries

Do not change the 750 ms interval, turn Escape into undo, add a retry/discard
control, expose queue records or operation content to the shell, or conflate
connectivity with persistence. Ask for deeper planning only if implementing
these exact states requires a protocol or queue-model change.

## Completion evidence

- The durable queue emits the correlated signal only after its transaction
  commits; writer ownership filters the signal to the originating submission.
- Shell tests verify visible gesture guidance, unsaved state, accepted receipt,
  Escape scope and retained rejected text. The live optimistic test verifies
  durable offline status, separate disconnected status, host acceptance after
  reconnect, and reply deletion across clients.
- Captures from that two-window test were inspected and retained at
  `docs/images/t1003-queued-save.png` and
  `docs/images/t1003-accepted-save.png`.
- `CCACHE_DISABLE=1 cmake --build --preset dev -j 10` and
  `CCACHE_DISABLE=1 cmake --build --preset release -j 10` pass;
  `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`
  passes 25/25 with loopback enabled.
