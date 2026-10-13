# T-503: catch up before retry and merge

**Status:** complete · **Task:** T-503 · **Governing:** ROADMAP Stage 5,
ADRs 0016–0017, protocol §7.5, and the [stage 5–8 sequencing plan](2026-10-10-stages5-8-sequencing.md#stage-5-local-first-after-an-online-crdt-gate).

## Contract

The server remains the only accepted-history authority. After a connection is
restored, the client must authenticate, receive the current membership set, and
verify/catch up each authorized cache prefix before submitting pending batches.
The cache's request response is the barrier: an empty response also proves the
host has no newer events. A history mismatch or failed catch-up blocks upload.

Pending batches retain their exact ids and bytes. Retry them in durable creation
order, one at a time per conversation. A retryable failure returns the batch to
pending and stops that conversation's sender until another connection/catch-up
cycle. Applied receipts advance to the next dependent batch. Rejected or refused
batches remain terminal local records and stop later dependent batches; never
rewrite a batch under a new id or let a later edit pass it.

## Implementation path

1. Add reconnect backoff to `WebSocketTransport`, retaining explicit disconnect
   as a stop request and using the session token on subsequent connections.
2. Route `LogCache` catch-up through `QueuedWaveTransport` so the decorator can
   observe each request/response barrier after the cache has ingested delivered
   events. Keep membership authoritative and reset barriers on every session.
3. Make offline submission durable without treating a retryable transport error
   as a terminal user failure. Persist first; keep the optimistic action visible
   while pending and refresh queue status from its durable state.
4. Pump each conversation's stored batches only after its catch-up response;
   persist every receipt before notifying the writer, and send the next batch
   only after the prior batch is applied.
5. Test an outage with two real clients: both edit from the same cached prefix,
   one disconnects and restarts, the host accepts the other's edit, and the
   restarted client catches up before replaying its exact pending batch. Verify
   convergence, canonical event ids/hashes, and that no upload occurs before the
   catch-up response or after a history mismatch.

## Gate

Add focused transport/queue and real-window integration evidence. Run the full
offscreen dev CTest suite with loopback enabled, release configure/build, and
`git diff --check`. T-505 will add systematic interruption points (queue commit,
send/ack, rejection and revoked membership) after this happy/restart path works.

## Evidence

- `aQueuedOfflineEditCatchesUpBeforeRetryAfterRestart`: the queued exact
  `ApplyDelta` survives process restart; the test observes the local accepted
  frontier at seq 4 when it becomes in flight, then verifies the host and both
  clients replay the same five event ids, sequence numbers, hashes and payloads.
- `aStaleCacheIsRefusedRatherThanPatchedOver`: a persisted queued batch is not
  uploaded after cache/history mismatch, and host history remains unchanged.
- `aConnectedClientReconnectsAfterTheHostRestarts`: the transport reconnects
  with its session token and receives a renewed nonempty token.
- `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`:
  17/17 passed with loopback enabled.
- `cmake --preset release` and
  `CCACHE_DISABLE=1 cmake --build --preset release -j 10`: passed.
- `git diff --check`: passed.
