# ONBOARDING

You are new to `wave`. This is the shortest path to being useful. It assumes an
hour, most of it reading.

Start with [`PROJECT-STATE.md`](PROJECT-STATE.md), then follow
[`AGENTS.md`](../AGENTS.md)'s reading order. This page explains the architecture
and the traps; it is not a second task queue.

---

## What we are building

A reconstruction of Google Wave's *experience* on Qt 6: a shared conversation
object that people look at and modify, rather than a sequence of messages
delivered to mailboxes.

```text
Wave / conversation
  ├── participants
  ├── blocks  (content — one paragraph each, with a stable id)
  ├── threads (structure — who replies to what, and in what order)
  └── event log (canonical — replaying it reconstructs everything above)
```

The three things a newcomer most often gets wrong:

1. **The event log is canonical.** Every other table is a cache over replay. If
   you write conversation state without appending an event, you have written a bug,
   however plausible the optimisation looks.
2. **A conversation is a mutable shared document with conversation semantics.**
   Not a room containing a transcript. If a design starts looking like a chat room
   with exceptions bolted on, it has gone wrong.
3. **Anchors are content addresses, never character offsets.** A reply attaches to
   a block id. Wave anchored by integer offset plus version and needed a server
   round-trip to re-anchor as the document moved underneath it.

## Where we are

Stages 0–9 passed; the shipped app/server negotiate protocol 3 and require the
pinned CollabText-backed `Document`. Provider replication, private ACLs,
selected typed extensions and the user-facing workflow gate have completed
their recorded gates. The user-facing local kit and practical scope are
documented in [DEMO.md](DEMO.md) and [WHAT-WE-BUILT.md](WHAT-WE-BUILT.md);
current follow-up status lives in the queue. Stages 10–12 now order the remaining
product-completion work. Start at the first eligible open task in TASKLIST and
read the [execution plan](plans/2026-10-13-product-completion.md)
for real-window evidence, hands-on user gates and exact escalation triggers.
Do not implement Stage-12 proposals before the user chooses their contracts.
The exact gates are indexed
in [current state](PROJECT-STATE.md), the [task queue](../TASKLIST.md)
and the [stage-4 plan](plans/2026-10-10-t406-collabtext-integration.md).
The [stage-3 plan](plans/2026-10-10-stage3-live-typing.md) records the completed
gate. The [prepared collabtext maintainer handoff](handoff/collabtext-integration-feedback.md)
contains the candidate API details and Wave's accepted questions.
The paragraphs and dated reports elsewhere describe past milestones, not new
instructions.

```bash
cmake --preset dev
cmake --build --preset dev -j 10
QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure
```

The Stage-8 baseline passed 25/25 ctest targets. That is historical evidence;
run the suite for the task at hand and inspect the actual GUI for UI work.

## Reading order

Follow the single order in [`AGENTS.md`](../AGENTS.md#read-before-you-work).
Return here when you need the seam map or a known failure mode.

### The specifications, once you are writing code

| Document | Read it when |
|---|---|
| [`specs/0001-wave-0.1-protocol.md`](specs/0001-wave-0.1-protocol.md) | You touch an operation, the event envelope, ordering, anchors, batches or ACLs. **Binding** |
| [`specs/0002-wave-0.1-sqlite-schema.md`](specs/0002-wave-0.1-sqlite-schema.md) | You touch a table, a column, or a query. **Binding** |
| [`specs/0003-wave-0.1-evolution-path.md`](specs/0003-wave-0.1-evolution-path.md) | You are tempted to change something "just for later". It tells you what that costs |

### The decisions that bind you

| ADR | One line |
|---|---|
| [0001](adr/0001-collapse-wave-wavelet-split.md) | One conversation, one participant set, until stage 6 |
| [0002](adr/0002-federation-substrate-xmpp.md) | XMPP for identity and routing. Never MUC as the data model. `FederationAdapter` exists from day one |
| [0003](adr/0003-crdt-not-ot.md) | CRDT, not operational transformation *(superseded)* |
| [0004](adr/0004-crdt-engine-gated-not-chosen.md) | The engine integration rules *(superseded, rules retained)* |
| [0005](adr/0005-crdt-alternatives-rejected.md) | Historical engine evaluation; collabtext remains gated |
| [0006](adr/0006-foundation-contracts.md) | Manifest owns order; reliable retries/recovery; explicit CRDT compatibility gates |
| [0007](adr/0007-gui-reads-through-a-conversation-source.md) | The GUI reads through `ConversationSource`, never through storage |
| [0008](adr/0008-the-open-wave-is-a-document.md) | The open wave is a document, not a transcript. Inbox is archive; playback is a source read |
| [0009](adr/0009-anchor-identity-detaches-onto-the-block.md) | A within-block anchor is an identity. Losing it rehomes the reply onto the block |

### Correspondence

[`handoff/`](handoff/) holds two outbound asks to the collabtext maintainers about
the stage-4 engine. They are correspondence, not work items — the decision lives in
ADR 0005. The relocation choice that task created is ADR 0009.

Handoffs are dated observations. Their “next task” lines expire when
[`TASKLIST.md`](../TASKLIST.md) advances.

### Reference material

`reference/` is a gitignored mirror of third-party specs — the ASF Wave
whitepapers, five XEPs, the Matrix client/server API, and Google's two blog posts.
Re-fetch with `./scripts/fetch-reference.sh`. Start from
[`reference/README.md`](../reference/README.md), which says what each one is for.

Digests live in [`reference-notes/`](reference-notes/); research reports in
[`reference-notes/reports/`](reference-notes/reports/). You do not need the raw
specs for most tasks.

## The seven seams

`wavecore` holds six abstractions and links `Qt6::Core` only — no database, no
widgets:

- **`WaveTransport`** — how operations travel. `LocalTransport` (stage 1),
  `WebSocketTransport` (2). Stage 7 adds authenticated provider service routing;
  XMPP supplies identity, discovery, invitations and invalidation (ADR 0019).
- **`Document`** — block content and within-block anchor resolution.
  `WholeDocumentDocument` (1–3), a CRDT later (4).
- **`FederationAdapter`** — provider-to-provider. A no-op until stage 7.
- **`ConversationSource`** — what the GUI reads: the wave list, one open
  conversation, and the change notice that invalidates both. ADR 0007.
  `StoreConversationSource` now, reading projections and §6's read state. Its write
  counterpart, `ConversationWriter`, is also in `wavecore` — assembling an operation
  needs a transport, not storage, which is what keeps `waveshell` off `Wave::Store`.
- **`AttachmentTransfer`** — bounded immutable bytes for typed attachment
  references, under the authenticated conversation ACL. It stays separate from
  `WaveTransport` (ADR 0021).
- **`ConversationSearch`** — actor-scoped current and historical search results.
  It stays separate from `ConversationSource` and `WaveTransport` (ADR 0022).
- **`ConversationRecovery`** — actor-scoped local rejected work, separate from
  accepted conversation history. The shell receives typed operation values;
  atomic replacement/discard actions go through `WaveTransport` (ADR 0027).

And a fifth target, which is not a seam: **`waveserver`** (`Wave::Server`, `src/server/`)
holds the stage 2 host's state — users, Argon2id hashes, sessions, a conversation registry with
no table behind it, and the socket. It is the one target that **does** link `Wave::Store`, because from
stage 2 the server owns the canonical log and writes the same `EventStore` the client replays.
The client copy becomes a cache, which is what `AGENTS.md` already says a snapshot is.

**If a change requires conversation-model or GUI code to know what transport,
engine or store it is talking to, the boundary is wrong.** Fix the boundary; do not
work around it. `tst_seam_independence` fails the required tests if a seam header
reaches another seam, and it names `EventStore.h` in the read side separately,
because "the middle pane is a database view" is the exact failure ADR 0007 prevents.

## The shell

`src/shell/` is `waveshell` (`Wave::Shell`): the window and the three panes, with
only `ShellWindow.h` exported. It links `Wave::Core` and Qt Widgets and deliberately
does **not** link `Wave::Store`. `main.cpp` is the only place that opens a database,
so construction policy stays out of the widget layer and a pane that needed storage
would not compile — a better diagnostic than a review catching it.

Running a local development client still needs an identity:
`WAVE_ACTOR=me@example.net ./wave`. For a remote server, pass `--server` (or
`WAVE_SERVER`) and configure `WAVE_PASSWORD`; `src/app/main.cpp` is the current
authority for startup arguments. Do not infer that a configured local actor is
a server-authenticated account.

`WAVE_HOST` names the authority domain embedded in newly created conversation
IDs. It defaults to `waves.local` for development and should be set to the
server's stable public domain when creating conversations on a hosted server;
it is separate from the WebSocket endpoint, which may be a proxy or localhost.

Read `src/tests/tst_shell.cpp` and then `src/tests/tst_store_source.cpp`. They are
where T-101 and T-102's real behaviour is, and their comments explain the defects the
tests found rather than just the passing state.

## Traps

**Every one of these has cost this project real time.** The first four are Qt, the rest
are about believing your own tests.

### Believe the screenshot, not the assertion

The single most productive habit here. A widget's *value* can be correct while its
*geometry* is nonsense, and only the first is reachable by asserting on it. Three defects
in a row got through a fully green suite and were found by driving the real window and
reading a `window.grab().save()`:

1. **The Reply button was invisible.** `new QPushButton(row)` on a visible parent starts
   hidden, and `addWidget` does not show it. `QLabel` shows itself when text is set on an
   empty label — an accident that had been saving the block rows — and `QPushButton` has
   no such accident. So the button was laid out, measured, given a tooltip, and correctly
   answered to by every test that asked for it *by name*. **Call `show()` on a row, a
   field, or a toggle you just built.** Do not call it on Reply, Insert below, Delete,
   or Restore. Those start hidden on purpose, and a parent `show()` — including the
   window's — reveals every child that was not *explicitly* hidden, so the buttons
   call `hide()` and `revealChrome` is what shows them. A test that only checks the
   button exists will stay green while the document wears a button on every line.
2. **The reader deleted an anchor out from under its replies.** `StoreConversationSource`
   dropped any thread with no live blocks, which removed a block that reply threads still
   named. Every test passed: the store test for the drop rule seeded a thread with nothing
   anchored, and the shell tests use `ScriptedSource`, which is handed a view directly and
   never reduces a thread to nothing. **A scripted source is a statement about what you
   already believe, so it agrees with every assertion made against it.**
3. **The title label painted over the participants line.** `beginRename` removed the label
   from the layout and nothing put it back, so it was a floating child at its last
   geometry. `renderedTitle()` was correct throughout. Fixed with `QLayout::replaceWidget`
   rather than by adding the put-back that was forgotten — swap in one call, so the undo
   cannot disagree with the do.

So: **drive the real application against a real `wave.db` before you call a task done.**
The pattern that works is a throwaway harness that constructs `EventStore`, `LocalStore`,
`LocalTransport`, `StoreConversationSource`, `ConversationWriter` and `MainWindow` directly,
synthesises the gesture (`QMouseEvent`, `QKeyEvent`), prints what came back, and saves a
grab. Link with `-Wl,--start-group -lwavecore -lwavestore -lwaveshell -Wl,--end-group` —
a plain `-l` order drops `applyConversationFilter` and fails at link time.

### The rest

6. **Layouts.** A `QVBoxLayout` spreads surplus height across items. The stretch belongs
   on the scroll column *below* the end-of-thread field. A stretch inside the body pushes
   that field to the bottom of the pane, which is the docked composer again. A
   word-wrapped `QLabel` cannot be sized by a layout at all — its
   `sizeHint()` answers "how tall for a very narrow width" — which is why
   `ConversationBody` measures each body in `resizeEvent` and on a queued pass after every
   render. `QLayout::getContentsMargins` takes **(left, top, right, bottom)**; reading it
   as (left, right) made *indented* rows the wrong height while root rows looked fine.
   Measure every sibling when computing a text width, not just the one you remember —
   claiming width the Delete button occupies clipped the last line of the last block.
7. **An assertion that fails without a reason is a bug in the assertion.** Every `QVERIFY`
   in this repo carries a diagnosis, because nineteen identical unexplained failures once
   turned out to be nine different defects.
8. **A test harness bug looks exactly like a product bug.** The worst instance: a scratch
   database connection used a fixed name, so each test read the *previous* test's file.
   Check your fixture before you change the code.
9. **`i18n` does its own placeholder substitution.** Pass arguments into
   `i18n("%1 of %2", a, b)`; chaining `QString::arg` renders `[[IT8N_ARGUMENT_MISSING]]` on screen.
10. **An unshown window puts every child at (0, 0).** A test that compares widget positions in a
   window nobody has shown is comparing zeroes, and will conclude anything. Show it and give the
   event loop a turn first. This caught the face strip drawing its chips right to left while
   `participants()` reported them in source order — the value was right and the geometry was
   inverted, which is the whole of trap 1 in miniature.
11. **A test that counts widgets by object name cannot fail once the widget is renamed.** T-108
   proved `noRemoveButtonAppearsForSomebodyThisClientCannotRemove` by counting
   `participantRemoveButton` children; T-114 found zero, which is also what it finds when the
   affordance is gone. Assert through the widget's own answer — `offersRemove()`, not a name.
12. **Run it twice and diff.** Qt randomises `qHash`'s seed per process, so anything that
   iterates a `QHash` to *display* comes back in a different order in every launch. That made
   the face strip reshuffle. No suite checks this on itself; running the harness against one
   `wave.db` twice and comparing the output does.

13. **A refusal and a rejection are different answers, and "§3.1 is not implemented" hides
    which.** The store enforces §3.1 on writes (`HostValidator`) and on its own reads
    (`visibleSeqFor`). The socket now does too (`actorMayRead`, T-206). When a test got a
    refusal where it expected a conflict, the bug was in the fixture — sam had never been
    added — and the sentence that would have found it fastest was the one saying the ACL
    was absent.
14. **`QVERIFY2`'s reason is evaluated even when the assertion passes.** It is a function
    argument, so `qPrintable(failure->reason)` inside `QVERIFY2(!failure.has_value(), …)`
    dereferences an empty optional on the passing path and aborts. Compute the message first.
    Relatedly: a wait whose condition is *already true* at t=0 is not a wait — "wait until
    offline" passed before the connection was attempted.
15. **Split DDL with `Schema::applyDdl`, never on newlines.** A multi-line
    `CREATE TABLE … ) STRICT;` cannot survive a line-at-a-time split, and every run then
    fails with "incomplete input". `LocalStore` says there is one splitter on purpose; T-201
    wrote the second one anyway.
16. **Never range-for over an accessor that returns by value.** `conversation()` and
    `rendered()` hand back their containers by value, so iterating `pane->conversation()->participants`
    binds iterators into a temporary that is destroyed before the first iteration. It read freed
    stack and corrupted the heap, and the abort landed inside an unrelated `malloc` two steps
    later. Hold the value in a local first.
17. **A sleep is a bet about the machine.** `QTest::qWait(20)` for a 5 ms timer failed
    intermittently with the position unmoved — nothing about playback, everything about the
    scheduler. `QTRY_VERIFY_WITH_TIMEOUT` on the condition, then assert *what was asked for*
    rather than how long it took. Related: `QCoreApplication::processEvents` is not an event
    loop — it returns once the queue empties and never runs the dispatcher's timer wait, so a
    harness driven by it watches a perfectly good timer do nothing. Use a `QEventLoop`.
18. **A disabled widget still has to say why.** The greyed-out composer over an open wave read
    "Open a wave to add to it." A test asserting `isEnabled()` is green over that sentence, so
    assert *which* reason is given. Same shape as trap 1: the value can be right and the screen
    wrong.
19. **A mutation aimed at one of several identical guards proves nothing.** `onTick` checked the
    head both before and after incrementing, so weakening one comparison left the other standing
    and two single-site mutations reported NOTHING FAILED over a genuinely broken stop. Mutate
    every occurrence or none. And restoring a mutated file is not rebuilding it — the stale
    objects left ctest reporting failures that were not in the tree.
    **The general form is worse than the example:** a test that asserts "it was refused" is green
    over *any* refusal. T-204's first mutation — deleting the `event_id` check in
    `EventStore::ingestDelivered` — survived because the forged event's `history_hash` still
    described the pre-substitution body and the chain check caught it instead. Assert **which**
    guard fired, not merely that one did.
20. **`QVERIFY2`'s reason is evaluated even when the assertion passes** — see trap 14. T-204
    segfaulted on `historyBreakpoint(wave)->value` inside a passing assertion, in a test whose
    subject was a passing property.
21. **Snapshot a `wave.db` with `VACUUM INTO`, never `QFile::copy`.** `EventStore::open` sets
    `journal_mode = WAL`, so a copy taken while the host holds the file open is a copy of the
    *schema*: 4096 bytes, no rows in `event`. A fixture fault that read, for a moment, like a
    product defect.
22. **In an asynchronous test, connect the observers before the socket.** `LogCache::catchUp()`
    runs on `connectionStateChanged(Online)`, which fires *inside* `connectToHost()`, so the
    request and the host's answer are both done before `comeOnline()` returns. A `connect(...)`
    after it misses them and the wait times out on a client that is behaving perfectly.
23. **A lambda connected to `this` outlives the test.** The fixture is one object for the
    whole binary, and `refusedFrame` keeps firing. A slot that captures a stack `int` and
    connects it to `this` increments whatever later occupies that address. T-302's suite
    segfaulted in a later test because the spilled `this` sat where an earlier `refusals`
    had been. Connect to a `QObject` guard declared after the locals it captures.

24. **Delivered events must be contiguous.** `EventStore::ingestDelivered`
    verifies sequence and history hash; T-206 does not provide a gap-repair
    protocol. A client that misses history must catch up before applying later
    events, and a test must distinguish the guard that rejected bad input.
25. **SQL details are contracts.** `Bind.h::bindText` maps a null `QString` to
    SQL `NULL`; do not collapse it into an empty string. `CREATE TABLE IF NOT
    EXISTS` is not a migration. A SQLite `ON CONFLICT ... WHERE` condition
    controls the entire update, not just one column. Test migration and
    conflict paths against actual SQLite.
26. **Visibility precedes unread.** Pass the actor's ACL-limited visible
    sequence to `LocalStore::isUnreadIn`; do not calculate unread from events
    the actor was not authorized to see. `cacheAdvanced` is emitted after a
    successful fold, and `LogCache` seeds watched conversations lazily. Check
    a restart and a freshly subscribed client, not only a warm cache.
27. **Keep host and pending-state ownership clear.** The host assigns accepted
    revisions. On refusal or disconnect, a pending reply or edit is withdrawn
    from the optimistic view without creating a second canonical registry.
    The local editor must preserve unsent text and explain its state.

## The pinned engine and integration gate

Stage 4 uses collabtext Core as the pinned, gated candidate. The no-alpha-
migration scope and exact package SHA are recorded in the
[consumer adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) and
[T-406 plan](plans/2026-10-10-t406-collabtext-integration.md). Durable delta writes are enabled following the completed production projection,
identity, marker and two-client gates. Earlier plans describe the pre-cutover
restrictions; they do not disable the shipped implementation.

| Engine | Verdict |
|---|---|
| collabtext | **Adopted Stage-4 document engine.** The pinned public Core is behind Wave's `Document` adapter and required by app/server builds. Retained readers and T-405's consumer convergence gate protect durable history. |
| Automerge | Rejected — no affinity; aborts on a wrong-object resolve |
| yrs | Rejected — deleted referent relocates silently in 400/400 trials |
| Loro | Rejected — closest call; `abort()`s, and has no C bindings at all |

The 2026-10-04 reports do not decide the current candidate. ADR 0009 already
settled the anchor relocation policy. T-305's dated verdict is in ADR 0005;
T-406's independent event and marker fixtures now cover the binding contract.
T-407/T-408/T-404 own production projection, durable identity and reply-pin
gates. `ReplaceBody` remains a current operation and old replacement events
remain replayable through the retained translator; there is no v1 client
fallback or pre-adoption alpha-store migration obligation (ADR 0014).

## Getting oriented in the code

```text
src/
├── core/          wavecore — the seven seams and the vocabulary types
│   ├── include/wave/   public headers (Types, Position, Operation, Event, …)
│   └── src/            implementations
├── store/         wavestore — the event log, the reducer, LocalTransport
├── shell/         waveshell — MainWindow and the three panes. No Wave::Store
├── app/           the `wave` executable: main.cpp and nothing else
└── tests/         tst_seams, tst_seam_independence, tst_eventlog, tst_foundation,
                   tst_shell, tst_store_source, tst_mainwindow
```

`src/core/README.md` states the seam rules in one place. Read it before adding
anything that crosses a boundary.

Start with `src/tests/tst_eventlog.cpp`. It is the specification made executable,
together with `tst_foundation.cpp`. The latter covers multiple conversations,
process boundaries, schema upgrades, inversion variants and SQL failure recovery.
Then read `tst_shell.cpp` for how the GUI is expected to behave and
`tst_store_source.cpp` for the read side over a real log. Counts describe coverage; they
establish nothing about the unbuilt network or CRDT layers.
