# Handoff — 2026-10-06, T-204 in progress

**Where we are.** Stage 2 has T-201, T-202, T-203 done. T-204's code is in and 13/13 ctest pass
(optimistic 9, socket 15, wire 45, server 18, event-log 54, shell 170, store-source 61,
foundation 31, seams 13, mainwindow 6). Dev and release both build. **The stage-2 gate has not
been run.**

## What T-204 added

`Wave::LogCache` (`src/store/include/wave/LogCache.h`, `src/store/src/LogCache.cpp`) is the
client's read model. It owns the SQLite connection and the per-conversation projections, ingests
delivered events through `EventStore::ingestDelivered`, and emits `cacheAdvanced` **after**
folding.

`LocalTransport` takes an optional `LogCache *` (default: a private one) and folds through it.
`projectionFor()` and `connection()` are forwards, so no stage-1 call site changed.

`StoreConversationSource` takes `LogCache *` + `WaveTransport *`. It no longer names
`LocalTransport` — that was the leak `WaveTransport.h` warns about, patched at the seam while the
read side went on naming one.

`main.cpp` takes `--server <ws url>` (or `WAVE_SERVER`) and `WAVE_PASSWORD`. Without them it is
the stage-1 offline path. The password is deliberately not a command-line option: anything on the
command line is in `ps` output and shell history.

`ConversationWriter::Submission::Failed` exists and `judge()` handles it. It used to
`Q_ASSERT_X` on the fourth `OperationOutcome` alternative and abort the process — reachable from
the first stage-2 client to lose its network.

`tst_optimistic` (9 tests) drives a real `MainWindow` over a real `WebSocketTransport` against a
real `SocketServer`, with a real client cache. 7 mutations, all caught.

## Next: run the stage-2 gate

Two windows, one shared conversation, edits both ways, against a real `wave.db`. Then drive the
real window twice and diff (ONBOARDING trap 12: Qt randomises `qHash`'s seed per process, so
anything that iterates a `QHash` to *display* comes back in a different order every launch). Then
run `tst_optimistic` under AddressSanitizer.

The gate needs a server to talk to. `main.cpp` now takes `--server ws://127.0.0.1:<port>` and
`WAVE_PASSWORD`; `wave-server` is the host. Two clients against one server is the whole gate.

## Three things that will bite again

- **`LogCache` seeds its watch list lazily, on the first `catchUp()`.** Seeding in the
  constructor reads a store that is not open yet — a `LogCache` is a member of whatever owns it,
  constructed before `EventStore::open()` runs — so it yields nothing and a restarted client shows
  a permanently stale wave with nothing to prompt a refresh. Found by
  `aClientWithNoCacheCatchesUpFromTheHostOnReconnect`.
- **`cacheAdvanced` is emitted after the fold, and that is structural.** Two listeners on one
  signal run in connection order. A source that re-read on `operationsDelivered` would sometimes
  be handed the read model *before* the fold that invalidated it — intermittently, and the symptom
  would read as a rendering fault.
- **In an asynchronous test, connect the observers before the socket.** `catchUp()` runs on
  `connectionStateChanged(Online)`, which fires *inside* `connectToHost()`. A `connect(...)` after
  `comeOnline()` misses the request and the answer, and the wait times out on a client that is
  behaving perfectly. `main.cpp` gets this right by construction.

## Filed: T-207

`SocketServer::handleSubscribe` backfills on subscribe **without quoting a history hash**, so a
forked client re-downloads the whole conversation on every reconnect and discards it rather than
being told once that the two ends disagree. Fails closed, so not a disclosure — but silent and
wasted bandwidth. It is the reason `aStaleCacheIsRefusedRatherThanPatchedOver` asserts on
`ingestRefused` rather than on "no events arrived".

The full reasoning, including the mutation pass and the three fixture faults, is in
[`../decisions-archive.md`](../decisions-archive.md) under 2026-10-06.
