# TASKLIST

The work queue. Flat, ordered, one line per task. Status lives here and nowhere
else — no other file records what is done.

**Conventions**

- `[ ]` open · `[~]` in progress (claim it, put your name in the PR description)
  · `[x]` done and merged
- **Never delete a task.** Mark it `[x]`, or `[-]` cancelled with a one-line
  reason. The history is the point.
- One task per commit where practical. If a task needs a design decision first,
  that decision is an ADR in `docs/adr/` **before** the first line of code.
- A task is done when its **Done when** clause is objectively true — usually a
  command that runs and a thing you can click.
- If a task turns out to be wrong, do not silently skip it. Add a note under it
  and file the replacement.

**Source of truth for ordering:** `ROADMAP.md`. If this list and the roadmap
disagree, the roadmap is right; fix this file.

---

## Stage 0 — Wave 0.1: protocol and schema

- [x] **T-001 — Draft the Wave 0.1 operation set.** **Done 2026-10-04.**
  6–8 operation types in `docs/specs/0001-wave-0.1-protocol.md`. Starting set:
  `CreateConversation`, `AddParticipant`, `RemoveParticipant`, `RenameConversation`,
  `CreateBlock`, `ReplaceBody`, `DeleteBlock`, `AttachBlock` (reply anchoring).
  For **each** operation state: preconditions, effect, **invertibility**, replay
  semantics, and the sequence numbers it depends on.
  *Done when:* a reader could implement both a client and a server from the doc
  without asking a question it does not answer, and every operation has an
  explicit invertibility verdict.
  *Blocks:* T-002, T-003, and all of stage 1.

- [x] **T-002 — Design the SQLite schema.** **Done 2026-10-04**; every statement extracted and executed against sqlite3 3.53.4, which found three errors reading would not have.
  `docs/specs/0002-wave-0.1-sqlite-schema.md`. Tables for conversations,
  participants, events (append-only), blocks, anchors, and read state. Constraints
  and indexes called out. The event log must be sufficient to reconstruct visible
  state, with snapshots as an optimisation — not the source of truth.
  *Done when:* DDL plus a written statement of which columns are provisional and
  which migration each one implies later (CRDT at stage 4, federation at stage 7).

- [x] **T-003 — Write the interfaces that must not change.** **Done 2026-10-04.**
  `WaveTransport`, `Document`, `FederationAdapter` — headers plus a paragraph each
  on what may and may not appear behind them. `LocalTransport` and a trivial local
  `Document` as the only implementations.
  *Done when:* the conversation-model code can be written against these headers
  without naming a transport, and stage 1 compiles against them.
  *Why it matters:* the transport leaking upward is the failure mode ADR 0002
  exists to prevent. Cheap now, a rewrite later.

- [x] **T-004 — State the evolution path explicitly.** **Done 2026-10-04.**
  `docs/specs/0003-wave-0.1-evolution-path.md` — operation by operation, what
  changes when CRDT deltas arrive at stage 4 and XMPP federation at stage 7, with
  the data-model breaks that must *not* happen, plus the seven-question audit the
  stage-gate review runs.
  *Done when:* a reviewer can point at each later stage and say which stage-0
  decision constrains it. **Done 2026-10-04.** Note it also fixed a dangling link:
  the protocol spec referenced this file before it existed.

- [x] **T-005 — Scaffold the Qt project.** **Done 2026-10-04.**
  CMake presets (`dev`, `release`), C++20, Qt 6.11, KDE Frameworks 6, `AGENTS.md`
  conventions honoured: `i18n()` for user-visible strings, `QIcon::fromTheme()`
  for icons, `KStandardAction` where applicable. Dev builds isolated by config/data
  dir and `[Dev]` window title.
  *Done when:* `cmake --preset dev && cmake --build --preset dev -j 10` builds an
  empty window.

- [x] **T-006 — Seed the event log and replay engine.** **Done 2026-10-04: 40 cases, none skipped.** Rebuild byte-identical, §7.1 atomicity and idempotency, all seven inversions, and §9.1 verification including an undecodable payload.
  Append-only event store, monotonic sequence assignment, and `replayTo(seq)`.
  Snapshots as a cache over replay, not a replacement for it.
  *Done when:* a test writes N events, replays to each `k ≤ N`, and asserts the
  reconstructed state matches the state at the moment event `k` was applied.

- [x] **T-007 — Make the rest of the reference corpus digestible.** **Done 2026-10-04** for the load-bearing digests; XEP-0334 deferred to the stage-7 plan.
  Distil `reference/wave-specs/convspec.rst`, `wavespec.rst`,
  `client-server-protocol.rst` and the XMPP XEPs into
  `docs/reference-notes/`. `wave-model.md` and `why-not-ot.md` are done; these are
  not. Each note is a digest with our terms marked, not a summary.
  *Done when:* an agent can read the note instead of the 44 KB source and still
  build the right thing.

**Stage 0 gate:** ✅ passed 2026-10-04. The specs are implementable by someone who
is not us: 8 operations, 13 tables across two databases, a closed
validate-independently/commit-all-or-nothing batch rule, invertibility stated and
implemented for all eight operations, and an evolution path that says what each
later stage may and may not change.

## Foundation repair — before stage 1

- [x] **T-008 — Repair stage-0 foundations and reconcile the contracts.** **Done 2026-10-05.**
  Fix conversation isolation, projection recovery, submission identity, batch
  outcomes, inversion, cycle detection and store linkage; add regression tests.
  Align specs with the seams and document stage-4 compatibility gates.
  *Done when:* dev and release build, all tests pass without skips, old logs
  survive schema repair, and multi-conversation/restart scenarios are covered.
  *Evidence:* 7/7 ctest targets; event-log 40 + foundation 31 QtTest results,
  none skipped; dev/release builds; documented 13-table DDL and inbox query executed.
  ADR 0006 records ownership, retained batch results and compatibility gates.

## Stage 1 — The fake Wave

- [x] **T-101 — Three-pane shell.** **Done 2026-10-05.** Navigation/search left,
  conversation list and inbox middle, open conversation right. Read-only over empty
  state. ADR 0007 adds `ConversationSource` as a fourth seam, so the shell reads
  through `EmptyConversationSource` rather than through `EventStore`, and
  `waveshell` deliberately does not link `Wave::Store`.
  *Done when:* the window opens with three panes over `ConversationSource`
  (ADR 0007); `EmptyConversationSource` renders an honest empty state with no
  mock conversation; selection, search and inbox filtering are exercised end to
  end through a synthetic source; the seam guard covers the read side.
  *Evidence:* 8/8 ctest targets; shell 26 + mainwindow 6 QtTest results, none
  skipped; dev/release builds; `--self-test` and an offscreen grab of the real
  window inspected. Nothing was rendered at this point — T-103 does the blocks and
  T-104 creates them.
- [x] **T-102 — Block model and local store.** **Done 2026-10-05.**
  Conversations, participants, blocks, anchors, read state — T-002's schema, with
  all writes going through the event log. `LocalStore` holds `local.db` and §6's
  monotonic `last_seen_event_seq`; `StoreConversationSource` reads projections and
  answers `unread`/`markRead` behind ADR 0007's seam. `main.cpp` opens both stores
  and takes its identity from `WAVE_ACTOR`. No writes originate in the UI yet —
  T-104 adds them.
  *Done when:* the wave list is real history, read state is per-actor and monotonic,
  a non-participant sees nothing at all, and the shell has no storage link.
  *Evidence:* 9/9 ctest targets; store-source 26 + shell 30 QtTest results, none
  skipped; dev/release builds; `--self-test` exits 0 with an actor and 2 without;
  an offscreen grab of the real window against a seeded store was inspected.
- [x] **T-103 — Read and render a conversation.** **Done 2026-10-05.**
  Manifest-plus-blocks rendering. `ConversationBody` draws every block as a flat
  sibling row and carries nesting depth as a number, so a reply is indentation and
  never a nested widget — a test walks the widget tree to prove it.
  *Done when:* blocks render in manifest order, replies indent under their anchor,
  a reply survives text inserted above its anchor and deletion of that anchor, and
  a deleted block is struck through but keeps its id.
  *Evidence:* shell 40 QtTest results, none skipped; 9/9 ctest; dev/release builds;
  an offscreen grab of the real window against a seeded log was inspected.
- [x] **T-104 — Create a contribution.** **Done 2026-10-05.**
  Append a block at the end of the root thread. `ConversationWriter` (wavecore)
  assembles the operation; `ConversationComposer` is the input; the pane renders the
  block *before* the host answers and withdraws it if the host refuses.
  *Done when:* Enter sends, a rejection keeps the text and says why, and no block is
  left on screen that the log never heard about.
  *Evidence:* shell 58 QtTest results, none skipped; 9/9 ctest; dev/release builds;
  a contribution composed through the real window was read back out of the seeded log
  and an offscreen grab inspected.
- [x] **T-105 — Edit an existing block.** **Done 2026-10-05.**
  Click any block, edit it. `ReplaceBody(expected_revision, body)`. The editor opens
  *in place* and the pane owns the revision, because `expected_revision` is what the
  user was shown and only the pane knows which read produced it.
  *Done when:* Enter commits, Escape abandons without sending, a stale revision is
  reported rather than silently dropped, and a tombstone offers no editor at all.
  *Evidence:* shell 69 QtTest results, none skipped; 9/9 ctest; dev/release builds.
- [x] **T-106 — Inline replies anchored to block ids.** **Done 2026-10-05.**
  A Reply affordance on every live block opens an editor in that block's own thread.
  `ConversationWriter::commitReply` takes an anchor and a body and has **no position
  parameter to misuse**; the optimistic copy is rendered as a thread anchored to the
  same block, so it lands in the right place by construction.
  *Done when:* inserting text before the anchor block does not detach the reply.
  *Evidence:* shell 78 QtTest results, none skipped; 9/9 ctest; dev/release builds; a
  reply composed through the real UI was read back out of `wave.db` as event 7
  anchored to a block id, with no offset anywhere in the payload.
- [x] **T-107 — Delete a block, softly.** **Done 2026-10-05.**
  Every live block carries a Delete affordance; a tombstone carries Restore instead and
  never both. `ConversationWriter::setDeleted(conversation, block, bool)` is §4.8's
  boolean setter and nothing else — the tombstone is an id and a flag, so "delete" here
  cannot mean the content is gone even by mistake. Anchored replies are untouched.
  *Done when:* deleting a block leaves every reply anchored to it in place, readable.
  *Evidence:* shell 87 QtTest results, store-source 31, none skipped; 9/9 ctest; dev and
  release builds; Delete clicked on a real window against a real `wave.db` and read back
  struck through with its reply indented beneath it.
  *Found by the real store, not a fixture:* the reader dropped a thread with no live
  blocks, which removed an anchor whose replies still named it. Fixed in
  `StoreConversationSource` — a tombstone something anchors to is still returned.
- [x] **T-108 — Participant management.** **Done 2026-10-05.**
  One row per participant with a Remove, plus a field and an Add. `ConversationWriter::
  addParticipant(conversation, participant, role)` and `removeParticipant(conversation,
  participant)` send §4.3 and §4.4. New `ParticipantBar`, a shell widget that knows
  **membership and nothing else**.
  *Done when:* both operations arrive in the log as §4.3/§4.4 carrying nothing else, and a
  refusal is reported rather than swallowed.
  *Evidence:* shell 119 QtTest results, none skipped; 9/9 ctest; dev/release builds; an
  address typed into the real field and added with the real button, and a Remove clicked,
  reading back as `conversation.add_participant {"participant": "ada@waves.local", "role":
  "participant"}` and `conversation.remove_participant {"participant": "sam@waves.local"}`.
  *Found by the real window:* the add row was never deleted on rebuild, so each re-read
  stacked another one and Add could never be enabled. See decisions-archive.
- [-] **T-109 — Playback slider.** Cancelled 2026-10-05 by ADR 0008. A slider
  wired from the widget would replay by reaching past `ConversationSource`.
  Replaced by **T-117**: the same document, cut at a sequence, through the source.
  Semantic playback remains T-805, and it changes the step function on that control.
- [-] **T-110 — Read state as `last_seen_event_seq`.** Cancelled 2026-10-05 as
  specified. Storage and monotonicity landed with T-102, and an edit already marks
  a conversation unread in the store tests. The task's product rule was "opening
  advances the cursor," which made the Inbox drop the wave you had just chosen.
  Replaced by **T-116**: unread stays paint, Done archives. The other-user case
  from this task's done-when is T-116's.
- [x] **T-111 — Rename a conversation.** **Done 2026-10-05.**
  Click the title to edit it in place; Enter sends §4.2's `conversation.rename`, Escape
  sends nothing. Optimistic like every other local action, and it moves the name in the
  header *and* in the wave list.
  Trivial, and it is the cheapest possible proof that non-message activity counts.
  *Done when:* a title that is not content still changes everywhere it is shown, and
  renaming touches no block.
  *Evidence:* shell 98 QtTest results, none skipped; 9/9 ctest; dev/release builds; the
  title clicked and renamed on a real window against a real `wave.db`, arriving as
  `conversation.rename { "title": … }` — no block id, no offset, no revision.

**Found by using the running application, after the tasks above were marked done:**

- **Opening an unread wave from the Inbox closed it.** `markRead` (§6, correct) cleared the
  unread flag, the list rebuilt under the Inbox filter, `endResetModel` invalidated the view's
  current index, and `currentChanged` read "no selection" as "the user deselected" and closed
  the right pane. You had to click the wave twice — the second click worked only because it had
  by then left the Inbox. A list is a view; "not in these rows" is not "not in the source", and
  only the second one means the wave is gone. §3.1 is what makes the source the right thing to
  ask: a wave this actor was removed from is absent from `conversations()`, and that *is* a
  genuine close. Fixed in `ConversationListPane::stillExists`; three tests, all failing at
  `6cb5ff1`.
- **Row height is measured at `body->width()`** rather than predicted from the row's width
  minus its siblings. Not a bug fix — nothing was clipping — but the prediction was never
  guaranteed to match what the layout grants, and it varied with the indent and with which
  buttons a row carries. It removes four lines and the `getContentsMargins` ordering trap.

- [x] **T-112 — Create a wave, and insert a paragraph at an intent.** **Done 2026-10-05.**
  `ConversationWriter::createConversation` and `insertInThread`. No new operation.
  `appendToRoot` stays the tail append that names no neighbour. `appendReply` stays
  how a thread is born. Plan: `docs/plans/2026-10-05-stage1-document-surface.md`.
  *Done when:* a test creates a wave through the writer and reads it back, and a
  second inserts after the first of two blocks and reads the new body between them.
  A missing neighbour is a refusal.
  *Evidence:* `createsAConversationThroughTheWriter`, `insertsAParagraphBetweenTwoBlocks`,
  `refusesAnInsertThatNamesAMissingNeighbour`. The middle-paragraph test fails if the
  intent is dropped and the block is appended instead.
- [x] **T-113 — The open wave is a document.** **Done 2026-10-05.**
  Paragraph flow, in-flow edit and insert, hover chrome, collapsible reply threads.
  The docked composer and the always-visible Reply and Delete buttons go away.
  Replies stay flat siblings. An open editor survives a change that is not its answer.
  *Done when:* three paragraphs, the middle one inserted between the others, a reply
  under it, and an in-place edit of the first, all through the real window against a
  real `wave.db`.
  *Evidence:* `insertBelowPlacesTheParagraphAfterThatBlock` (fails if the insert is
  appended), `rowChromeStaysHiddenUntilTheRowIsRevealed`,
  `anOpenEditSurvivesAChangeToAnotherBlock`, `aReplyThreadCollapsesToACountAndExpandsAgain`.
  Shell 126. A throwaway harness against a real `wave.db` inserted the middle
  paragraph, replied under it, and edited the first through `MainWindow`.
- [x] **T-114 — Face strip.** **Done 2026-10-05.** `ParticipantBar` is one horizontal row
  of chips: local part on the chip, full address on hover, the same `participantColor` the
  paragraph gutter uses as a painted swatch. Add is a chip opening a popover, not a
  permanent field. Remove lives in the chip's menu, offered for every address in the
  capability list — the last owner included — and the pane reports the refusal. The widget
  still takes `QStringList`s. No roles.
  *Done when:* an add from the real window is `conversation.add_participant` in the
  log, and removing the last owner is a reported refusal with the participant still
  present.
  *Evidence:* `typingAnAddressIntoTheAddEditorAndSubmittingSendsIt` and
  `theRemoveInAChipMenuSendsRemoveParticipant` drive the real gesture; the last-owner case
  is `theRemoveIsOfferedOnTheLastOwnerBecauseTheWidgetCannotKnowBetter`. Shell 139 +
  store-source 35 QtTest results, none skipped; 9/9 ctest; dev/release builds. A throwaway
  harness against a real `wave.db` clicked the real add chip, typed into the real popover
  and clicked the real Add button, reading back event 6 as
  `conversation.add_participant {"participant": "ada@waves.local", "role": "participant"}`,
  and read the refused removal of the last owner back as *no event at all* with
  `clinton@waves.local` still `owner`. Two offscreen grabs inspected.
  *Found by running it twice:* the strip **reshuffled on every launch**. See decisions-archive.
- [x] **T-115 — Digest list.** **Done 2026-10-05.** `ConversationSummary` carries a
  `ConversationDigest`: the newest event **this actor may see**, its author, and a
  bounded excerpt. Computed in `StoreConversationSource` in one query for the page, with the
  per-conversation §3.1 ceiling bound. `ConversationRow` lays a row out as a value —
  wrapped title, participant swatches, digest in the author's colour — and
  `ConversationListDelegate` paints it. `uniformItemSizes` is off; unread is weight.
  Search still narrows by title, not by digest (that is T-802).
  *Done when:* editing an old paragraph changes that line, and a second actor who
  has not caught up sees it as unread. The list is not a column of bare titles.
  *Evidence:* `anEditOfAnOldParagraphChangesTheDigestLine` edits block 0 of 3 and
  asserts the digest moves to it and the conversation goes unread again;
  `theDigestIsBoundedByWhatTheSecondActorMaySee` puts two conversations at different
  ceilings and checks neither leaks. `aRowShowsTheTitleAndTheDigestAndNotJustTheTitle`
  asserts the row's height exceeds one line of text — a delegate that computed a
  digest and never painted it would fail on geometry alone.
  `theDigestIsActuallyPaintedInTheActorsColour` paints into an image and scans the digest
  band for the actor's colour. Shell 153 + store-source 45, none skipped; 9/9 ctest;
  dev/release builds. A throwaway harness against a real `wave.db` put four waves on
  screen with four different digest kinds and read back four row heights of 57/42/42/27.
  *Found by the tests:* §4.2's empty title could not be stored at all — see the archive.
  *Found by the screenshot:* bold-only unread is very subtle at this font size. Look at
  it again when the gate is run.
- [x] **T-116 — Done archives; unread is paint.** **Done 2026-10-05.** Replaces T-110.
  Schema §2 amended first: `read_state.archived INTEGER NOT NULL DEFAULT 0`, and §3.3's
  inbox query no longer filters on unread. `LocalStore::open` now *gates* on
  `user_version` instead of stamping it — version 1 is migrated with `ALTER TABLE ADD
  COLUMN` (cursors kept), a newer version is refused rather than downgraded.
  `ConversationSource::markDone` files a wave away and advances the cursor in one
  statement; the Inbox filter is `!archived`; **opening writes nothing**. A Done button in
  the wave header travels as a signal to `MainWindow`, so the pane still holds no source.
  *Done when:* two actors, one log, and the real window's Done button is what
  removed the wave from the Inbox.
  *Evidence:* `anUntitledDeviceMigratesFromStorageVersionOne` writes a v1 `local.db` with
  two cursors by raw SQL and reads them back after the migration;
  `aFiledWaveIsStillUnreadWhenSomebodyEditsIt` is the independence claim in one test;
  `doneIsMonotonicAndIdempotent`; `openingAConversationWritesNoReadState`.
  `aWaveThatLeavesTheInboxByFilingIsStillOpenAndStillReadable` presses the real button.
  Shell 155 + store-source 54, none skipped; 9/9 ctest; dev/release builds.
  A throwaway harness opened a real `wave.db` beside a real **v1** `local.db` carrying a
  cursor at 5: `user_version` went 1 → 2, the cursor survived, Done wrote one row with
  `archived=1, cursor=4`, and the log gained no event. Opening added no row at all.
  *Found by the tests:* a stale Done silently dropped the archive — see the archive.
- [x] **T-117 — Playback through the source.** **Done 2026-10-05.** Replaces T-109.
  `ConversationSource::conversation(id, upTo)` returns the same view cut at a sequence.
  `PlaybackBar` gives play, pause and a scrubber; `MainWindow` asks the source and
  `ConversationPane` renders one way, so there is no second document.
  *Done when, verified against a real `wave.db`:* a scrubber at seq 3 of 4 showed
  `We should use XMPP.` and the head showed the seq-4 rewrite of it; the document,
  Done, the face strip and the composer were all closed at 3 and open at 4; an edit
  attempted at 3 reached nothing and the log still held exactly four events.
  *Found by the mutation pass:* the fold ignored the actor's `visible_seq` and
  disclosed a private paragraph — see the archive. Also fixed: `m_atHead` was computed
  below the face strip that read it; the composer greeted a reader looking at the past
  with "Open a wave to add to it."; and a 20 ms sleep for a 5 ms timer made a test
  fail intermittently.

**Stage 1 gate: PASSED 2026-10-05.** Run as written, one window, offline, against a real
`wave.db` — 24 checks over the seven steps, and clean under AddressSanitizer. All seven pass;
the transcript and what each step proved is in the archive. The three-pane form of T-101–T-111
never passed it and is gone.
**Next: T-201.** Stage 2 is the same UI over a server, and the plan assumes this gate.

## Stage 2 — Actual chat, same UI

- [x] **T-201 — Server skeleton and auth.** **Done 2026-10-05.**
  `waveserver`, a fourth target, linking `Wave::Store` — the server owns the canonical log
  and writes the same `EventStore` the client replays, so there is one implementation of the
  canonical encoding rather than two that must agree byte for byte. `UserStore` holds users,
  Argon2id hashes and sessions in **`server.db`, a different file from the log**; tokens are
  32 random bytes stored only as `SHA-256`. `ConversationRegistry` holds **no table at all**
  and derives the list from the log's events. 18 tests, and five mutations of the security
  properties are each caught by at least one of them.
  *Found by driving the real binary:* the DDL splitter I wrote on the first try could not
  survive a multi-line `CREATE TABLE` — see the archive.
- [x] **T-202 — `WebSocketTransport`.** **Done 2026-10-05.**
  Second implementation of T-003's interface. If this task requires touching the
  conversation model, the interface is wrong — fix T-003 first.
  *Done so far:* `wavewire`, the frame codec. Eleven frames, a closed set, and an
  unknown type decodes to nothing rather than to a guess. An operation and an event
  ride the wire as the **exact bytes `Canonical::payloadBytes` produced**, inside a JSON
  string so nothing re-encodes them; the receiver rebuilds the operation, recomputes
  `Canonical::eventId`, and **refuses the frame if it disagrees with the `event_id` that
  came with it**. A submit carries `batchContentHash` so §7.1's dedupe works across a
  process boundary. 45 tests, including one that alters a body and asserts refusal; removing
  the id check is caught by two of them.
  *Now done too:* `Wire::WebSocketTransport` — the second implementation of T-003's interface,
  with the server's `Server::SocketServer` on the other end. 12 tests over a real localhost
  connection: login, token reconnect with no password, a frame before the envelope refused and
  the connection closed, two clients sharing one conversation, a subscribe that backfills, an
  offline submit answered rather than dropped, and a wrong history hash answered with a mismatch
  and **no events**. The last test compares the delivered events to the committed ones as
  canonical bytes, so the wire is a view of the log rather than a second history.
  *Found by the two-client test:* the delivery cursor was one map for the whole server, so the
  first subscriber consumed a conversation's history and the second was told it was empty.
- [x] **T-203 — Server-side revision assignment.** **Done 2026-10-05.**
  Mostly a statement plus tests, because the mechanism already existed: the projection
  increments `revision` and `applyBatch` is transactional. What stage 2 needed and stage 1
  had no reason to say is now pinned — a `ReplaceBody` payload **cannot** carry a chosen
  revision (§4.6 has no field for one), an invented `expected_revision` is `StaleRevision`
  rather than accommodated, two clients editing **different** blocks both succeed because
  the conflict unit is the block, two editing the **same** block produce exactly one
  `Applied` and one told `Rejected`, and the counter is strictly increasing across an
  inversion rather than merely non-decreasing.
  *Found by the two-client test:* sam was **refused** rather than rejected, because he was
  never a participant — §3.1 working correctly and my fixture wrong. That located a real
  gap next to it, and corrected a wrong claim in the docs: `SocketServer` checks **hosting
  only** on the read path, so an authenticated non-member can pull any conversation the
  server holds. That is T-206, recorded rather than fixed here.
- [x] **T-204 — Optimistic local application.** **Done 2026-10-06.**
  Local edits render immediately and send immediately. Never block the UI on the server.
  *Done:* `EventStore::ingestDelivered` — the door a **client** uses to store the host's log
  without assigning anything, which is what "the client's store is a cache" means. It verifies
  `event_id`, contiguity, `prev_hash` and `history_hash` against its own bytes, writes nothing
  unless all of it holds, and treats a repeat as §7.1 success rather than corruption. Seven
  tests, including a rewritten body, a forked chain, an unreproducible hash and a mixed batch.
  *Found by them, in my own new code:* five of six refusal paths returned without rolling back,
  so a **refused** ingest wrote its rows anyway — Qt commits an open transaction when the
  connection closes. Every refusal now goes through one `refuse()`.
  *Done 2026-10-06:* the optimistic path over a real async socket with a real window, the
  catch-up wiring, and `main.cpp`'s transport choice. `Wave::LogCache` (`src/store/`) is the
  client's read model: it owns the connection and the per-conversation projections, ingests
  delivered events through `ingestDelivered`, and emits `cacheAdvanced` **after** folding.
  `LocalTransport` folds through a shared cache (optional second ctor arg, defaulting to a
  private one, so no stage-1 call site changed) and keeps `projectionFor()`/`connection()` as
  forwards. `StoreConversationSource` now takes `LogCache *` + `WaveTransport *` and no longer
  names `LocalTransport` at all. `main.cpp` takes `--server <ws url>` (or `WAVE_SERVER`) and
  `WAVE_PASSWORD`; without them it is the stage-1 offline path.
  *New suite:* `tst_optimistic` (9 tests) — a real `MainWindow` over a real `WebSocketTransport`
  against a real `SocketServer`, with a real client cache. The first claim is asserted the only
  honest way: the gesture is synthesised, the event loop is **not** turned, and the pane is
  inspected synchronously, so nothing has had a chance to answer.
  *Mutation pass, 7 mutations, all caught:* dropping the `event_id` check in `ingestDelivered`;
  storing without folding; `watch()` not remembering; an offline submit silently dropped;
  `judge()` calling a host error `Applied`; `judge()` asserting on `Failed` (the crash that was
  there all along); `cacheAdvanced` emitted before the fold.
  *Gate, run 2026-10-06:* two `MainWindow`s against `wave-server listen` and one real `wave.db`.
  Clinton wrote, sam edited that paragraph, sam wrote, clinton replied under sam's paragraph.
  Both windows showed the same three blocks. A second process over the same caches printed the
  same transcript, including face-strip order `clinton, sam` from chip x-coordinates. Host and
  both caches held the same six `event_id`s. `tst_optimistic` (9) was clean under ASan.
  *Found by that gate:* an accepted reply stayed on the sender's screen beside the committed
  copy, because `onSubmissionResolved` withdrew root contributions and returned when that list
  was empty. It now withdraws replies too, and a late refusal reopens the reply editor on the
  same anchor. `pendingCount()` counts both.
  *Settled by T-206:* `WaveTransport` says a `seq` gap is legal (§2, an ACL-filtered event), and
  `ingestDelivered` refuses one. The host does not filter single events out of a member's log.
  A current member is sent the whole contiguous history. A non-member is sent nothing. No gap
  is produced, and the cache keeps refusing one.
  *Found by T-204, filed as T-207:* `SocketServer::handleSubscribe` backfills **without quoting a
  history hash**, so a forked client re-downloads the whole conversation on every reconnect and
  discards it, rather than being told once that the two ends disagree. It fails closed, so it is
  not a disclosure — but it is silent and it is wasted bandwidth.
- [x] **T-205 — Conflict handling.** **Done 2026-10-06.**
  Stale `expected_revision` → reject and reload, or show the conflict. Crude is
  fine. Notifying the user is not optional.
  *Done:* the pane remembers the edit and does not render it. `StaleRevision` tells
  the user and puts their text back in the editor, aimed at the revision the view
  holds now. If the winning edit has not folded yet, the next re-read adopts that
  revision once. An edit that is still being typed keeps the revision it was opened
  with. A late rejection is reported; one that arrives while another wave is open is
  shown when its wave comes back. A rejection that is not a stale revision leaves
  the host's paragraph and does not reopen the editor.
- [x] **T-206 — Server-side ACL enforcement.** **Done 2026-10-06.**
  A user not in the participant set receives nothing. This is the first place the
  security property is actually testable — see T-601.
  *Done:* `EventStore::actorMayRead` is the predicate (`left_seq IS NULL`, any role).
  `handleRequest` asks it before the history-hash check. `handleSubscribe` uses it for
  both "not held" and "not a member", so the refusal is one frame. A subscriber who is
  removed is dropped from delivery and sent nothing further; their next explicit read is
  refused. A reader may read. The log a member receives stays contiguous, so
  `ingestDelivered` still refuses a gap and is not asked to store a chain it cannot check.
- [x] **T-207 — A client learns which conversations it is in.** **Done 2026-10-06.**
  Filed by T-204. The closed frame set had no "which conversations am I in", so a client
  could not discover a conversation it had never heard of.
  *Done:* the host sends `membership` with the session and again when the set changes.
  Ids only. `LogCache` replaces its watch list from that frame and asks. A fresh client
  with an empty cache receives the log without anyone handing it an id.
  *Done:* `subscribe` quotes `after_seq` and the history hash, the same pair `request`
  does. A mismatch is the mismatch frame, no events, and no subscription. A forked
  cache is told once and is not sent a backlog it would only discard.

**Stage 2 gate: PASSED 2026-10-06.** Two windows, one shared conversation, edits both ways,
against a real `wave.db`, driven twice and diffed. The transcript is in the archive. T-205,
the gate's crude conflict, is done. T-206 and T-207 are done. Stage 2's queue is
empty. Stage 3 passed its gate on 2026-10-10; T-301–T-304 are done. Next open
task is T-406, the stage-4 protocol and compatibility specification.

## Stage 3 — Live typing illusion

- [x] **T-301 — Decide the anchor relocation policy.**
  *Done 2026-10-06, ADR 0009.* A within-block position names an anchor node in
  the block body. A shift that keeps that identity is `ResolvedOffset`. Losing
  the node is `AnchorStatus::Detached`: the thread renders on the block, the
  token stays in the log, and the thread is not deleted. An unreadable token
  stays `Stale`. A missing block stays `Gone`. No offset hint, no relocation
  operation, one thread per block. `WholeDocumentDocument` does not return
  `Detached`, because it cannot see a node. §5.2 matches.

- [x] **T-302 — Ephemeral `draft-preview` transport.**
  *Done 2026-10-06.* `publishDraft` / `withdrawDraft` on `WaveTransport`, four
  frames (`publish_draft`, `withdraw_draft`, `draft`, `draft_withdrawn`), §9.4.
  The host relays to other subscribers and writes nothing. The first preview
  in a quiet window goes at once; the rest of that block from that actor
  collapse to the latest text inside 100 ms. A withdraw is immediate. A
  session ending withdraws what was shown. A non-member is refused. The
  publisher is not echoed. `LocalTransport` has nobody else to tell, and it
  does not write.
- [x] **T-303 — Remote draft rendering.**
  Connect the local block editor to `WaveTransport` draft publication through
  the Core boundary; paint received text, caret and authenticated editor name
  beside the committed block. Keep received state ephemeral and clear it on
  withdraw, revision change, navigation and disconnect. Follow the
  [stage-3 plan](docs/plans/2026-10-10-stage3-live-typing.md).
  *Done when:* a two-window run visibly shows the provisional edit before an
  event exists, and focused GUI/socket tests cover display and cleanup.
  *Done 2026-10-10:* the editor publishes through `ConversationWriter`; remote
  previews render beside committed blocks with name and UTF-16 caret. Withdraw,
  revision change, navigation, playback, disconnect, concurrent editors and
  oversized text are handled. `tst_shell` and a real two-client
  `tst_optimistic` path passed; 13/13 ctest targets passed, and both window
  captures were inspected. The host log did not advance while typing.
- [x] **T-304 — Commit on pause.**
  Pause or blur submits one ordinary `ReplaceBody` event for a typing burst;
  preserve text and caret while the host replies, serialize in-flight edits,
  and keep the T-205 conflict path. Follow the
  [stage-3 plan](docs/plans/2026-10-10-stage3-live-typing.md).
  *Done when:* pause, blur, Enter, Escape, continued typing, stale revision and
  disconnect pass focused tests, and the two-client stage-3 gate shows one
  durable event per pause burst.
  *Done 2026-10-10:* a 750 ms idle interval and blur submit `ReplaceBody`;
  the editor keeps text and caret while awaiting the host. A second burst
  waits for the accepted revision; stale/offline answers retain text and report
  the problem. Enter during a flight finishes after the final answer; Escape
  cannot reverse an accepted event. Focused tests and the real two-client gate
  passed, including a fresh client and a non-member. 13/13 ctest targets pass.
- [x] **T-305 — Re-evaluate the engine against the collabtext reply.** **Done 2026-10-11.**
  Evaluate the delivered `collabtext-adoption-2026-10-11` snapshot, resolved to
  `0d21670896d02dda3dc44d18d37f9657935333ed`, through relocated installed
  Core. Follow the [adoption review](docs/plans/2026-10-11-collabtext-consumer-adoption.md):
  Wave void marker, deterministic old-log/replacement replay, retained operation
  reader and undo capability are explicit probes, not inferred library features.
  Record blockers with exact reproductions; request additive public APIs where
  necessary. Do not substitute strict character attachment for ADR 0009's marker.

  *Done when:* ADR 0005 has a dated engine verdict with the pinned SHA and
  Wave-specific evidence. **Evidence:** relocated installed Core consumer,
  1/1 probe passed; see `docs/reference-notes/reports/2026-10-11-collabtext-consumer-probe.md`.
  The synthetic replay, strict-attachment and candidate-codec limits are stated
  there; T-407/T-408/T-404 retain production EventStore, durable identity and
  marker-pin gates.

**Stage 3 gate: PASSED 2026-10-10.** Two real clients watched each other type
before commit; each pause appended one ordinary durable edit, both caches
converged, and a fresh client showed only the committed body. A third,
non-member client received no preview or history. Window captures and host
event counts were inspected; see the stage-3 plan's completion footer.

## Stage 4 — CRDT

- [x] **T-406 — Specify and prove stage-4 compatibility before integration.** **Done 2026-10-11.**
  Amend the protocol for `block.apply_delta` with preconditions, host admission,
  effect, explicit invertibility verdict, canonical bytes and replay. Settle
  neutral `Document` edit/session APIs, legacy-event conversion, host-only
  `ReplaceBody` conversion, producer/device identity, the first reply's atomic
  marker plus thread position, pin projection, undo semantics, and protocol
  version/fallback boundaries. Fix formatting in Stage 4 as typed document
  state; T-409 owns its span semantics and implementation. Add an ADR for new
  model choices.
  Follow `docs/specs/0003-wave-0.1-evolution-path.md` §2 and the
  [integration plan](docs/plans/2026-10-10-t406-collabtext-integration.md).
  *Done when:* two independent implementations could validate and replay the
  amended event, including old logs, without engine types in the protocol; the
  reader/marker choices have executable fixtures.
  *Completed evidence:* pinned candidate `ffe9875ee35a525f422eff3c1aaee2841f55d962`
  (0.2.0-alpha.3); ADRs 0010–0011 and protocol §§4.9–10.1 bind the event,
  reply, identity and version rules. Python and the installed public-API C++
  consumer verify a mixed v1/v2 event chain; two fresh consumers replay the
  first-reply CTBO/0003 update and resolve its CTPT/2 token. Literal CTBO/0002,
  CTBO/0003 and CTPT/2 fixtures pass, as do the v1 negotiation wire tests. The
  full Wave suite passed 13/13. Pre-adoption alpha stores/packages have no
  migration contract. Production allocator, admission, projection and pin
  tests remain in T-407/T-408/T-401/T-404.
- [x] **T-407 — Put `Document` on the real projection path.**
  `WholeDocumentDocument` currently appears only in tests. Make the server,
  client cache, rebuild and historical cut apply bodies through the neutral
  `Document` path while retaining the pure structural fold and disposable read
  projection. Do this before introducing collabtext.
  *Done when:* the existing stage-2 two-client gate, old-log replay and two
  playback cuts behave identically, and a test fails if the production path
  bypasses `Document`. *Blocks:* T-401.
  Implementation: [T-407 plan](docs/plans/2026-10-11-t407-document-projection.md).
  Evidence: accepted insert/replacement events use the owned document projector;
  source reads obtain body text from it; SQL rollback restores it; old-log rebuild,
  two historical cuts, the two-client socket/optimistic gates and all 13 CTest
  targets pass.
- [x] **T-408 — Pin the engine package and archival reader.** **Done 2026-10-11.**
  Use installed `CollabText::Core` behind an adapter target, with no private
  headers. Prove a retained reader or supported translation for every operation
  encoding Wave will write; a `wpos1:` or delta wrapper alone is insufficient.
  Test deterministic conversion of representative old logs on two fresh
  replicas, durable producer counters and explicit stream/epoch scope.
  *Done when:* independent consumer compilation, golden readers for every
  adopted writer format, replay after restart, and a rerun of those fixtures
  against each replacement candidate pass. No migration from pre-adoption alpha
  stores is required. *Blocks:* durable delta admission.
  Implementation: [T-408 plan](docs/plans/2026-10-11-t408-collabtext-reader-and-producers.md).
  Evidence: pinned installed consumer fixtures pass; deterministic legacy
  translation survives EventStore reopen; SQLite producer scope, restart,
  concurrency and exhaustion tests pass; opt-in 15/15 and default-off 13/13
  CTest suites pass.
- [x] **T-401 — `Document` backed by `collabtext`.** **Done 2026-10-11.**
  One public text-engine facade per block, inside a Wave-owned adapter. Keep
  block order and threading in the manifest. The adapter materializes bodies
  for `ConversationSource`, runs in a disposable playback projection, maps
  typed apply outcomes, and retains deterministic conversion for old
  `ReplaceBody` history. T-403 converts new accepted replacements once and
  records their exact update bytes.
  *Done when:* reopened Wave 0.1 logs retain event ids/hashes and produce the
  same visible bodies in server projection, client cache and playback; local
  UTF-16 edits return opaque updates and accepted update results are typed
  through `Document`. *Blocks:* T-403.
  Evidence: EventStore restart, cache head, ConversationSource head/playback and
  disposable cuts use separate CollabText documents with unchanged event ids and
  hashes. Local UTF-16 edits, applied/duplicate/deferred/rejected/unsupported
  outcomes, malformed wrappers and stable legacy replacements pass; opt-in 16/16,
  default-off 13/13, release build and offscreen application smoke pass.
- [-] **T-402 — Block order as `IdList`.** Cancelled by ADR 0006: the manifest
  owns order; concurrent body editing does not require a structural CRDT.
- [x] **T-403 — Admit and project block text deltas.** **Done 2026-10-11.**
  Implement the neutral local edit path, optimistic overlay, host ACL and trial
  apply, canonical append, wire relay, cache fold and typed failure handling.
  Convert an accepted `ReplaceBody` into one durable update and store its exact
  bytes in the canonical event. Use collabtext's public `CrdtEngine`, not
  private `Buffer` headers. A deferred or rejected engine operation is never
  acknowledged as an accepted Wave event.
  *Done when:* valid deltas are admitted only after ACL and disposable trial
  apply; accepted replacements carry one exact durable update; cache, playback
  and source projections reconstruct the same content; malformed, deferred and
  rejected updates never append. The negotiated real-window delta gate belongs
  to T-405 after T-410 enables protocol v2 for every consumer.
  Implementation: [T-403 plan](docs/plans/2026-10-11-t403-durable-text-delta-admission.md).
  *Evidence:* `tst_collabtext_document` covers concurrent text updates, ACL
  refusal before payload inspection, malformed wrappers, producer claim binding,
  host conversion, exact-byte cache/playback replay, and cache/source reads;
  `tst_socket` and `tst_optimistic` cover the existing socket and window
  consumers. Full dev CTest 16/16 and release build pass. They do not claim
  protocol-v2 `apply_delta` edits through real windows; that is T-405's gate.
- [x] **T-404 — Put reply marker identities inside blocks.** **Done 2026-10-11.**
  The first reply event atomically creates ADR 0009's void marker and the thread
  position. Persist the position in the derived thread projection; register its
  durable pin from the accepted Wave event. Do not use an ordinary character as
  the marker or release its pin when the block is tombstoned.
  *Done when:* adjacent backspace/delete preserves the marker; a range deletion
  of the marker yields `Detached`, an insertion before it remains resolved,
  restart/undo/playback preserve the original token, and a wrong block is stale
  or gone rather than a fabricated offset.
  *Evidence:* full marker adapter flow, actor-local undo persisted and restored
  through `local.db` restart, adjacent backspace/delete, insertion-before,
  wrong-block rejection, accepted reply tombstone plus marker detachment, and
  before/after playback cuts pass in `tst_collabtext_document`; local snapshot
  restart and schema-v4 checks pass in `tst_store_source`. Full 16/16 CTest.
- [x] **T-409 — Implement typed formatting over shared text.** **Done 2026-10-11.**
  ADR 0015 binds identity-bounded span IDs, CTPT/1 endpoints, overlap and
  insertion/deletion behavior without adding a tenth operation. Implement the
  typed `format` mutation inside `block.apply_delta`, serialization, projection
  and replay behind `Document`.
  Plan: [T-409 inline formatting](docs/plans/2026-10-11-t409-inline-formatting.md).
  *Done when:* simultaneous text/format edits, undo and historical playback
  agree on typed nodes across two clients.
  *Evidence:* strict format payload/wire fixtures; host trial admission and
  producer-claim exclusion for format-only events; scoped endpoint validation,
  overlap arbitration, edge/interior insertion, Unicode, lost-referent collapse,
  same-id undo/restore, and both text/format arrival orders in
  `tst_collabtext_document`; source head/historical cuts and second-cache replay
  agree; typed Qt rendering fixture passes. Full dev CTest 16/16 and release
  build pass.
- [x] **T-410 — Cut all consumers over to protocol 2 together.** **Done 2026-10-11.**
  Require protocol 2 and the CollabText-backed `Document` in every app/server build.
  Require `wdlt1` and `wpos2` at the authenticated handshake, including token
  reconnects; remove v1 fallback and pre-adoption alpha migration obligations.
  Keep `ReplaceBody` and retained CollabText readers under ADR 0014.
  *Done when:* fresh server and clients negotiate v2 on login/reconnect,
  incomplete capabilities are rejected, real socket clients exchange edits,
  and cache replay matches host event IDs/history hashes. No v1-only consumer
  or pre-adoption alpha store is part of the release contract; simultaneous
  delta convergence through two windows is T-405.
  Implementation: [T-410 plan](docs/plans/2026-10-11-t410-protocol-v2-cutover.md).
  *Evidence:* `tst_socket` verifies v2 selection with `wdlt1`, reconnect
  negotiation and rejection of missing `wpos2`; `tst_optimistic` verifies
  real-client edits, fresh-client replay, and host/cache event IDs and hashes.
  Dev CTest passes 16/16; release config/build pass with the pinned package.
- [x] **T-405 — Stage-4 concurrent-edit and convergence gate.** **Done 2026-10-11.**
  Two real clients, same block, simultaneous edits in both arrival orders;
  both survive restart and playback. Include mixed operations,
  rejected/deferred batches, ACLs, reply markers, Unicode offsets, historical
  cuts and crash prefixes. Run the real window
  twice, with matching canonical histories and replayed outcomes.
  *Done when:* the stage-4 deliverable and adopted reader obligations are
  demonstrated with executable evidence, including a real-window delta path.
  Implementation: [T-405 plan](docs/plans/2026-10-11-t405-stage4-consumer-gate.md).
  *Evidence:* `tst_optimistic` drives Unicode edits from two real windows against
  one cached prefix in both host arrival orders; both `block.apply_delta` events
  survive, both windows converge, a fresh client replays identical event IDs and
  hashes, playback returns the pre-edit body, and reopened EventStore projection
  reconstructs the merged body and historical cut. `tst_collabtext_document`
  covers ACL-before-payload, deferred/rejected no-append, marker identity and
  detach, typed formatting, undo, host trial and independent cache/playback
  replay; `tst_eventlog` covers crash prefixes. Dev CTest passes 16/16 and the
  required-package release configure/build pass.

**Stage 4 gate:** ✅ passed 2026-10-11. Simultaneous edits to one paragraph
both land after store reopen; adopted history, replies and playback still work.
No physical CRDT
reclamation or offline outgoing queue is claimed by this gate.

## Stage 5 — Local-first

- [x] **T-500 — Specify offline queue and snapshot recovery.**
  Before implementation, decide durable producer identity/counters, queue
  acknowledgements, host rejection, ACL changes, snapshot frontier and crash
  recovery under the [stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md).
  *Done when:* [ADR 0016](docs/adr/0016-offline-queue-and-snapshot-frontier.md)
  and protocol/storage specs bind every decision; the sequencing plan names the
  executable interruption fixtures each implementation task must add; existing
  producer reservation and duplicate-batch fixtures pass. T-501–T-505 can be
  implemented without inventing new semantics.
- [x] **T-501 — Snapshot cache.**
  Complete conversation snapshots locally. A cache over replay, never a source of
  truth. *Done when:* a cold offline client opens the last verified frontier,
  and a corrupt/stale snapshot rebuilds from accepted events. Evidence:
  `conversationSnapshotIsActorScopedAndRebuiltWhenCorruptOrStale` exercises a
  cold source with no transport, actor scope, corruption fallback, and a stale
  frontier; full CTest passes 16/16 and the release build passes.
- [x] **T-502 — Outgoing operation queue.**
  *Done when:* pending edits and reserved counters survive process death; a
  duplicate send or ack cannot create a second accepted event. Evidence:
  actor-scoped v6 durable batch queue is installed below `WaveTransport`,
  immutable operation values and producer reservation survive a fresh
  `LocalStore`, enqueue/receipt write failures remain retryable, conflicting
  receipts fail closed, and duplicate ack leaves host sequence unchanged;
  full CTest passes 16/16 and release build passes.
- [x] **T-504 — Offline read.**
  Opening a conversation never touches the network. *Done when:* the real
  window opens cached content with the network unavailable and labels pending
  changes honestly. Sequencing plan places this cache-only window gate before
  T-503's reconnect sender. Evidence: a real WebSocket-backed window opened
  accepted cached content while disconnected, durably queued an edit, then a
  fresh window reopened without connecting and showed the accepted content plus
  the queued count. Full dev CTest passed 17/17 with loopback enabled; release
  configure/build and `git diff --check` passed.
- [x] **T-503 — Reconnect and merge.** **Done 2026-10-12.**
  Reconnect authenticated clients automatically after a transient socket loss.
  On every session, catch up the currently authorized accepted prefix before
  retrying exact queued batches; serialize dependent batches per conversation
  and stop that chain on an unresolved or terminal result. *Done when:*
  catch-up precedes upload under ADRs 0016–0017, a cache mismatch never uploads, and
  two independently edited real clients converge after an outage and process
  restart with identical accepted history. Evidence: automatic reconnect
  reauthenticates after host restart; the real two-client restart test proves
  catch-up reached seq 4 before exact queued retry and both clients replay the
  same five accepted event ids, hashes and payloads. A stale-cache mismatch
  leaves the queued batch intact and host history unchanged. Full offscreen dev
  CTest passed 17/17 with loopback enabled; release configure/build and
  `git diff --check` passed. Implementation: [T-503 plan](docs/plans/2026-10-12-t503-reconnect-and-merge.md).
- [x] **T-505 — Interruption tests.** **Done 2026-10-13.**
  Kill the network mid-edit, reconnect, assert no lost writes. *Done when:*
  queue commit failure/recovery, lost acknowledgement, server rejection, revoked
  membership and two offline writers recovering after restart are covered against
  a real host and two clients. Evidence: the queue insert failure leaves no row
  and does not submit; abrupt child exit after the committed queue transaction
  recovers the same batch; a dropped acknowledgement retries after restart with
  no duplicate event; two offline clients restart, merge and replay identical
  host history; revoked membership leaves work pending without upload; terminal
  rejection and refusal block dependent batches. Existing
  `ingestRefusesAGapAndWritesNothing` covers missing-event fail-closed behavior.
  Full offscreen dev CTest passed 17/17 with loopback enabled; release
  configure/build and `git diff --check` passed. Implementation: [T-505 plan](docs/plans/2026-10-12-t505-interruption-tests.md).

## Stage 6 — Sub-conversations

- [x] **T-600 — Specify private-object lifecycle and visibility.** **Done 2026-10-13.**
  Settle creation, parent anchor, deletion, invitations, listing, local cache,
  read/relay ACL and invertibility per the
  [stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md). The existing
  `conversation.create.anchor` field is reserved for this stage; the contract
  and wire fixtures are in the [T-600 plan](docs/plans/2026-10-13-t600-private-object-lifecycle.md).
  *Done when:* an ADR/spec and wire-level fixtures make T-601–T-603 bounded.
  Evidence: ADR 0018 and protocol §4.1.1 bind one-level same-host children,
  atomic create-plus-invite, independent ACLs, anchor identity/lifecycle,
  no-delete semantics, revocation limits and replay/read behavior. The normative
  [wire vectors](docs/specs/fixtures/0001-stage6-private-subconversation.json)
  define membership, denied reads and revocation; `tst_wire` verifies the exact
  canonical anchored-create payload round-trips. No new operation or alpha
  migration is required. Full offscreen CTest passed 17/17, release
  configure/build and `git diff --check` passed.
- [x] **T-601 — `SubConversation` as its own ACL-protected object.** **Done 2026-10-13.**
  Not a hidden block. Create and initial invitations commit atomically; the child
  has its own participant set, event log and ACL. The server must never transmit
  content or the child id to a non-participant.
  *Done when:* a test asserts a non-participant's wire traffic contains no bytes
  of the sub-conversation — not that the client merely failed to render it.
  Evidence: host admission requires current parent writer membership, same-host
  root parent, a live block and a recognized or detached position identity;
  child creation and invitations commit in one batch. The raw-socket test proves
  Carol receives only parent membership and the same ID-free `refused` bytes for
  child history, subscribe, draft and submit probes; child-only Bob cannot read
  the parent, and an invalid invite leaves no child. Socket target 26/26, full
  offscreen CTest 17/17, release configure/build and `git diff --check` passed.
- [x] **T-602 — Anchor rendering in the parent.** **Done 2026-10-13.**
  *Done when:* an actor who may read both parent and child can follow the anchor;
  a parent-only reader cannot infer the child id or content.
  Evidence: child links are derived only from the actor's current conversation
  membership, attached to the anchor block, and rederived even when a parent
  snapshot exists; links survive tombstoning. A parent-only source and real
  socket client receive no child id or content, while Alice follows the link to
  the child in the real window. Full dev CTest 17/17 and release build passed.
- [x] **T-603 — Participant-set divergence.** **Done 2026-10-13.**
  Parent and sub-conversation participants differ legitimately.
  *Done when:* Alice/Bob's private reply is absent from Carol's rendered view
  and actual wire traffic across reconnect and playback.
  Evidence: raw socket captures prove Carol's membership, parent history and
  subscription after token reconnect contain no child id/title/body; guessed
  child routes are constant refusals. Bob's child membership excludes the
  parent, and his parent-history request is refused without parent content.
  Alice/Bob/Carol real windows prove both read boundaries and Carol's head plus
  historical playback cuts render no child link or content. Full dev CTest
  17/17, release configure/build, and `git diff --check` passed. Search is
  deferred to T-802 because no search capability exists.

## Stage 7 — Federation

- [x] **T-700 — Specify home authority and provider catch-up.** **Done 2026-10-13.**
  Settle identity, trust, invitation, invalidation, history frontiers, gaps,
  idempotency and private-object isolation per the
  [stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md).
  *Done when:* binding spec/ADR and provider fixtures define T-701–T-706.
  Spec 0004 and ADR 0019 bind canonical identities, default-deny provider
  trust, committed invitations, home-only admission/sequencing, authenticated
  provider service vs XMPP roles, complete verified replica frontiers, gap
  repair, idempotent forwarding, outage/revocation and private-child isolation.
  Fixture 0002 gives vectors for each implementation task. Removed the
  nonexistent local-ID migration obligation and corrected T-705's obsolete
  `XmppTransport` route. `jq empty`, relative-link validation and
  `git diff --check` passed.
- [x] **T-701 — `uuid@host` conversation ids.** **Done 2026-10-13.**
  *Done when:* every newly persisted conversation id is canonical and host-
  qualified. The home-only acceptance/anti-impersonation guarantee is T-702,
  where authenticated server identity is available. There is no legacy-ID
  migration or resolution obligation because Wave has no install base or
  retained user data. `canonicalProviderDomain` now normalizes
  case/U-labels and rejects malformed DNS names, IP literals and trailing-dot
  aliases; `ConversationWriter` uses it before creating a 128-bit random id,
  and canonical storage validation rejects noncanonical persisted authorities.
  Focused IDN/canonicalization test, full dev CTest 17/17, release configure/
  build and `git diff --check` passed.
- [x] **T-702 — Home provider authority.** **Done 2026-10-13.**
  The socket server has one canonical `WAVE_HOST` home (default `waves.local`),
  requires authenticated actors to belong to it, refuses startup if the store
  contains another provider's conversation, and checks home ownership before
  submission, history, subscriptions, or draft relay. A regression proves a
  foreign-home create leaves no conversation and foreign history is refused.
  Authenticated provider forwarding and home-issued event bytes/sequences are
  T-705; no relay route exists yet. Focused authority test, full dev CTest 17/17,
  release configure/build and `git diff --check` passed.
- [x] **T-703 — XMPP identity, discovery, presence, invitations.** **Done 2026-10-13.**
  *Done when:* two independently configured provider identities authenticate,
  discover the Wave service bound to the home domain, exchange advisory
  presence, and deliver a targeted invitation only after the home admission
  commits. Refusal, default-deny trust and revocation paths pass, and the notice
  carries no title, history, event or credential. `tst_provider_federation`
  runs two independent QXmpp providers through S2S dialback, bare-account
  service discovery, trusted presence and a bodyless targeted invitation;
  eight consecutive runs passed. `tst_socket::aRemoteInvitationRequiresCurrentProviderTrust`
  proves trust is checked before canonical admission, and the host emits the
  notice only from the accepted-batch path. Pinned QXmpp patches fix accepted
  S2S socket attachment and valid resource-qualified responses to bare-JID IQs;
  see the T-703 plan and dependency builder.
- [x] **T-704 — Invalidation and catch-up.** **Done 2026-10-13.**
  Committed invalidations trigger verified history fetches; startup, reconnect,
  periodic inventory, stale/duplicate notices, and outage recovery all converge
  from the durable frontier without notices advancing state. Evidence is in the
  [T-706 plan](docs/plans/2026-10-13-t706-cross-provider-replication.md).
- [x] **T-705 — Provider service transport.** **Done 2026-10-13.**
  Authenticated Wave service route for provider membership, history and submit;
  XMPP remains identity/discovery/invitation/invalidation only (ADR 0019).
  *Done when:* neutral service tests pass for the provider route, the home is
  the sole canonical writer, and no substrate type reaches the conversation
  model. The server-side mTLS listener now serves inventory, verified history
  pages, and idempotent forwarding through `EventStore`/`LocalTransport`. Its
  typed consumer client pins the discovered home identity and validates history
  pages before returning them. Live tests cover all routes, duplicate receipts
  and trust revocation; full dev CTest 19/19, release configure/build and
  `git diff --check` passed. Two-provider recovery belongs to T-706.
- [x] **T-706 — Cross-provider replication.** **Done 2026-10-13.**
  *Done when:* T-704's binding-spec startup/reconnect/periodic catch-up and
  notice-triggered fetch are driven by a consumer over a durable replica;
  two independent providers converge after concurrent edits, restart and link
  outage; retries preserve actor, batch id and operation bytes; replicas advance
  only over verified contiguous pages; private-child membership stays isolated;
  and a third unauthorized provider gets no history or write path. The full
  consumer, ACL and restart evidence is recorded in the
  [T-706 plan](docs/plans/2026-10-13-t706-cross-provider-replication.md).
- [-] **T-707 — Revisit Matrix.** Cancelled 2026-10-13: the project strategy
  has not shifted toward shortest-path-to-federated-deployment. If that premise
  changes, create a new ADR and task rather than keeping this dormant queue item.

## Stage 8 — The extravagant things

- [x] **T-800 — Specify selected typed extensions and their gates.** **Done 2026-10-13.**
  Choose the order and define payload, ACL, replay, inversion and compatibility
  for each selected feature under the
  [stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md) and binding
  [stage-8 spec](docs/specs/0005-stage8-typed-extensions.md). Contract work is
  tracked in the [T-800 plan](docs/plans/2026-10-13-t800-stage8-contracts.md).
  *Done when:* each selected T-801–T-805 has a binding spec and an executable
  end-to-end gate contract naming its CTest target, scope and failure cases.
  Spec 0005 binds all five in roadmap order, including exact typed payloads,
  ACL, replay/inversion, and the coordinated protocol-3 upgrade boundary.
  [ADR 0020](docs/adr/0020-stage8-typed-extension-boundaries.md) binds the
  cross-feature model decision.
- [x] **T-801 — Attachments as typed document nodes.**
  *Done:* the `tst_attachments` transport gate covers validated fixture vectors,
  immutable bytes and tamper detection, user upload/download ACLs, replay and
  restart, soft deletion, and orphan collection; provider federation and mTLS
  tests cover remote transfer and revocation. All 21 dev CTest targets and the
  release build pass. The implementation is recorded in the [T-801 plan](docs/plans/2026-10-13-t801-attachments.md)
  and [ADR 0021](docs/adr/0021-attachment-transfer-seam.md).
- [x] **T-802 — Search over reconstructed state and event history.**
  *Done when:* rebuilt index results agree with accepted history and respect
  the same visibility boundary as conversation reads. The implementation path
  is in the [T-802 plan](docs/plans/2026-10-13-t802-search.md), with the separate
  read seam bound by [ADR 0022](docs/adr/0022-conversation-search-seam.md).
  Done 2026-10-13: `tst_search` covers restart, replica catch-up, and revocation
  at the page disclosure boundary; shell and authenticated socket searches pass.
- [x] **T-803 — Robots as authorised participants.** **Done 2026-10-13.**
  Authenticated `robot_hello` credentials bind a host-derived actor to explicit
  conversation and operation allowlists. Submission-time checks compose with
  ordinary membership/role authorization; rotation and live-socket revocation
  are immediate. See [ADR 0024](docs/adr/0024-robot-credential-sessions.md)
  and the [T-803 plan](docs/plans/2026-10-13-t803-robots.md). Evidence: all 23
  dev CTest targets and the release build pass.
- [x] **T-804 — Gadgets as typed embedded documents.** **Done 2026-10-13.**
  The registered `checklist/v1` node uses ordinary revision-checked whole-body
  replacement and renders through native checkboxes. Unknown historical nodes
  retain their exact body string and render as non-editable unsupported content;
  unknown writes are refused. See [spec 0005 §6](docs/specs/0005-stage8-typed-extensions.md#6-t-804--gadgets),
  [ADR 0020](docs/adr/0020-stage8-typed-extension-boundaries.md), and the
  [T-804 plan](docs/plans/2026-10-13-t804-gadgets.md). Evidence: all 24 dev
  CTest targets and the release build pass.
- [x] **T-805 — Semantic playback.** **Done 2026-10-13.**
  `ConversationSource` finds the next authorized edit, contribution or
  participant change; the shell exposes all three actions and renders each
  result through ordinary historical playback. `tst_semantic_playback` covers
  head fallback, replay equality, index rebuild, private-child ACL separation,
  revocation and control signals. See [ADR 0025](docs/adr/0025-semantic-playback-read-seam.md)
  and the [T-805 plan](docs/plans/2026-10-13-t805-semantic-playback.md).
  Evidence: all 25 dev CTest targets and the release build pass.
- [x] **T-806 — Coordinate the Stage-8 protocol-3 release and demo.**
  **Done 2026-10-13.** Ship protocol 3 as the coordinated client/provider
  boundary, then prove the selected extensions together in one shared
  conversation. Protocol-2-only peers are refused before membership or content.
  See the
  [T-806 plan](docs/plans/2026-10-13-t806-stage8-release-demo.md).
  *Done when:* a protocol-3 two-client demo exercises attachment transfer and
  replay, current/history search, scoped robot contribution, checklist update,
  and semantic navigation in the same shared conversation; private-child data
  stays hidden from the parent-only reader; the restart replay gate preserves
  the accepted document; protocol-2-only auth receives no membership; dev and
  release gates pass. Evidence: `protocolThreeStageEightSharedConsumerWorkflow`
  covers the live two-client path, robot, checklist, semantic navigation,
  current/history search, attachment transfer/replay and private-child search
  isolation; the attachment restart test verifies durable replay; socket and
  provider-service tests verify early protocol-2 refusal. Full dev CTest 25/25
  and release configure/build pass.

---

## Housekeeping

- [x] **T-901 — Register the repo.**
  Done 2026-10-04: `~/dev/bootstrap-laptop.sh`, `~/dev/laptop-setup.md`, both
  copied to `~/Sync/`. Private repo `github.com/clintonthegeek/wave`, SSH remote.
- [x] **T-902 — First dogfood session.** **Done 2026-10-11.**
  Used the current two-client application to collaborate on collabtext
  integration notes, recorded accepted-event and pause-edit latency, and filed
  defects and follow-up tasks in the
  [dogfood report](docs/reference-notes/reports/2026-10-11-dogfood.md).
- [x] **T-903 — Keep `docs/PROJECT-STATE.md` under ~30 lines.**
  Done 2026-10-10: short current index; durable traps live in `ONBOARDING.md`,
  decisions in the archive and detailed routes in plans. Keep it short on each
  handoff instead of appending a session history.
- [x] **T-904 — Make the next-stage documentation executable for a fresh agent.**
  Done 2026-10-10: one authority/reading order, a concrete T-303/T-304 plan,
  explicit acceptance checks and a current-state index. Historical handoffs
  and reports are labeled as dated evidence.

- [x] **T-905 — Review the delivered collabtext adoption path.**
  Done 2026-10-11: read the consumer handoff at its resolved adoption SHA;
  reconcile the current stage-4 plan with completed stage 3, installed Core's
  lifecycle/undo limits and upstream's actual-consumer merge gate. Record the
  starting pin, ownership, coordinate policy and acceptance route in the
  [adoption review](docs/plans/2026-10-11-collabtext-consumer-adoption.md).
  Documentation review only: at review time T-305 and the Stage-4 gates were
  open. Since then T-406 through T-410 and the real-client cutover gates have
  completed; see their task evidence and the Stage-4 pass in ROADMAP.md.

- [x] **T-906 — Create a conversation from the client.**
  Give a fresh user a visible way to create a named conversation through
  `ConversationWriter`; keep the host authoritative and support local and
  WebSocket modes. *Done when:* a user can create a conversation from an empty
  client, see it in that client's list, and a second authorized client receives
  it through membership/catch-up without fixture seeding. Done 2026-10-11: the
  “New Wave” flow submits through the writer, uses `WAVE_HOST` (development
  default `waves.local`), reports immediate and deferred outcomes, and is covered
  by a two-client socket integration test with an initially empty account.
- [x] **T-907 — Clarify local-cache and server status.**
  The status bar called a WebSocket client's local cache a `local event log`,
  obscuring the server's canonical ownership. State the transport and connection
  status accurately while keeping cache diagnostics available. *Done when:*
  local and WebSocket modes are clearly distinguishable, connect, disconnect
  and reconnect are represented honestly, and status rendering does not branch
  the conversation model on transport type. Done 2026-10-11: status uses the
  shared transport state signal, labels local authority versus WebSocket state,
  and identifies the source's data as a local cache; real-client reconnect and
  shell transition tests pass.

- [x] **T-908 — Deliver a runnable local demo kit and operator guide.**
  **Done 2026-10-13.**
  User-requested follow-up after Stage 8. Two independent local provider stacks,
  separate Qt client identities/caches, seeded public and private conversations,
  lifecycle commands and an honest walkthrough of GUI versus API features.
  *Done when:* one command opens both clients; headless verification proves
  cross-provider replication and an authenticated remote write; real windows
  render the seeded document and screenshots are inspected; restart preserves
  accepted state; dev tests and release build pass; guide and evidence are
  committed and pushed.
  Evidence: `scripts/demo.py verify` passed twice across provider restarts,
  including a Bob-authenticated contribution and CollabText edit from a fresh
  client cache, home/replica/client frontier convergence, and Carol membership
  exclusion. `start --capture --carol` produced three inspected, authenticated
  real-window captures; the fresh Alice capture is in `docs/images/local-demo.png`.
  The demo exposed and repaired persisted-replica listener startup, header
  spacing and clipped checklists; new restart/geometry assertions pass in the
  full 25/25 dev CTest run. Dev/release configure/build pass. See the
  [plan](docs/plans/2026-10-13-t908-local-demo-kit.md),
  [walkthrough](docs/DEMO.md) and [scope guide](docs/WHAT-WE-BUILT.md).

- [x] **T-909 — Repair real paragraph gestures and remote deletion stability.**
  **Done 2026-10-13.**
  Reproduce the user's Alice click, hover reflow, and Bob crash after Carol
  deletes his reply. *Done when:* real text clicks open usable editors; hover
  actions do not narrow the paragraph; deleting a remote reply leaves all
  clients alive and converged, including active editor/hover cases; gesture
  regressions, required dev tests and release build pass; fixes are pushed.
  Evidence: the user's core identifies recursive hover visibility changes;
  real label-click and hover-width regressions pass. The isolated two-provider,
  three-window test types edits as Alice and Bob, adds replies as Bob, and
  deletes three as Carol, including one open in Bob's editor; accepted deletions
  converge and all clients stay online. It passes offscreen and on native XCB
  in Xvfb; the native capture is inspected. Authorized replica previews now
  drop without logging Bob out (protocol §9.4); unauthorized refusals remain.
  Shell 186/186, full required dev CTest 25/25 (108.61 s), dev/release builds pass.
  See the [plan](docs/plans/2026-10-13-t909-document-gestures.md).

- [x] **T-910 — Assess the delivered architecture and product gaps.** **Done 2026-10-13.**
  Produce a source-backed report covering actual capabilities, transport and
  identity boundaries, federation, groupware embedding, limitations and
  prioritized next steps; reconcile stale seam descriptions.
  *Done when:* the report distinguishes shipped UX, tested APIs, code-review
  risks and proposals, links its evidence, and is committed and pushed.
  *Evidence:* [source-backed review](docs/ARCHITECTURE-AND-PRODUCT-REVIEW.md)
  covers all requested directions, distinguishes verified behavior from two
  code-review follow-ups, and cites binding contracts and primary external
  documentation; local document links and `git diff --check` pass. No runtime
  behavior changed; T-909 remains the last behavioral baseline.

- [x] **T-911 — Adopt an executable product-completion roadmap.** **Done 2026-10-13.**
  Translate T-910 into ordered tasks, explicit prerequisites, acceptance evidence,
  user-testing checkpoints and decision-only work at the end.
  *Done when:* ROADMAP, this queue, current state and agent entry points agree;
  a fresh agent can select the next task and identify when to request deeper
  planning or user testing; links/order checks pass; changes are committed/pushed.
  *Evidence:* 27 open task cards across Stages 9–12 name dependencies, scope,
  acceptance and escalation; the shared execution plan supplies real-window and
  user/operator gates. Local links, task-ID uniqueness/order, stage mappings,
  current-state/AGENTS entry points and `git diff --check` pass. Documentation
  only; no feature task or user gate is claimed complete.

---

## Stage 9 — Complete trustworthy everyday workflows

**Execution contract:** [product-completion plan](docs/plans/2026-10-13-product-completion.md).
Read it before claiming any task below. These tasks are authorized implementation
within existing semantics; Stage 9 starts at T-1000. Historical tasks stay closed.
Each card names focused acceptance; the plan supplies shared build, real-window,
evidence and escalation requirements. Dependencies are mandatory, not suggestions.

- [x] **T-1000 — Reproduce and repair formatted-paragraph activation.** **Done 2026-10-13.**
  *Requires:* T-911. *Read:* T-909, T-910, `ConversationBody` rendering/event filter.
  Start with a real formatted block through the accepted writer/host path, not
  an invented view. Drive the text/viewport click, keyboard focus and selection.
  Resolve the label/browser-to-row event path without intercepting controls.
  *Done when:* plain and formatted paragraphs open usable editors through actual
  clicks; buttons and text selection follow the documented gesture; a regression
  fails on the old defect if reproduced. If no defect reproduces, retain a real
  gesture test and record exact evidence rather than inventing a fix.
  *Escalate:* only if click-versus-selection needs a product choice; prepare two
  working gesture examples and state the conflict before asking the user.
  *Evidence:* formatted activation failed before the fix in a shown `MainWindow`
  regression (the event filter stopped on the child `QTextBrowser`, and actual
  pointer events arrived on its unfiltered viewport). The handler now resolves
  through the enclosing row, distinguishes a short click from a text-selection
  drag, and leaves typed link clicks out of paragraph editing. Shell 188/188;
  three gesture regressions pass on native XCB and offscreen. The two-provider
  three-client integration appends and bold-formats a paragraph through Alice's
  authenticated writer, observes the host-accepted format on Alice/Bob/Carol,
  clicks it in Alice's window and cancels without another write. Required CTest
  passes 25/25; dev/release builds pass; native 1100x700 capture inspected at
  [formatted paragraph edit](docs/images/formatted-paragraph-edit.png). This
  suite needed loopback approval and a test-only redirect from the user's busy
  `::1:5269` S2S port to 45269; the running demo was left untouched. See the
  [task plan](docs/plans/2026-10-13-t1000-formatted-paragraph-activation.md).

  *Requires:* T-911. *Read:* T-909, T-910, `ConversationBody` rendering/event filter.
  Start with a real formatted block through the accepted writer/host path, not
  an invented view. Drive the text/viewport click, keyboard focus and selection.
  Resolve the label/browser-to-row event path without intercepting controls.
  *Done when:* plain and formatted paragraphs open usable editors through actual
  clicks; buttons and text selection follow the documented gesture; a regression
  fails on the old defect if reproduced. If no defect reproduces, retain a real
  gesture test and record exact evidence rather than inventing a fix.
  *Escalate:* only if click-versus-selection needs a product choice; prepare two
  working gesture examples and state the conflict before asking the user.

- [x] **T-1001 — Recover rejected and unsaved contributions.**
  *Requires:* T-1000. *Read:* ADR 0016, `ConversationPane::onSubmissionFailed`,
  queue settlement and reply/edit recovery.
  Drive an asynchronous rejected/refused root contribution, queue-persistence
  failure and a failed reply. Recover user-authored text in the existing local
  draft/conflict mechanism; retries require user action and a new batch identity.
  Never turn transient failure into a receipt or retry a rejected batch silently.
  *Done when:* a version-6 local database migrates without losing cursors,
  reservations, receipts or pending bytes; a user can inspect, edit/rebase, replace
  or discard terminal work after restart; each replacement has a fresh batch id
  and takes the source's logical queue position; after discard, every dependent
  batch remains recoverable in order and none uploads automatically; refusal
  reveals no remote detail; accepted history contains neither duplicates nor
  orphan replies; real-window tests cover late and restarted recovery.
  *Decision:* choice 2 accepted by the user on 2026-10-13. ADR 0027 and protocol
  §7.5 now bind replacement, discard and dependent-suffix behavior; schema v7 is
  the additive local migration. No further model choice is open.
  *Plan:* [rejected contribution recovery](docs/plans/2026-10-13-t1001-rejected-contribution-recovery.md).
  *Evidence:* v6-to-v7 migration preserves cursors, reservations, receipts and
  operation bytes; SQLite trigger failures prove replacement/discard transactions
  roll back and remain recoverable after reopen. A real MainWindow backed by the
  reopened LocalStore drives replacement and discard: replacement uses a fresh id,
  renders optimistically after durable linkage, preserves the block identity and
  accepts its dependent reply; discard keeps the dependent reply actionable and
  out of host history. Out-of-order root settlement and orphan-prevention tests
  pass. Dev/release builds and the full socket-enabled CTest suite pass 25/25.

- [x] **T-1002 — Prove typed content survives ordinary editing.** **Done 2026-10-14.**
  *Requires:* T-1001. *Read:* Stage-4 formatting plan, Document/BlockBody,
  protocol §4.5.3, spec 0005 and `ConversationWriter` text/typed paths.
  Exercise text beside emphasis, link, attachment and checklist nodes. Repair
  existing preservation paths; refuse an unsupported destructive edit visibly
  while retaining the user's draft. Do not flatten canonical typed content.
  *Done when:* accepted edit/restart/playback preserve unrelated nodes and marks;
  concurrent text edits converge; unsupported content remains exact and readable;
  the real editor shows a reason rather than silently dropping content.
  *Escalate:* a new format, engine encoding or formatting concurrency policy needs
  an ADR/spec/reader plan approved by the user; do not invent it to pass the test.
  *Plan:* [`docs/plans/2026-10-14-t1002-typed-content-editing.md`](docs/plans/2026-10-14-t1002-typed-content-editing.md).
  *Evidence:* the pre-fix real-window reproduction appended a destructive
  `text/plain` replacement for a typed block. ADR 0028 adds an explicit local
  capability for safe plain-text fallback; the real click/type/Enter test now
  proves refusal adds no event, preserves exact accepted body bytes, restores
  the draft with an explanation, and keeps attachment/checklist content visible.
  Snapshot cold reopen retains attachment/checklist fields. Two-client tests
  preserve bold/link marks in both arrival orders, replay, history cut and
  reopened event store. Native 1100×700 capture inspected at
  `docs/images/typed-content-edit-guard.png`; dev/release builds pass and
  socket-enabled full CTest passes 25/25.

- [x] **T-1003 — Make save, pending and cancel behavior explicit.**
  *Requires:* T-1002. *Read:* ADRs 0016–0017 and current pause-save behavior.
  Describe existing save states and implement accurate feedback for unsent,
  durably queued, accepted, retryable and rejected work. Explain Enter,
  Shift+Enter and Escape at the point of use; keep connection status separate.
  *Done when:* real pause/Enter/Escape, disconnect and rejection gestures agree
  with displayed state, retain text appropriately and never claim unsent text is
  durable. Document that Escape cannot undo an already accepted edit.
  *Escalate:* changing autosave timing semantics or introducing accepted-operation
  undo belongs to T-1302, not this task.
  *Plan:* [`docs/plans/2026-10-14-t1003-save-state-feedback.md`](docs/plans/2026-10-14-t1003-save-state-feedback.md).
  *Evidence:* ADR 0029 adds a payload-free, batch-correlated durability signal
  after local queue commit. Editors explain pause/blur autosave, Enter,
  Shift+Enter and Escape; visible states distinguish unsaved, locally durable,
  accepted and rejected edits while connectivity remains in the window footer.
  Rejection restores text in its editor and Escape explains already-submitted
  work can still complete. Offline-to-online two-window captures are in
  `docs/images/t1003-queued-save.png` and `docs/images/t1003-accepted-save.png`.
  Dev/release builds pass; full socket-enabled CTest passes 25/25.

- [x] **T-1004 — Complete attachment upload and download in the GUI.**
  *Requires:* T-1003. *Read:* ADR 0021, spec 0005 §3, T-801.
  Inject `AttachmentTransfer` at composition; add file selection, bounded upload,
  explicit referencing commit and download/save actions. Prefer a standalone
  attachment paragraph initially; do not replace adjacent typed content. Cancel
  and failure remain visible. Ask before overwriting a destination file; never
  auto-execute a download. No bytes or paths in canonical events.
  *Done when:* Alice selects a file, Bob saves identical bytes through his provider,
  reference/bytes survive restart and authorized playback, and revocation denies
  a new read. Cancel, oversize and transfer failure leave no accepted broken
  reference. Evidence includes native gestures and digest comparison.
  *Escalate:* streaming/resume or a larger size limit needs a new contract; keep
  the current bounded 25 MiB transfer for this task.
  *Plan:* [`docs/plans/2026-10-14-t1004-attachment-gui.md`](docs/plans/2026-10-14-t1004-attachment-gui.md).
  *Evidence:* The GUI uploads a bounded local file through the injected transfer
  seam, submits only typed metadata/reference in a standalone root block, and
  lets authorized readers save verified bytes atomically with native overwrite
  confirmation. A native Alice/Bob two-provider workflow compared SHA-256 and
  confirmed the event carried no path or bytes. Oversize, unavailable-transfer
  and failed-transfer tests leave no reference; existing provider attachment
  tests cover replay and revoked reads. Dev/release builds pass, shell tests pass
  194/194, focused GUI workflow passes 3/3 and full socket-enabled CTest passes
  25/25. Native capture: `docs/images/t1004-attachment-download.png`.

- [x] **T-1005 — Create and edit checklists without seed scripts.**
  *Requires:* T-1004. *Read:* spec 0005 §6 and T-804.
  Add a typed checklist creation flow and label/item add/rename/remove controls.
  Preserve item identities when renaming, use existing revision-checked typed
  replacements, and retain input on a stale revision. Do not add ordering or
  per-item CRDT semantics beyond the accepted schema.
  *Done when:* two users create/edit/toggle a checklist through the real window;
  stale replacement is explained with recoverable input; restart/replay and
  unrelated typed-node preservation pass. No direct store mutation from widgets.
  *Escalate:* assigning tasks, due dates or concurrent per-item merging is a new
  content contract, outside this checklist workflow.
  *Plan:* [`docs/plans/2026-10-14-t1005-checklist-creation-ui.md`](docs/plans/2026-10-14-t1005-checklist-creation-ui.md).
  *Evidence:* Native checklist dialog creates a typed root block; checklist
  controls add, rename and remove items while preserving ids on rename. Alice and
  Bob exercise create/edit/toggle through real provider-backed panes. A stale
  revision leaves canonical state unchanged and reopens with the attempted
  values; unrelated typed text, restart and historical playback are preserved.
  Dev/release builds and socket-enabled CTest 25/25 pass. Capture:
  `docs/images/t1005-checklist-editor.png`.

- [x] **T-1006 — Create and manage a private reply through the GUI.**
  *Requires:* T-1005. *Read:* ADR 0018, protocol §4.1.1, T-601–T-603.
  Add an explicit private-reply action on a live root block, participant selection
  and atomic child creation/invites. Use the parent's home even when invoked
  through a replica; show the exact selected audience, with no implied parent
  membership. Reuse child participant management and existing authorized links.
  If the writer lacks a neutral capability, specify it before adding it.
  *Done:* Alice creates a child with an outside-parent invitee through actual
  window gestures. The current membership set gates stale cached reads after
  removal. GUI and two-provider tests cover parent/child isolation, replay,
  reconnect and last-owner refusal; full dev CTest passes 25/25.
  *Escalate:* nested children, invite acceptance, cross-home children or a parent
  placeholder violate current policy and require a user-approved new ADR.
  *Plan:* [`docs/plans/2026-10-14-t1006-private-reply-ui.md`](docs/plans/2026-10-14-t1006-private-reply-ui.md).

- [x] **T-1007 — Connect and switch accounts without environment variables.**
  *Requires:* T-1006. *Read:* app composition root, credentials and cache ownership.
  Provide endpoint/address/password entry with explicit local mode and actionable
  connection/authentication feedback. For this first flow keep passwords in
  memory only; persist non-secret profile metadata. Isolate caches and producer
  state by account and server profile; do not merge or move existing demo data.
  Preserve CLI/env automation. Never write a password into logs or plain settings.
  *Done when:* an empty profile signs in to an existing account without shell setup;
  wrong password/offline endpoint is recoverable; profile restart opens its own
  cache; two accounts/endpoints never share private data or producer identities.
  **Verified:** empty-catalog GUI login to the demo Alice account; wrong-password
  recovery and correct-password retry; unreachable endpoint feedback; account
  switch/cancel/restart; separate profile `wave.db` roots and producer ids;
  legacy environment-mode data path; dev/release builds and full CTest 26/26.
  *Escalate:* account signup, remembered secrets, SSO or mapping one actor across
  providers needs a separate contract; no silent credential-store choice.
  *Plan:* [`docs/plans/2026-10-14-t1007-account-profiles.md`](docs/plans/2026-10-14-t1007-account-profiles.md).

- [x] **T-1008 — Complete keyboard, selection and layout access.** **Done 2026-10-14.**
  *Requires:* T-1007. *Read:* shell UI, T-909 and ONBOARDING traps.
  Make actions reachable through focus/keyboard, give meaningful accessible names,
  preserve a usable copy/select gesture, and repair narrow/high-DPI/long-paragraph
  layout issues. Preserve flat sibling rendering and stable thread identities.
  *Done when:* the Stage-9 workflows can be performed without hover-only controls;
  native captures at narrow and wide sizes show readable text and reachable actions;
  focus survives remote updates, and existing click/hover/delete regressions pass.
  Record platform/display settings; do not claim a full accessibility audit from
  object-name or label tests alone.
  *Escalate:* if a gesture choice remains ambiguous after working prototypes,
  prepare the alternatives for the Stage-9 user session.
  *Plan:* [`docs/plans/2026-10-14-t1008-keyboard-selection-layout.md`](docs/plans/2026-10-14-t1008-keyboard-selection-layout.md).
  *Evidence:* Enter edits a focused paragraph; Tab reveals and traverses its
  actions; the stable block regains focus after a source refresh. Existing
  formatted text selection/link, paragraph click/hover and remote deletion
  regressions pass. Native XCB captures at 760×700 and 1440×900 logical sizes
  and Qt scale 1.5 were inspected; the action row reflows to fit narrow panes.
  Dev/release builds and loopback-enabled CTest 26/26 pass. Capture environment
  and limitations are recorded in the plan; no full accessibility audit claimed.

- [x] **T-1009 — Run the Stage-9 user workflow gate.**
  *Requires:* T-1000–T-1008. *Read:* plan §Stage 9 gate.
  Prepare an isolated fresh-account walkthrough, builds, real-window automation,
  screenshots and a user test script; then ask the user to try the completed flow.
  Keep automation evidence and the user's observations separate.
  *Done when:* the user confirms the script works without seed scripts/developer
  intervention and blocking defects are repaired/retested. Record any accepted
  limitation explicitly; an absent user response leaves this task open.
  *Escalate:* this is a required hands-on checkpoint. Explain what to launch and
  what to try; do not substitute a green CTest run for the user's assessment.
  *Plan:* [`docs/plans/2026-10-14-t1009-stage9-user-gate.md`](docs/plans/2026-10-14-t1009-stage9-user-gate.md).
  *Prepared:* [`docs/STAGE-9-USER-TEST.md`](docs/STAGE-9-USER-TEST.md) and
  `python3 scripts/stage9.py` launch a fresh one-provider run with four CLI-created
  accounts, empty history and separate client profiles. The runner's password
  prompts, real `wave-server` startup, client launch, empty-log check, and
  offline/online restart were smoke-tested. Dev/release builds and loopback-
  enabled CTest 26/26 pass. The user tried the workflow at 1080×1920. Remote
  deletion passed; the checklist creator was found only after searching to the
  bottom; the private-reply entry point was not discoverable. Editing autosave
  propagates but loses the caret; Enter begins with the whole paragraph selected;
  helper text overlaps the editor in a narrow window. Hover actions disappear
  while crossing the gap to the action row. Step 8 exposed a Bob-only queue stall.
  Read-only inspection of the retained run found both client caches at the
  server's 21-event frontier, Alice's 12 batches applied, and Bob's one rejected
  batch followed by four pending batches. ADR 0027's queue barrier explains
  Bob's withheld work; Local → Recover saved work is too hidden to help the user
  find and resolve it. The session database has one conversation and the uploaded
  attachment; the privacy step was not completed. The gate stays open while
  T-1010 and T-1011 repair the reported blockers and the user reruns the affected
  checks. Live-edit attribution and the broader canvas/checklist-authoring
  direction are later discussion topics. On 2026-10-14 the user retested the
  repairs and passed the workflow. Accepted UX limitation: a private child is
  not visually marked as belonging to its parent except for the parent’s
  indicator that opens it; add clearer parent/child context to T-1301. This does
  not block the Stage-9 gate.

- [x] **T-1010 — Keep paragraph editing usable during updates and at narrow sizes.**
  *Requires:* T-1009 user evidence. *Read:* T-1008 plan and
  `ConversationBody::renderThreads`/`ConversationPane::renderBody`.
  Preserve the focused text editor, insertion caret and typing focus when
  accepted autosaves or remote events refresh the view. Opening an edit must not
  select the entire existing paragraph. Keep save status outside the editor's
  text area at narrow sizes. Keep paragraph actions visible while the pointer
  crosses from the paragraph to its action row; make keyboard-focused paragraph
  selection visually clear. Keep the flat sibling rendering and stable block
  identities.
  *Done when:* Qt tests prove focus, text and caret survive an accepted source
  refresh, an initial edit does not select all, and pointer traversal reaches
  every action; 1080×1920 and narrow-pane captures show no status/editor overlap.
  The user retests paragraph editing/autosave and pointer actions at their display
  size. Do not call this a canvas redesign.
  *Implementation evidence:* render refresh no longer lets deferred row-focus
  restoration steal focus from the editor; new edits start with a collapsed caret
  at the end. The status label wraps below the editor, action hover survives the
  paragraph/action gap, and the focused row is visibly marked. Assertions cover
  accepted-refresh caret/text/focus preservation, explicit select-all behavior,
  action traversal and settled narrow geometry. Inspected captures:
  [`actions-narrow`](docs/images/t1010/t1010-actions-narrow.png),
  [`actions-wide`](docs/images/t1010/t1010-actions-wide.png),
  [`portrait edit`](docs/images/t1010/t1010-portrait-edit.png), and
  [`narrow edit`](docs/images/t1010/t1010-narrow-edit.png). Dev CTest passes
  26/26 with loopback enabled; release configure/build passes. User retest at
  1080×1920 passed.

- [x] **T-1011 — Make private replies and blocked local work discoverable.**
  *Requires:* T-1009 user evidence. *Read:* ADR 0027, T-1001 plan and the
  T-1006 private-reply dialog.
  Give root paragraphs a plainly named private-reply action and make unresolved
  local recovery visible when its queue barrier prevents later work from being
  submitted. Link the cue directly to the existing actor-scoped recovery flow;
  never release dependent batches or weaken ADR 0027. Explain when work is saved
  on this device but waiting for recovery. Keep checklist creation and audience
  selection within their existing typed contracts.
  *Done when:* a real-window test creates an anchored private reply with the
  selected audience, and a rejected batch with dependent work produces an
  obvious actionable route to recover it without uploading dependants. The user
  completes private-branch and rejected-work checks; parent-only privacy remains
  covered by the authenticated socket test.
  *Implementation evidence:* the root paragraph action is visibly labeled
  **Private reply…** and opens the existing audience dialog. A counted status-bar
  action opens the actor-scoped recovery dialog; the restart/recovery regression
  proves discarding a predecessor retains dependants for explicit recovery.
  Dev CTest passes 26/26 with loopback enabled; release configure/build passes.
  The user passed private-reply creation and recovery. The missing visible
  parent/child relationship cue is accepted for this gate and queued under
  T-1301.

## Stage 10 — A supportable single-provider pilot

Start only after T-1009's gate, including T-1010 and T-1011 follow-up repairs.
This stage prepares a controlled pilot, not an open Internet service or a new
hosting business. See the execution plan for retained-data and external-deployment
boundaries.

- [x] **T-1100 — Bind the pilot operating and data contract.**
  *Requires:* T-1009. Inventory actual stores, blobs, identity counters, receipts,
  secret handling, listener/TLS configuration and dependencies. Write the pilot
  topology, backup/restore set, version/schema policy, supported platform and
  measured-limit plan. Use a local/sandbox Linux deployment as the default.
  *Done when:* the runbook specifies paths, permissions, ports, stop/start order,
  validation commands and recovery behavior; preserving real pilot data replaces
  the earlier no-installed-data assumption prospectively. Obtain the user's pilot
  machine/domain/audience and retention expectations before using real services.
  *Escalate:* incompatible upgrade or retention policy needs an ADR and user choice;
  a report is not permission to reset data or change canonical history.
  *Plan:* [`docs/plans/2026-10-14-t1100-pilot-data-contract.md`](docs/plans/2026-10-14-t1100-pilot-data-contract.md).
  *Draft runbook:* [`docs/PILOT-RUNBOOK.md`](docs/PILOT-RUNBOOK.md). Local paths,
  stores, current listener limits and stopped-service backup/restore commands
  are inventoried. Disposable account creation, status, tar/checksum and isolated
  extraction/status smoke checks passed. Exact history/blob/receipt restoration
  is explicitly left for T-1102. Pilot machine/domain/audience/retention choices
  are requested; do not use real services or call the runbook a supported remote
  install until those choices and T-1101's secure routing gate are resolved.

- [x] **T-1101 — Package a secure, reproducible single-provider service.**
  *Requires:* T-1100. Add the documented supported launch/configuration path,
  supervision and secure remote-client routing. Validate client TLS and avoid
  command-line password provisioning. Supply secret-free sample configuration;
  fail closed on missing trust/certificates. Keep the current client/provider
  transport split. Build dependencies must be pinned/reproducible.
  *Done when:* a fresh sandbox machine/environment can provision two accounts,
  connect from a separate client process over verified secure routing, restart
  the service and retain history. Document exact setup and failure messages.
  *Escalate:* ask before publishing endpoints, changing DNS/firewall or installing
  on the user's real host; prepare the runnable sandbox result first.
  *In-progress evidence (2026-10-14):* `serve` now requires a TLS certificate/key
  and defaults to loopback; clients reject non-loopback plaintext while allowing
  verified `wss://`. The `wave-server` install target, systemd unit, secret-free
  sample environment and SHA-checked CollabText Core helper are present. The
  full loopback-enabled CTest passes 26/26, including refusal of remote plaintext
  and missing/untrusted TLS identity, plus successful trusted WSS login.
  Release and temporary-prefix install pass; the runtime bundle resolves pinned
  QXmpp from its relative lib directory, and staged-root `systemd-analyze verify`
  passes. A clean CollabText Core helper build and Wave release build against its
  installed package both pass. A separate client-process WSS workflow then
  created history, restarted the installed release service on the same
  state/endpoint and independently read the same id/body/frontier as Alice and
  Bob. `status` confirmed the canonical id/frontier after shutdown. T-1101
  Done-when passes for the disposable sandbox; this is not deployment to a real
  host.

- [x] **T-1102 — Back up and restore the complete pilot state.**
  *Requires:* T-1101. Follow the T-1100 inventory. Prefer a coherent stopped-service
  backup first; use SQLite-aware copying and include immutable blobs, credentials,
  receipts and producer state. Restore to isolated directories/ports. Prevent
  restored producer identity state from running concurrently with its original.
  *Done when:* a fresh restored host serves exact accepted ids/hashes, attachments,
  private ACLs and retained duplicate receipts; reconnecting clients do not mint
  duplicate events or counters. Document protection/restoration of secrets.
  *Escalate:* online point-in-time backup or cross-host cloning needs a consistency
  design; never copy a live WAL database and call it a complete backup.
  *Completion evidence (2026-10-14):* `scripts/t1102-backup-restore.py` passed
  against the installed release `wave-server` and two independent current client
  processes plus a parent-only reader. The stopped whole-tree archive included
  SQLite WAL/SHM files; checksum, SQLite integrity and pre-start logical state
  matched. Restored WSS reads proved exact root/private-child frontiers and
  hashes, attachment bytes, private denial, and Alice's original duplicate
  receipt. A subsequent edit appended exactly one event and advanced the same
  restored host producer identity/counters. The original accepted event prefix,
  receipt and child log remained unchanged. Full dev build and CTest pass 26/26.
  This is disposable localhost evidence, not an online backup or operator/pilot
  deployment; those scope limits remain.

- [x] **T-1103 — Prove retained-data upgrades and safe failure.**
  *Requires:* T-1102. Create versioned fixtures from the supported pilot baseline;
  state supported client/provider combinations. Exercise schema/reader upgrades
  only on copies, with preflight backup, unsupported-version refusal and an
  explicit recovery route. Do not promise downgrade after irreversible migration.
  *Done when:* supported upgrade preserves history/positions/blobs/receipts and
  private visibility, incompatible binaries stop before damage, and recovery
  restores the original backed-up deployment. Publish the compatibility matrix.
  *Escalate:* any incompatible reader/codec/schema change requires the user to
  choose migration/release policy before implementation.
  *In-progress evidence (2026-10-14):* T-1102's installed-release stopped-state
  restore gate passes. Runtime and installed build identities now expose the
  source commit and reader schemas; future-version refusal tests prove wave,
  local-producer and provider databases remain byte-identical. A T-1101
  `3bf0660` provider fixture opened under the candidate server with root/private
  history, ACL, blob, receipt and producer continuity intact; the untouched
  archive recovered under the baseline server. Compatibility evidence and
  limits are in the T-1103 plan and pilot runbook. After hardening the test's
  modal file-picker driver to wait for its filename field, the full required
  loopback-enabled CTest suite passed 27/27. Dev and Release builds, installed
  package identity checks and baseline-to-installed-candidate upgrade/recovery
  all passed; see the T-1103 plan for exact commands and evidence. This closes
  the local retained-data gate only; real pilot deployment/acceptance remains
  T-1106.

- [x] **T-1104 — Make pending work and service failures diagnosable.**
  *Requires:* T-1103. Expose existing queue/conflict state and bounded service
  diagnostics without payloads/secrets/private metadata. Explain disk/queue limits,
  offline/retry/refusal states and safe operator actions; keep refusal responses
  constant. No remote telemetry by default.
  *Done when:* forced disk/queue/connection/authentication failures have useful
  local explanations, text remains recoverable, and logs do not disclose secrets
  or unauthorized child identifiers. Runbook maps each symptom to a safe check.
  *Escalate:* automatic conflict resubmission, receipt expiry or raising protocol
  limits needs policy review, not a diagnostics shortcut.

- [x] **T-1105 — Measure capacity and repair demonstrated bottlenecks.**
  *Requires:* T-1104. Build a reproducible synthetic workload with agreed pilot
  scale; report environment, conversation/history/user/blob sizes, render/typing/
  catch-up latency and memory. Inspect row rebuild and small history-page costs.
  Profile first; make bounded optimizations behind existing seams.
  *Done when:* before/after measurements and correctness tests support bounded
  changes; publish the measured results and limitations, and record the user's
  disposition of any incomplete selected workload. A support envelope is a
  separate T-1106 operator decision, not implied by this measurement task.
  *Escalate:* history compaction, receipt deletion, blob
  erasure or CRDT reclamation needs explicit planning; do not invent thresholds
  or delete retained history to improve benchmarks.
  *Evidence (2026-10-14):* the user selected a target of 25 users,
  1,000 conversations, 1,000 text events per conversation, and 1,000 attachments
  of 10 MiB each. Body size is provisionally 128 bytes, matching the probe
  preset. They are unsure of latency/restore acceptance limits, so none are
  invented. The local probe estimates 19,408,969,728 bytes including its safety
  reserve versus 15,534,854,144 bytes free at the latest local preflight; it
  refuses before writing.
  The WSS runner supports 25 separately authenticated sessions and a 25-session
  smoke test verifies small-shape history and all-peer live fanout. Profiling
  found repeated prefix replay in `LocalTransport::admit`; the bounded
  four-conversation validator cache now reuses disposable validation state,
  rebuilds for stale frontiers, and invalidates on rollback or failed append.
  Its stale-cache/failed-batch regression passes; Dev/Release builds and full
  CTest pass 27/27. In a matched 25-session, one-conversation, 1,000-event
  Release run, seed time fell from 60.9 s to 9.7 s, contribution acknowledgement
  p50/p95 from 54.2/130.1 ms to 5.6/7.8 ms, and peer live update from
  107.4/132.4 ms to 12.7/15.1 ms; edit acceptance was 151/244 ms p50/p95.
  The unchanged selected workload then ran on the authorized scratch volume but
  stopped at 566 conversations and 579,852 events: 565 conversations had 1,000
  blocks and the last had 702. The next plain-text contribution produced no
  `Applied` outcome. The harness did not preserve whether this was a refusal or
  its 30-second no-response timeout; the provider log has no diagnostic and no
  kernel OOM kill was found. The database was 1.06 GB with about 39 GiB still
  free. Host `/tmp` filled near the end, but causality is unknown. No attachments,
  catch-up or interaction timings were measured. See
  [`docs/capacity/t1105-wss-25x1000x1000-10000MiB-partial.json`](docs/capacity/t1105-wss-25x1000x1000-10000MiB-partial.json).
  **Completion evidence (2026-10-14; user accepted):** the four-entry bounded
  validator cache preserves canonical-log validation and passed stale-frontier
  and aborted-batch regressions; Dev/Release builds and all 27 CTest targets
  passed. In the matched 25-session, one-conversation, 1,000-event Release run,
  seed time fell 60.9→9.7 s, contribution acknowledgement p95 130.1→7.8 ms,
  and peer live-update p95 132.4→15.1 ms; edit acceptance was 244 ms p95. The
  selected 1,000-conversation/10,000 MiB attachment workload stopped at 566
  conversations and 579,852 events on a non-Applied contribution. The user
  considers this evidence sufficient to continue v1 development and has declined
  another full run. It is not a completed 1,000-conversation test or a formal
  support envelope; attachment, full-scale latency and restore limits remain
  for the later T-1106 shakedown. Full evidence:
  [`docs/capacity/T-1105-baseline.md`](docs/capacity/T-1105-baseline.md).
  Reproducible local-store/shell and
  authenticated loopback-WSS probes are available under `src/tools/` and
  `scripts/t1105-network.py`; raw Release runs and their limits are in
  [`docs/capacity/T-1105-baseline.md`](docs/capacity/T-1105-baseline.md).
  gprof identified repeated full `BlockProjection` copies and hash lookups in
  thread ordering; sorting stable references removed 99.3% of those measured
  copies and the comparator lookups without changing total order. Two
  uninstrumented local runs show append timings overlapping the previous range;
  two matched WSS runs verify all 72 seeded plus 20 live events, with small
  loopback latency samples that do not establish a capacity promise. The new
  25-session smoke check passed; Dev/Release builds and full CTest pass 27/27.
  The measurement package and bounded optimization are complete by user
  acceptance of the incomplete large-run evidence. The actual operator shakedown
  and acceptance of a support envelope remain T-1106.

- [~] **T-1106 — Run a fresh-operator pilot and restore gate.**
  *Requires:* T-1100–T-1105. Prepare the exact installation/backup/restore script and
  failure checklist, then have the user or a user-designated operator follow it.
  *Done when:* that operator deploys, connects two users, recovers a service outage,
  restores an isolated backup and checks a private branch/attachment without
  undocumented agent intervention; the user accepts the pilot operating envelope.
  *Preparation complete; operator gate pending:* the existing
  [`docs/PILOT-RUNBOOK.md`](docs/PILOT-RUNBOOK.md) now serves as the operator
  checklist, with observable pass/stop evidence and a machine-readable
  [`T-1106 report template`](docs/capacity/t1106-operator-report-template.json).
  The user has deferred the live shakedown; do not claim this operator gate
  passes until a fresh operator performs it. Plan:
  [`docs/plans/2026-10-14-t1106-operator-shakedown.md`](docs/plans/2026-10-14-t1106-operator-shakedown.md).
  **Preparation evidence:** the runbook now has the installed Release service
  setup procedure, explicit account/key safeguards, a loopback-default boundary,
  and an eight-row pass/stop checklist covering deployment, two-user use,
  outage/restart, backup, isolated restore, privacy and envelope acceptance.
  All 18 embedded Bash blocks pass `bash -n`; the report template parses as JSON;
  no pilot host or live endpoint was touched. Remaining gate: the user schedules
  the shakedown and names the operator/host; a real run must validate the
  instructions and acceptance limits.
  *Escalate:* required operator checkpoint; blocked external access leaves the
  task open, with sandbox evidence clearly labeled.

## Stage 11 — Operational federation with the existing model

Start only after T-1106. Preserve ADR 0019's one-home authority, HTTPS data path,
XMPP control plane and default-deny peer policy.

- [ ] **T-1200 — Make two-provider deployment reproducible outside the demo.**
  *Requires:* T-1106. Extend the supported runbook for separate provider stacks,
  canonical domains, independently configured TLS/XMPP trust and service routing.
  Test in isolated network environments using normal executables rather than
  demo-only library injection. Document cross-provider draft limitations.
  *Done when:* fresh stacks discover/replicate/forward writes; home/replica/client
  hashes agree; an untrusted third provider is denied; restart retains state.
  *Escalate:* real domains, certificate issuance, DNS or network changes require
  the user's deployment details and authorization before affecting external state.

- [ ] **T-1201 — Improve provider configuration and trust diagnostics.**
  *Requires:* T-1200. Add configuration validation and exact actionable local
  diagnostics for endpoint/domain/certificate/XMPP/trust mismatch. Complete
  explicit CA configuration where the normal executable lacks it; never relax
  certificate identity checks or auto-trust invited domains.
  *Done when:* incorrect certificate, unknown peer and discovery failure fail
  closed with secret-free operator messages; valid separate-host configuration
  follows the runbook; trust revocation blocks new requests.
  *Escalate:* open federation, alternate identity or trust-on-first-use changes
  the model and belongs to a later decision.

- [ ] **T-1202 — Exercise federation outages and privacy on real networks.**
  *Requires:* T-1201. Prepare controllable isolation/loss/restart cases and obtain
  user authorization before disrupting real services. Test concurrent edits,
  uncertain submit/retry, lost notices, home outage, replica restart, participant/
  trust revocation and independent private memberships.
  *Done when:* accepted history converges with no relay-created sequence or
  duplicate event; pending work and stale cached reads are honest; wire captures
  show no unauthorized child disclosure; document measured recovery behavior.
  *Escalate:* permanent home loss, rehosting or failover cannot be solved within
  this task; record the limit and take it to T-1304.

- [ ] **T-1203 — Publish reproducible wire conformance fixtures.**
  *Requires:* T-1202. Package protocol/service vectors and a runnable verifier for
  identities, negotiation, ACL/refusal, receipts, hash/frontier checks and typed
  readers. Use existing canonical formats, not a new general SDK design.
  *Done when:* independent processes consume the fixtures; malformed/unauthorized
  vectors fail as specified; the guide states that two copies of our server do
  not prove interoperability with an independent implementation.
  *Escalate:* ask for a target implementer before commissioning a second server
  implementation; scope that separately instead of expanding this task forever.

- [ ] **T-1204 — Obtain the operational federation gate.**
  *Requires:* T-1200–T-1203. Give the user a complete two-provider test script,
  deployment evidence and explicit limitations; have independently configured
  operators/users run invitation, edit, outage/recovery and private-reply flows.
  *Done when:* the user accepts the deployment/recovery result, unresolved blocking
  issues are repaired, and exact topology/evidence are recorded. Independent wire
  interoperability remains unclaimed until a different implementation is tested.
  *Escalate:* required hands-on checkpoint; do not call sandbox-only results a
  separately administered deployment.

## Stage 12 — User-led decisions before further architecture

These are **planning-only tasks**, ordered after the practical work. They authorize
research, local disposable prototypes and reviewable options, not production
changes. Each ends with the user's explicit decision; silence keeps it open.
A selected direction becomes a new ADR/spec/implementation queue with its own
prerequisites. Do not implement every option or reopen rejected alternatives.

- [ ] **T-1300 — Choose standalone product versus groupware integration.**
  *Requires:* T-1204. Prepare options for companion/deep-link integration, a Qt
  embeddable view/controller, and backend reuse by another frontend. Inventory
  current private-pane/public-window boundaries; prototype a disposable host
  integration only if useful. Name target groupware, identity ownership and
  concrete meeting/project workflow; account for packaging/license constraints.
  *Done when:* the user selects a target/direction or explicitly defers it, and
  the resulting component/auth/acceptance plan is recorded. No production shell
  API change or new web/mobile client is implied by this planning task.

- [ ] **T-1301 — Choose richer authoring and useful automation.**
  *Requires:* T-1300. Use dogfood observations to compare formatting commands,
  selection-anchored replies, richer checklists, checklist insertion among existing
  paragraphs, simple inline widgets, the broader conversation-canvas redesign,
  a clear visible cue linking private children to their parent, authorship/
  awareness during live edits, and one scoped agenda/summary robot.
  Separate existing-format UI from new typed schemas or external services.
  *Done when:* the user prioritizes concrete workflows, permissions and sample
  outputs, and the chosen work has replay/privacy/concurrency gates. Never add
  arbitrary executable gadgets or send content to an external model by default.

- [ ] **T-1302 — Decide change review, undo and draft recovery policy.**
  *Requires:* T-1301. Demonstrate current playback/save/cancel behavior; compare
  local-buffer undo, actor-scoped accepted-edit undo, diffs/unread navigation and
  crash-safe unsent drafts. Explain concurrent edits, identity/marker pins,
  retention, device ownership and what cannot be undone.
  *Done when:* the user chooses exact behaviors through examples and a small
  hands-on prototype; an ADR/spec states inversion/visibility and restart gates.
  Existing replay/invertibility is not permission to implement generic Undo.

- [ ] **T-1303 — Plan identity, awareness and synchronized personal state.**
  *Requires:* T-1302. Compare SSO/session handoff, remembered-secret storage,
  cross-provider ephemeral awareness and cross-device Done/read preferences.
  Treat these as separate proposals; define ownership, ACLs, expiry/withdrawal,
  device revocation and offline behavior. Recommend only demonstrated needs.
  *Done when:* the user selects/defer each proposal and agrees on threat model
  and user-visible semantics before interfaces or canonical operations change.

- [ ] **T-1304 — Decide long-term federation, privacy and data lifecycle.**
  *Requires:* T-1303. Prepare separate tradeoffs for provider portability/home
  migration, permanent-home recovery, independent interoperability, encryption,
  retention/erasure/compaction and physical CRDT reclamation. State conflicts
  with current authority, search, robots, replay, receipts and anchor contracts.
  *Done when:* the user selects investigation priorities or explicitly retains
  current limits; each selected change has a new ADR path and adversarial test
  plan. No failover, protocol replacement, byte recall or compaction is authorized
  merely by reaching this task.
