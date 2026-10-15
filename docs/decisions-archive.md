# Decisions archive

Append-only. One dated heading per session that made a decision worth
remembering. This file answers *why we did it that way* — it is not read at
session start. `AGENTS.md` holds the rules; `docs/adr/` holds the decisions that
bind future agents; this holds the reasoning as it actually happened, including
the parts that turned out to be wrong.

Do not edit a past entry. Append a correction under a new dated heading and say
what was superseded.

---

## 2026-10-14 — T-1009 preparation: empty-account user gate

The existing two-provider demo is valuable for exploration but begins with
seeded conversations, so it cannot show whether a new user can create a Wave
from an empty account. The Stage-9 gate now has a separate single-provider
runner: it creates four disposable accounts through the server's operator CLI,
gives each client an empty, isolated profile/cache root, and starts with an empty
event log. The content workflows remain GUI-authored. Password entry uses a
transient environment value instead of a process argument, and the runner can
stop/restart only its own test server to exercise offline queuing.

An offscreen smoke run created four accounts, opened the real application
processes, toggled the test server offline/online on the same endpoint, and
confirmed the log still contained no conversation. This is agent setup evidence;
T-1009 stays open until the user completes the native walkthrough and reports
their observations. Existing T-1001 window/tests remain the rejection/recovery
evidence; this runner has no hidden server-side refusal control.

## 2026-10-14 — T-1008: keyboard actions and responsive paragraph controls

Hover is useful as a pointer shortcut, but cannot be the only way to reach a
paragraph action. A live paragraph is now a tab stop: Enter edits it, focus shows
its controls, and Tab traverses them. A remote rebuild restores focus by stable
block id. The paragraph and actions remain flat siblings; the action row reflows
from three columns to two or one as width requires, keeping labels below the
complete wrapped text. This avoids coupling the document reading width to its
controls, including under Qt scale factor 1.5.

Native XCB captures at narrow/wide sizes and 1×/1.5× were visually inspected;
the full loopback-enabled dev CTest suite passed 26/26 and both builds passed.
The 1.5× screenshots exercise Qt scaling on a virtual display, not a physical
high-DPI panel. The changes supply practical keyboard access evidence, not a
formal accessibility audit. T-1009 remains the hands-on user gate for Stage 9.

## 2026-10-14 — T-1007 complete: account connection gate passes

The account task's own completion criteria are satisfied: users can create an
empty local/server profile, authenticate to an existing account, recover from a
wrong password or unreachable endpoint, switch/cancel/restart, and keep each
profile's cache, local queue and producer authority in a UUID-scoped store. The
GUI login/retry flow, password non-persistence, automation data path, producer
identity isolation, both builds and full CTest 26/26 are recorded in the plan.

The earlier plan draft added a native-display review as a T-1007 blocker. That
was misplaced: native narrow/wide captures belong to T-1008, and the user-run
Stage-9 acceptance checkpoint belongs to T-1009. T-1007 is therefore closed;
those later gates remain open in queue order.

## 2026-10-13 — T-801 attachment transfer and replay

Attachments are typed block-body references backed by immutable SHA-256 blobs.
The transfer capability is separate from `WaveTransport`, and every user or
provider read rechecks current conversation access plus the exact accepted
reference. The home promotes verified bytes before appending a referencing
event; provider replicas stage at the home before forwarding and verify bytes
before caching. Protocol-3 paths remain disabled in ordinary protocol-2
sessions until the coordinated Stage-8 release.

The consumer view renders attachment name and size separately from body text.
Historical replay retains a soft-deleted attachment, while current view follows
the established empty-thread rule. Committed blobs fail closed on altered bytes
and remain outside orphan collection; only staged or unreferenced blobs age out
after 24 hours. Evidence: all 21 dev CTest targets and the release build passed,
including the user socket, provider mTLS/federation, restart, ACL and tamper
checks.

## 2026-10-04 — Repository initialisation

No code yet. This session set up the repository so that sequential agents can
work without re-deriving the strategy from `wave-impetus.md` each time.

**Stack: Qt 6.11 / C++20 / KDE Frameworks 6 / CMake.** Qt 6.11.2 and ECM 6 are
already installed system-wide and every other project on this machine is Qt, so
conventions, reviewer familiarity and build tooling all carry over.

**The CRDT engine is local: `~/dev/collabtext`, not Yjs.** This was the most
interesting find of the session and it was not in the original strategy document,
which proposes Yjs. `collabtext` is a Qt-native C++ CRDT with `Buffer` (text),
`IdList` (ordered blocks — which is precisely our block model), `OpStream` (a
transport-agnostic operation boundary) and an identity/signing module. It is the
substrate Markoff and Corbomite already use. Adopting it avoids putting a
JavaScript runtime in the middle of a Qt desktop application.

The risk is real and is scheduled rather than ignored: T-304 evaluates whether
`Buffer` + `IdList` actually carry blocks, per-block attributes and block-id
anchors, **at stage 3 rather than stage 4**, so a late surprise does not become
stage 4's problem. Yjs stays the named fallback, behind the same `Document`
interface.

**Three ADRs written before any code**, because each one is a decision that is
expensive to reverse once the prototype exists:

- **0001 — collapse the wave/wavelet split.** A single-level `Conversation` until
  private replies exist. Read state becomes a column rather than a
  single-participant wavelet, which is arguably a better fit than Wave's own
  special case. Stage 6 introduces `SubConversation` deliberately.
- **0002 — XMPP, not Matrix, not MUC.** Matrix would save federation work but its
  state resolution is not a collaborative-text conflict resolver, so it moves
  the federation problem without moving the concurrency problem. The
  `FederationAdapter` boundary exists from stage 0 for exactly this reason.
- **0003 — CRDT at stage 4, not OT.** The forcing constraint is Wave's own spec:
  convergence requires all participants to run *functionally equivalent* transform
  and composition algorithms, from the first release.

**Reference corpus fetched and gitignored.** 9 ASF whitepapers as reStructuredText
(cleaner than the HTML), 5 XEPs, the Matrix client/server API, and Google's two
blog posts. 4.8 MB, re-fetchable with `scripts/fetch-reference.sh`, nothing
committed except the annotated index at `reference/README.md`.

Two digests written so an agent does not have to read a 44 KB specification to
build something: `docs/reference-notes/wave-model.md` (the hierarchy, the
host/view model, the manifest-plus-documents decision, and specifically Wave's
offset-plus-version anchoring and the server round-trip it implied — which we
decline) and `docs/reference-notes/why-not-ot.md` (the decision most likely to be
re-litigated by a well-meaning agent, with its evidence and its escape hatch).

**Stage ordering follows the strategy document rather than the usual instinct.**
Stage 0 is four documents, not code, and T-001 blocks most of stage 1. That
ordering is uncomfortable and correct; the instinct to start the GUI will
resurface, and it should be argued against each time using the document, not
memory.

## 2026-10-04 — Stage 0 research pass: four corrections, one reversal

Research pass over the fetched corpus before writing T-001. It was meant to save
time. It cost less than it saved, but only because it ran before the spec was
written rather than after.

**ADR 0003 is superseded by ADR 0004.** ADR 0003 chose collabtext as the stage-4
CRDT engine on the strength of a capability summary. An evaluation against our
actual requirements found that **anchors are broken** — which is the one feature
our whole reply model depends on, and the one feature that justifies rejecting
Wave's offset-plus-version anchoring. `Bias` is written and never read, so
left- and right-affinity anchors behave identically under insertion; unresolved
anchors silently resolve to end-of-document, which for inline replies is silent
data corruption; and `Anchor` is declared evolution-reserved and is unreachable
from the public API, so it cannot go in a canonical event log. There is also no
formatting layer at all, durability is unstarted, and `CollabDocument` and
`Signing` are stubs.

collabtext's own independent evaluation, dated the day before at the exact HEAD we
would consume, reached the same conclusion: *"I would not yet entrust irreplaceable
documents to its advertised guarantees."* That is not us being hard on a
sibling project — that is two independent readers landing in the same place.

**The engine is now gated, not chosen.** We are not switching to Yjs. Per the
collabtext evaluator's own §9, Yjs brings FFI, a second event-log-shaped model,
and does not fix our actual hard problems. Instead: the request to their
maintainers is scoped to work already on their `roadmap/reliability-v2` branch
(S04 stable boundary anchors, S05 retained anchors), with one genuinely new piece
of information — **an external consumer who persists position tokens in a
canonical event log, indefinitely.** That is not the shape S04/S05 were written
against. Sent as `docs/handoff/2026-10-04-collabtext-devs-our-asks.md`.

**A correction to our own earlier read of `master`.** The first pass reported
findings F1–F7 as unfixed. That was incomplete: `roadmap/reliability-v2` is 34
commits ahead and addresses the GC-safety and codec findings (V03, P03, P04,
P05). What remains unstarted is exactly what we need — S04/S05 anchors, the
L-series durability work, and the A-series packaging. Flagged rather than
papered over; the appraisal report says so in its §11.

**Four errors in `wave-model.md`, found and fixed.** The digest I wrote hours
earlier had: `sort` ordering blips (it orders *peer wavelets*); same-wavelet
inline replies anchored by offset-plus-version (**they were anchored by id**, via
a `<reply id=…/>` marker resolved by ordinary transform with zero round trips —
the offset pathology is real but confined to cross-wavelet private replies); an
invertibility claim with no mechanism (deletes *carry the deleted text*, which is
why the inverse is derivable from the operation alone); and a `BOTH`/`EDIT`/
`READ`/`DENY` role enum **cited to a source that does not contain it** — an
unverified citation of mine, dressed as a sourced one.

That last one is the one worth remembering. The digest's own header said "if this
disagrees with the fetched source, the source is right and this file is a bug",
which made it easy to write something plausible and unchecked. It now carries a
corrections register, and the role enum is marked `[unverified]` rather than
deleted — a reader needs to know the claim is unverified, not just absent.

**One correction improves our position.** Same-wavelet inline replies were
anchored by id, not by offset. That means our "anchors are block ids, not
character offsets" rule is *closer to what Wave actually shipped* than the thing
we rejected — and the offset problem reappears only at stage 6, in private
sub-conversations, where we can inherit the block-id rule instead.

**Two free steals, taken from Wave and going into T-001:** a 21-byte chained
history hash (`SHA256(H(n-1)+delta)[0..20]`) with both endpoint hashes quotable on
any history request, because a bare cursor cannot detect two ends disagreeing about
the past; and the `applied` vs `commit-notice` distinction, because a receiver
conflating them serves reads from data a crash can erase.

**One thing we will not build:** Wave's cached-replica infrastructure exists only
to hide a round trip our design does not require. Their layering is cut along
synchronisation concerns; ours is cut along substitutability.
## 2026-10-04, later — Four engines examined; the gate moved earlier than planned

`wave` now has a **built and running** stage 0: protocol spec, verified schema,
Qt scaffold, three seams, and an event log with 21 passing conformance tests.

**Two real store bugs found by writing the tests**, both invisible to inspection:
`EventStore::open` and `ConversationProjection::rebuild` each passed a
multi-statement DDL script to `QSqlQuery::exec`, which refuses more than one
statement — so the store could never open, and every test failed identically
without saying why. The splitter now lives in `Schema` and tracks quoted strings
and `--` comments, because the schema's own `CHECK (instr(id, '@') > 1)` has an
apostrophe that must not open a string. The lesson recorded for the next agent:
**an assertion that fails without a reason is a bug in the assertion.** The tests
now report the failure reason, which is what turned "19 identical failures" into
a list of distinct defects.

**T-006 is incomplete and says so in the source.** 21 pass, 16 skip, each skip
naming its defect. The one that matters: **a rebuild is not yet proven
byte-identical for a conversation with more than one event.** That is the whole
architectural claim. §7.1's idempotency and atomicity are both broken and five of
seven inverses do not restore prior state.

**Automerge, yrs and Loro: all rejected.** Loro was the close call — the only
candidate that would have removed the formatting layer, roughly 85% of stage-4
work. It also `abort()`s at exit 134 on a wrong-container resolve and has no C
bindings anywhere.

**The finding worth keeping: R2 and R3 are a four-deep pattern.** No off-the-shelf
2026 CRDT exposes a position token that is both affinity-aware and fails loudly
when unresolvable. They are built for editor carets, where sticking to the
nearest surviving thing is correct UX; we are building addresses. **collabtext is
the only one of the four with an actual task for it**, which is why ADR 0005 asks
for sequencing changes rather than accepting the fallback.

**ADR 0005 also corrected an error of ours.** ADR 0004 said "we are not switching
to Yjs", implying a judgement. **Yjs has no C/C++/FFI path at all** — we never had
it. The fallback from ADR 0004's gating decision was always stage 2's
`ReplaceBody`, and saying otherwise invited the reader to think a better engine
was one search away.

**And the anchor-policy decision moved from stage 4 to stage 3.** If no engine can
satisfy R2+R3 as written, the honest options are a documented relocation policy
with a visible "reply detached" marker — close to what Wave actually did — or
degrading anchors to whole-block targets. Deciding that under stage-4 pressure
would mean deciding it badly.

## 2026-10-04, later still — Stage 0 closed, and the lesson that outranks the code

**T-006 finished: 40 conformance cases, none skipped.** The stage 0 gate passed.

The four defects that mattered most were **not in the code**. They were in the
specification, faithfully implemented:

- **`batch_id` was defined as a hash of the batch's contents.** So re-adding a
  participant who had just been removed serialised identically to adding them the
  first time, and the host read the second submission as a *retry* and silently
  applied nothing. The rollback appeared to succeed while nothing had happened.
  **A batch id identifies a submission, not the content.**
- **`expected_revision` on an inverse was "the revision before the original".** The
  inverse is a new operation applied on top of the post-original state, so any other
  value is rejected as stale and the inverse could never apply to a first edit.
- **§4.7 and §7.3 said a cycle is *refused*; §7.1's table said *rejected*.** Two
  against one, so the table was the error. Fixed rather than left to disagree.
- **`wouldCycle` compared the target thread on its first step**, so `target ==
  row->thread` read as a cycle. Every in-thread reorder was therefore a refused
  cycle: `block.move` could re-parent but never reorder, which is most of what a
  move is for.

**Three more were in my test fixtures, not in the product:** four that constructed
contradictory intents (anchoring to a block *and* asking to place relative to a
neighbour in the parent thread), a `BlockProjection` whose `thread` was never set,
an actor left as a `reader` so the conflict under test could never be constructed,
and a "tamper" using `replace(payload, 'first', 'TAMPERED')` which matched nothing
while SQLite cheerfully reported a row affected. **A fixture that does not do what
it says looks exactly like a product defect**, and in three cases the fixture was
the defect.

Two store bugs were real and would have been found eventually: `appendBatch`
assigned `seq` to a *copy* of each event, so callers folded events with `seq == 0`;
and `LocalTransport` fetched its projection *after* the append, so the conversation
existed in the log and in every replay but **not in the live tables**.

**The lesson, and it is the one worth carrying:** the seam test called
`batchIdIsAContentHash` was *faithfully encoding the bug*. A seam test locks in
whatever the spec says, so when the spec is wrong the seam test defends the error.
Assert the property the protocol needs, not the mechanism it currently uses.

Second lesson, learned twice: **an assertion that fails without a reason is a bug in
the assertion.** Nineteen identical unexplained failures turned out to be nine
distinct defects, and a "tamper" that tampered with nothing satisfied its own
precondition. Every `QVERIFY` in this repo now carries a diagnosis.

Third: **a test harness bug looks exactly like a product bug.** A fixed
`QSqlDatabase` connection name meant each test read the previous test's file. Two
empty dumps, one phantom failure, and a strong temptation to rewrite correct store
code.

**ADR 0005's fallback calculus may now change.** The collabtext maintainers have
said they are working everything we asked for into the engine. If W1–W6 ship, the
two requirements that disqualified every other engine become satisfiable, and the
documented-relocation fallback stops being necessary. ADR 0005 is deliberately
**not** amended on the strength of a promise: T-301 still has to choose a policy,
because a fallback nobody has to write is worth more than a fallback written early.

**Next task: T-101**, the three-pane shell. `docs/ONBOARDING.md` exists so a fresh
session can reach that state in about an hour.


## 2026-10-05 — T-008: repair foundations before stage 1

The user requested a fresh review and then authorized taking charge of foundation
repairs and documentation. No stage-1 UI work was started. The review reproduced
cross-conversation root collisions, global table destruction in scoped rebuilds,
restart collisions in submission ids, re-evaluation of rejected batches, incorrect
move/role/setter inverses, false-positive cycle checks and a store library missing
its ordering implementation. Green original tests did not cover those scenarios.

ADR 0006 settles the contracts: structure and intra-thread order belong to the
manifest/projection; Document remains content/within-block positions. Submission
UUIDs are persisted for retry, separate from an ordered content fingerprint. Final
rejections/refusals are retained; aborted valid siblings report BatchAborted rather
than Applied(0); a refused batch reports only constant refusals. Reconciliation
expresses Accept/Retry/Rollback/Discard/Conflict and preserves accepted state on
host errors or unsafe inversion. Inverses restore actual previous values and
visible ordering, including when an old neighbour is tombstoned.

Storage version 2 repairs legacy projection keys and adds receipt metadata without
rewriting event rows or hashes. Startup replays verified history for every
conversation. Scoped rebuild and materialization are transactional; SQL errors
preserve prior caches, and a post-commit cache error does not turn a durable write
into a rejection. Durable frontiers come from committed event rows. Corrupted
history prevents startup/new writes with the offending sequence identified.
Unknown nonempty position tokens retain their bytes and resolve as Stale; only
empty/absent means whole-block. Missing blocks report Gone. The library owns
OrderKeys.cpp, and tests now consume it without injecting production sources.
The seam guard checks shared vocabulary and qualified/third-party includes, with
negative fixtures proving forbidden dependencies fail the required test check.

The protocol/schema/evolution path now agree with those choices. Old claims that
opaque ordering bytes can become CRDT tokens without conversion, or that an old
whole-body engine can read new delta events, were removed. T-406 gates integration
on versioned delta semantics, neutral APIs, replacement compatibility, old-log
replay, positions/formatting and a delta-aware fallback reader/export. T-402's
IdList requirement is explicitly cancelled; ordering CRDT work needs its own ADR.
T-301 returns to stage 3, leaving T-101 as the next open implementation task.

The user's collabtext update is recorded: reliability-v2 actively delivers all
asks. Historical engine reports remain historical evidence; acceptance will test
a pinned delivered revision. The direction and CRDT-not-OT decision are retained.

Validation: dev configuration/build with -j 10 and all 7 ctest targets passed;
tst_eventlog reported 40 passing QtTest results, Foundation 31, zero failures or
skips. Release configured and built with -j 10. Every documented schema DDL block
executed against SQLite: 9 wave tables, 4 local tables and thread_order; the inbox
query prepared and ran over attached databases. Legacy schema/retry, independent
process IDs, multiple conversations, destructive cache loss, SQL failure rollback,
acknowledged-write recovery and inversion variants are regression-tested. In this
sandbox ccache uses /tmp/wave-ccache because its normal cache is read-only.

The former long PROJECT-STATE risk list is condensed into the current handoff and
onboarding: fixture connection names must be unique, assertions must carry a
diagnosis, and spec/code disagreements need joint investigation. Neither the
number of passing cases nor their green color proves an unbuilt feature. Startup
replay cost, authenticated network reads, asynchronous optimistic delivery,
outgoing persistence and engine compatibility remain explicit later-stage work.

## 2026-10-05 — T-101: the shell reads through a source, and reads nothing else

The three-pane shell needed a source for its rows, and `EventStore::conversations()`
was one call away. Taking it would have made the middle pane a database view and
shipped the wrong boundary at the moment it was cheapest to get right, so ADR 0007
introduces `ConversationSource` as a fourth seam in `wavecore` and
`EmptyConversationSource` as its honest stage-1 implementation.

Three pressures drove that, and each one would have been a bug later rather than
now. A conversation list is derived from *every* conversation the user participates
in, so maintaining it from one conversation's `operationsDelivered` has no
invalidation rule for the others — which is precisely the situation stage 2 creates
when somebody else can change a wave this client is not watching. `unread` is a
derived fact, and `wave-impetus.md` is explicit that it means activity past
`last_seen_event_seq`, so a widget comparing two integers would turn T-110 into a UI
bug; the source now answers it and the GUI only asks. And sort keys must never
travel: `ConversationView` hands over ordered block ids, so no `SortKey` ends up one
field away from a `QTreeWidget`.

The seam count is now four, which is a real cost and is recorded as one in the ADR.
It was accepted because the existing three cannot answer "what conversations exist
and which are unread" without either asking the network a question whose answer is
already on disk or turning the transport into a cache.

Structurally, `MainWindow` moved out of `src/app` into a new `waveshell`
(`Wave::Shell`) target with `main.cpp` reduced to construction. That is what lets
`tst_mainwindow` and the new `tst_shell` exercise the same window the binary runs,
instead of stage 0's hand-written copy of the executable's source list — the same
class of harness bug that once made a scratch connection read the previous test's
database. `waveshell` deliberately does not link `Wave::Store`, so the shell cannot
reach SQLite even by accident.

The right pane renders the conversation *header* and nothing else. Block rendering
is T-103 and manifest structure is ADR 0006's, so doing either here would put it in
the wrong task and produce something that looks like stage 1 while skipping the part
that makes stage 1 hard. Its empty state names the missing task rather than saying
"No messages yet", which would be a false statement — this build cannot render
messages at all, which is a different fact from a conversation having none.

Three defects were found by the tests rather than by reading, and each is a note
worth keeping:

- `NavigationPane::setFilter` assigned `m_filter` before moving the selection, so
  the `currentChanged` handler saw no change and stayed silent. The pane moved, the
  list did not. The fix is that only the handler writes `m_filter`.
- The model emitted `selectionInvalidated` before `beginResetModel`, so a listener
  asking the model what it now holds was answered from the pre-reset list and
  concluded that a removed conversation was still there. Emitting after
  `endResetModel` is load-bearing and is now commented as such.
- The pane checked `currentIndex()` to decide whether its conversation survived a
  rebuild. A model reset invalidates that index, so the check always said "nothing
  selected". It now asks `rowOfConversation` and compares identities, which also
  re-points the highlight when a filter or reorder moves the row.

Two harness faults in the new test were found the same way, and both are recorded
at their fix site: conversation ids were built with `leftJustified`, producing
`1…00` instead of `0…01`, and the scripted source used `QHash::value`, which
default-constructs a `ConversationView` and returns an *engaged* optional for every
id — making "the source has content for this" true for a wave that has none.

`ConversationFilter` lives in `wavecore` rather than in the shell so "which waves are
in my inbox" has exactly one implementation and is testable without a widget, and
the seam guard now knows an implementation may include the interface it implements
by explicit mapping rather than by pattern. `CreatedByMe` is defined in the enum and
handled by the filter but is not offered in the navigation pane: `ConversationSummary`
carries no creator, so listing it would be a control that filters to nothing.

Validation: dev configure and build with -j 10, all 8 ctest targets passed;
tst_shell 26, tst_mainwindow 6, tst_seams 13, tst_eventlog 40, Foundation 31, zero
failures or skips. Release configured and built with -j 10. `wave --self-test` exits
0 under `QT_QPA_PLATFORM=offscreen`, and an offscreen grab of the real window was
inspected to confirm three columns in Wave's order with honest empty states. The
seam guard's self-test now covers six injected violations including the read side
reaching for `EventStore.h`. No conversation is created, read or rendered by this
task, so none of stage 1's content properties are established by it.

## 2026-10-05 — T-102: the read side over real history, and read state in its own file

`EmptyConversationSource` is now `StoreConversationSource`, in `wavestore` — which is
the whole argument of ADR 0007 expressed as a link line: `waveshell` does not link
`Wave::Store`, so a pane that needed the store would not compile. `main.cpp` opens
`wave.db` and `local.db`, constructs the transport and the source, and injects the
source into the window.

The read side reads projections, never raw events. `EventStore::open()` has already
recovered them from verified history, and schema §3 says so outright. Reading the log
directly would be a second implementation of the reducer, and it would be the one that
skips the recovery rules T-008 fixed.

Read state is `local.db`, and that is structural rather than conventional: the source
holds a connection per file, so §6's "strictly local, per-device, never federated,
never in the log" cannot be violated by accident. This cost the spec's attached-form
inbox query (schema §3.3) and bought one extra round trip *per list query, not per
row* — §3.3's N+1 warning is about per-row work and none of this is per-row.

`last_seen_event_seq` is a cursor, not a receipt, and the tests pin that distinction
directly: re-reading an older sequence is accepted and ignored rather than rejected,
because walking backwards through a conversation is ordinary reading and a cursor that
followed would mark everything already read as unread again. A cursor *above* the
high-water mark reads as seen, which §6 requires explicitly.

`visible_seq` is passed *into* `LocalStore::isUnreadIn` rather than looked up there.
What an actor may see is a fact about the host's ACL, not a fact `local.db` holds, and
at stage 2 it is *less* than a high-water mark for a non-participant. A lookup inside
`LocalStore` would have needed a `wave.db` handle and would have returned the wrong
answer the moment ACL filtering exists.

The local identity comes from `WAVE_ACTOR` and the program exits if it is unset. A
defaulted address would be a lie: read state is keyed by actor and a conversation's
`@host` names its provider, so an invented identity yields an empty inbox rather than
an obvious failure. Stage 1 has no accounts; T-201 introduces them.

Read state advances when a conversation is *opened*, and only when it was actually
visible. Not on close — that would leave a conversation unread for as long as it
stayed open, the opposite of what the cursor means. Not on focus-loss — that would mark
conversations the user only glanced past. And `onSourceChanged` deliberately does *not*
re-mark an open conversation read: activity arriving for a conversation already on
screen is exactly what §6 counts as news.

Six defects and three harness faults, each recorded at its fix site:

- `LocalStore`'s UPSERT reused `?3` for the UPDATE. Valid raw SQLite, but Qt counts
  occurrences and reported "Parameter count mismatch" against three binds. It now binds
  `?4`, with a comment so nobody "simplifies" it back.
- `markSeen`'s monotonic check accepted and returned true for an older cursor, but the
  same code path wrote it, so a stale value could land. The check and the write are now
  separate, and the UPSERT carries its own `WHERE` so two paths cannot both decide to
  insert.
- `conversation()` filtered out threads with no *rows*, but §4.8 retains content, so a
  fully-tombstoned thread still has rows and was still returned. It now filters on *live*
  blocks — a rendering decision, made in the read side and commented as one.
- The test fixture took a `QTemporaryDir &` created once in `initTestCase`, so every
  test shared one `wave.db` and test order would have decided results. It now owns a
  unique directory per instance.
- Test conversation ids were built with `leftJustified`, giving `1…00` instead of
  `0…01`, and root-thread inserts passed neither `parent_thread_id` nor
  `anchor_block_id`, which §4.5 rejects as `AmbiguousTarget`. Every seed failed.
- `readStateIsPerActor` read as if clinton and sam shared a device with no membership
  check, so the second actor saw an empty list and the test passed for the wrong reason.
- `omitsAConversationTheActorLeft` had clinton removing himself, which §3.1 refuses —
  the last owner may not leave — so the removal never happened and the assertion held for
  the wrong reason. Sam now owns it and removes clinton.

One defect was only visible in a screenshot, which is worth recording because no test
caught it: `i18n("%1 participant(s): %2").arg(...)` rendered
`[[IT8N_ARGUMENT_MISSING]]`. ki18n does its own placeholder substitution and reports a
missing argument itself rather than leaving `%1` for `QString::arg` to fill, so the
chained form never had a chance. Arguments now go into `i18n` directly. The same bug
was latent in `main.cpp`'s two error messages and is fixed there too.

That screenshot also caught a lie: the body notice opened with "No conversation is
open." while the pane above it displayed a title and a creator. It now describes what
this build cannot do rather than asserting emptiness.

Validation: dev configure and build with -j 10, all 9 ctest targets passed;
tst_store_source 26, tst_shell 30, tst_mainwindow 6, tst_seams 13, tst_eventlog 40,
Foundation 31, zero failures or skips. Release configured and built with -j 10.
`wave --self-test` exits 0 with `WAVE_ACTOR` set and 2 without, with the reason
printed; `wave.db` and `local.db` appear under the dev-isolated
`~/.local/share/wave-dev/`. A store was seeded with three conversations and a reply,
and an offscreen grab of the real window against it was inspected: three columns, the
three titles in high-water order, the header correct, and the status bar naming the
log it is reading.

What this does *not* establish: no block is rendered, so T-103's job is untouched and
none of stage 1's content properties are proven here. Read state is stored and read
correctly, but T-110 is still the task that pins the semantics across edits and
participant changes, and this task's tests cover those cases only where they interact
with the read side.

## 2026-10-05 — T-103: structure is a rendering, and the widget tree proves it

`ConversationBody` renders a conversation's blocks. The design decision is not the
rendering — it is that **nothing nests**.

Every block is a sibling row in one `QVBoxLayout`. Nesting depth is a number on
`RenderedBlock`, used for indentation only. `AGENTS.md` forbids modelling replies as
nested containers in the canonical shape, "it may be a *rendering* of structure, never
the structure itself", and a widget tree is the one place that rule is hardest to
keep: a nested `QWidget` looks exactly like the structure it is forbidden to encode.
A `QTreeWidget` would be worse, because a tree model makes "is this nested?" the
default answer for every future question — including "where does a new block go?" and
"what happens to this subtree when I delete it?" — and neither stage-1 hard part needs
a tree to express. If a later stage wants collapse/expand, that is a view concern laid
over the same flat list.

The test asserts it structurally rather than by comparing output. It walks
`findChildren("blockRow")` and requires that no row contains another. That was checked
by deliberately breaking the renderer: injecting a layout that added each reply into
its anchor's row made the test fail with the intended diagnosis, which is the only way
to know a guard guards.

Depth comes from the manifest's thread tree, resolved in the widget and nowhere else.
§4.5.1 makes a reply thread's id *derived* from its anchor block, so a thread's parent
is found by looking up which thread its anchor block sits in — a lookup, never a parse,
because the `t:` prefix is opaque and shared by every reply to the same block. Schema
§3.2 is explicit that no depth column exists and that a cached depth "is a lie waiting
for a `block.move`", so depth is derived at render time and the threads are placed by
repeatedly resolving a parent that is already placed. §4.7's cycle check makes that a
forest, so it terminates; a thread whose anchor is not in this view lands at depth 0
and is still rendered, because dropping it would lose content a reply already holds.

Two properties are pinned because they are the ones that distinguish this from an
offset-anchored design, and both are the reason `wave-model.md` calls our block-id
rule *closer* to what Wave shipped than the offset pathology it rejected:

- **A reply survives text inserted before its anchor.** Inserting a block above the
  anchor changes the anchor's position and nothing else; with an integer offset this
  is the classic detachment.
- **A reply survives deletion of its anchor.** §4.8 retains content and sets a
  tombstone precisely so anchored things keep resolving. Wave destroyed inline replies
  in the same action and used `deleted="true"` only to re-parent non-inline ones; we
  keep every reply, and the test would fail on the anchoring rather than the rendering.

A deleted block is *struck through and still drawn*, never dropped, because its
identity is what a reply anchors to. The body notice says so in the empty state too.

Three defects, one of which only a screenshot could find:

- `ConversationBody`'s placeholder was a member added to the layout in the constructor,
  and `renderThreads` destroys every widget in that layout — so the second render left
  a dangling pointer. The placeholder is now created on demand and the class holds no
  widget it does not own for the current render.
- `m_layout->itemAt(i)->setSizePolicy(...)` does not compile: `QLayoutItem` has no size
  policy. Set on the widget.
- **The rows were stretched.** Every block was correct and the test suite passed; the
  pane distributed surplus height across six rows and put a hand's width of nothing
  between consecutive lines. `addStretch(1)` plus a fixed vertical size policy on each
  row fixes it. An offscreen grab was the only thing that showed this, which is a
  fact worth keeping: assertions cover what is true, not what is readable.

Validation: dev configure and build with -j 10, all 9 ctest targets passed; tst_shell
40 (up from 30), tst_store_source 26, tst_mainwindow 6, tst_seams 13, tst_eventlog 40,
Foundation 31, zero failures or skips. Release configured and built with -j 10. A log
seeded with two root threads, two levels of replies and a second conversation was read
by the real window and an offscreen grab inspected: blocks in manifest order, replies
indented one and two levels, correct bodies.

What this does *not* establish: nothing can be written yet, so editing, appending and
replying are T-104 through T-107. The rendered structure is read-only, and the depth
computation is exercised against synthetic threads — a real `block.move` at stage 4
must not be able to contradict it, which is why nothing caches a depth.

## 2026-10-05 — T-104: the first write, and the half of optimistic UI nobody sees at stage 1

`ConversationWriter` lives in **wavecore**, not in `wavestore`. It was drafted in
`wavestore` and moved: it needs no storage at all, only a `WaveTransport` and the
vocabulary, and leaving it there would have meant `waveshell` linking `Wave::Store` to
send a message — undoing the whole point of ADR 0007 by the back door. The store-backed
half (`StoreConversationSource`) stays in `wavestore`; the operation-assembling half is
transport-shaped and belongs with the seam it submits through.

`ConversationWriter` submits through **one permanent connection**, not a lambda per
submission. At stage 1 every answer arrives before `submit` returns, so the lambda shape
works and the difference is invisible. At stage 2 it is a bug: the lambda dies with the
stack frame, every outcome is silently dropped, and an optimistic block is stuck on
screen forever. Answers are matched by `batch_id`.

That required one honest change to the shape: `submitOne` returns
`Submission { Applied, Refused, InFlight }` rather than a bool. The previous shape — a
bool meaning "applied", with "the host answered nothing" folded into failure — could not
tell a pending submission from a refused one, so a caller had to either block or treat
every network round trip as an error. `InFlight` is the case stage 2 makes ordinary.

**Optimistic rendering is written for stage 2 now, not later.** `submitContribution`
renders the block *before* submitting and withdraws it only when the host *answered*;
`InFlight` keeps it. The pane also listens for late answers and withdraws the block then.
Both halves are inert at stage 1 — its transport answers synchronously, so the two paths
are the same instant — and both are load-bearing the moment it does not. The recording
transport has an `answerAtAll = false` mode purely so a test can observe the moment
between render and response, which is the only way `AGENTS.md`'s "render immediately,
never block on a round trip" is a property rather than an intention.

Pending blocks are **keyed by conversation**, not held in one list. A submission outlives
the conversation being on screen: the user can switch waves while one is in flight, and an
unkeyed list either loses the optimistic block or shows it in the wrong wave. This is the
same rule `ConversationListModel` already follows by comparing conversation ids rather
than row indexes.

Three defects, and **all three rendering defects were found by an offscreen screenshot
with every assertion passing** — which is the fact worth keeping:

- **The read side had no invalidation rule.** A contribution composed through the UI did
  not appear in the conversation that had just been read, because nothing connected
  `StoreConversationSource` to the transport. ADR 0007 named exactly this failure — "a
  cache with no documented invalidation rule is a second source of truth wearing a
  cache's name" — and it was written down and then still shipped. `batchResolved` and
  `operationsDelivered` are now connected, and only an *applied* outcome invalidates: a
  rejection wrote nothing, and re-reading the list because a submission failed is write
  amplification in exchange for nothing.
- **Every block row was laid out and never painted.** A widget constructed with a visible
  parent starts hidden and `QLayout::addWidget` does not show it. So the pane was empty
  while `rendered()` correctly listed seven blocks — two accounts of the same thing,
  disagreeing, and only a screenshot could tell.
- **Rows were inflated, and only the *indented* ones.** A word-wrapped `QLabel` cannot be
  sized by a layout: `sizeHint()` answers "how tall for a very narrow width", because no
  width is known when a layout asks, and it reported 68px for one line. On top of that,
  `QLayout::getContentsMargins` takes `(left, top, right, bottom)` and the first version
  read it as `(left, right)` — putting a *vertical* margin into the *horizontal* budget,
  which is why the root rows looked right and the replies were 45px and 69px tall. Fixed
  by measuring each body in `resizeEvent` and on a queued pass after a render, since that
  is the only point at which a real width exists.

Two harness faults, both the shape of the bug `PROJECT-STATE.md` warns about:

- `transport.submit(transport.submittedBatches.last())` passes a reference into the very
  list `submit` appends to. The `batchId` had already been destroyed and arrived as an
  empty string, so the writer never matched the answer to its pending entry. It looked
  exactly like a product bug — a late answer that silently did nothing — and the batch is
  now copied first.
- `QSignalSpy(source, …)` where the fixture returns a *reference*. A reference does not
  implicitly become a pointer, and the compiler's error reads as though the class
  hierarchy were wrong, which it was not.

`Enter` sends and `Shift+Enter` breaks the line, through an `eventFilter` rather than a
signal: neither `QPlainTextEdit` nor `QTextEdit` emits `returnPressed` — that is a
`QLineEdit` signal — and every Qt text editor solves this the same way.

The composer holds no block list. It emits `sendRequested` and the pane decides what to
show, because the pane is what has to agree with `ConversationBody`; a composer that also
tracked blocks would be a second account of the conversation's contents.

Validation: dev configure and build with -j 10, all 9 ctest targets passed; tst_shell 58
(up from 40), tst_store_source 29 (up from 26), tst_mainwindow 6, tst_seams 13,
tst_eventlog 40, Foundation 31, zero failures or skips. Release configured and built with
-j 10. A seeded log was read by the real window, a contribution typed into the real
composer and sent by clicking the real button, and the result read back out of
`wave.db`: the eighth event on that conversation, the seventh block, at the end of the
root thread. The offscreen grab was inspected and shows the composed line in place with
the replies still indented beneath.

What this does *not* establish: nothing can yet be edited, replied to or deleted — T-105
through T-107 own those — and the optimistic path's *late* half is exercised only against
a transport that deliberately does not answer, not against a real one.

## 2026-10-05 — T-105: the revision is what the user was shown, so the pane owns it

Editing opens an editor **in place**, in the block's own row, and `ReplaceBody(expected_
revision, body)` carries a revision the pane looked up in the `ConversationView` that
produced the display. Three decisions sit behind that, and each is a place the obvious
implementation is wrong.

**The pane holds the revision, not the body.** `ConversationBody` emits `editCommitted`
with a block and a body and no revision, because the revision is the *host's* answer
about what the user was shown and only the pane knows which read produced it. A body that
cached its own revision would be asserting something across re-reads that it cannot
actually know, and the assertion is precisely what §4.6's conflict detection is built on.

**The revision is taken when the editor opens, not when the edit is committed.** The
editor is where the user stops looking at the view. Taking it afterwards would record
whatever the view says *now* — a different and much weaker claim — and is the shape of
"conflict detection" that looks careful and is broken.

**It is searched in the view, never cached across a read.** A cached revision is a number
from an earlier view; a stale one is stale while looking precise. The test that pins this
is `committingASecondTimeSendsTheNewRevision`: after an accepted edit the host has issued
revision 2, and sending revision 1 again would make every second edit of a session fail.

A tombstone offers **no editor at all**. §4.6 refuses `replace_body` on a deleted block,
so a control that is always refused is worse than no control — and the strike-through
already says why. This is the one place where refusing locally is better than submitting
and reporting, and the difference is that a tombstone can never succeed while other
rejections might.

A rejected edit is reported by *kind*, not by code: `StaleRevision` becomes "someone else
changed this block first", because T-205's job is to make that a conflict the user can
resolve and "the host rejected this operation (code 6)" is not a sentence. Nothing is
re-rendered on refusal, so the pane keeps showing what the host holds — the same rule
everywhere else in this pane, and the thing a refused edit would most naturally violate.

Two harness faults, both the shape this repo keeps hitting:

- `BlockSummary::revision` defaults to `NoRevision`, which *means "does not exist"*. A
  fixture that left it alone made every block look absent and the first revision test
  failed on an assertion about a revision the host never issued. §1.1 puts a block at
  `FirstRevision` immediately after `block.insert`, so the fixture now says so.
- The first pass called `emit blockActivated(...)` from a test, which needs the signal to
  be public and says nothing about the real path. The pane's `beginEditing` /
  `commitEdit` / `cancelEdit` are public because they *are* real operations — anything
  that knows which block a user means can use them — and the click path is a thin slot
  that calls them, so the test and the click take the same road.

Editing is deliberately **not** optimistic. The composer's contribution is rendered before
the host answers because a paragraph the user just typed must not disappear into a round
trip; an edit of existing content has no such need, and rendering the client's hoped-for
text while the host holds something else is the confusion T-103 had to be careful about.
So the pane waits for the source's change signal and shows what the host holds.

Validation: dev configure and build with -j 10, all 9 ctest targets passed; tst_shell 69
(up from 58), tst_store_source 29, tst_mainwindow 6, tst_seams 13, tst_eventlog 40,
Foundation 31, zero failures or skips. Release configured and built with -j 10.

What this does *not* establish: nothing can be replied to or deleted yet (T-106, T-107),
and the stale-revision path is exercised against a transport that refuses on demand — no
real conflict has occurred, because there is only one client.

## 2026-10-05 — T-106: a reply has an anchor and no position, and the signature says so

`ConversationWriter::commitReply(anchor, body)` takes a `BlockId` and a `QString` and
nothing else. **There is no position parameter to misuse** — not a rule about how to
call it, but an absence. §0 rule 2 forbids character offsets and the temptation is to
add "just this once, for inserting at the end" later; a signature without the parameter
is the only version of that rule the compiler enforces.

The optimistic copy is rendered as a **thread anchored to the same block**, which is the
shape the host will fold it into. That is what makes it land in the right place by
construction rather than by a special case in the renderer: §4.5.1 derives a reply's
thread from its anchor's id, so an optimistic reply is already expressed the way the real
one will be, and the existing nesting walk indents it with no knowledge of it existing.

**Reply threads now render under the block they answer, not after the whole thread they
belong to.** The manifest groups replies into a thread rather than nesting them per block
(§4.5.1), so "render each thread as a unit after its parent thread" put a reply to the
first of four blocks below all four. Wave put it directly under the sentence. The renderer
now walks blocks and recurses into the threads that answer each block, which is the
renderer *putting the structure back* — and is still a rendering: the canonical shape is
unchanged, nothing nests, and the recursion carries a visited set so that the one thing
§4.7 forbids (a cycle) degrades to rendering each thread once rather than hanging.

A reply to a **tombstone is allowed**. §4.8 is explicit that replies remain anchored to
a tombstone, and Wave destroyed inline replies in the same action; refusing locally would
make the case the spec names the one this build cannot express.

A **refused reply reopens its editor on the same anchor**. Putting the text back in an
editor for a *different* block is how a retry ends up answering the wrong sentence — which
is exactly the failure a position anchor would cause anyway.

Two defects, and the second is the one worth remembering:

- `renderBody` is in the *pane*, not the body; the first version of the pending-reply loop
  was written into `ConversationBody.cpp` against a comment anchor that only existed
  there, and silently did nothing. The optimistic reply simply did not appear.
- **The Reply button was invisible.** `QLabel` shows itself when text is set on an empty
  label — an accident that saved the block rows. `QPushButton` has no such accident, so
  `new QPushButton(row)` started hidden, `addWidget` did not show it, and the one
  affordance T-106 exists to add was laid out, measured, given a tooltip, and answered
  to correctly by every test that asked for it *by name*. The tests could not see it
  because they look it up by identity; an offscreen screenshot could, and did. Then the
  row measurement was corrected to subtract the button's width, because the body had been
  claiming space the button occupies and the last line of the last block was clipped.

That pair — invisible control, invisible clipping — is the third time a screenshot has
found something no assertion could. Assertions cover what is *true*; they do not cover
what is *visible*, and the difference is exactly where a user meets the program.

Validation: dev configure and build with -j 10, all 9 ctest targets passed; tst_shell 78
(up from 69), tst_store_source 29, tst_mainwindow 6, tst_seams 13, tst_eventlog 40,
Foundation 31, zero failures or skips. Release configured and built with -j 10. A reply
typed into the real reply editor after pressing the real button came back out of
`wave.db` as event 7 with `anchor_block_id` set to a block id and **no offset anywhere in
the payload** — T-106's Done-when, satisfied through the application rather than a test.

What this does *not* establish: deletion is T-107, and a reply's optimistic window is
exercised against a transport that declines to answer rather than a real one.

## 2026-10-05 — T-107: a tombstone is an id and a flag, and the type says so

`ConversationWriter::setDeleted(conversation, block, bool)` replaced a `softDelete` that
took no flag. The one-method form is not tidiness: §4.8 is a **boolean setter** on an
existing block, so a delete and a restore are the same operation with a different
argument, and two methods would let a caller learn a distinction that does not exist —
and each would need its own tests to prove they agree.

The stronger statement is in the test. `deletingABlockCarriesNoBodyTextAndNoPosition`
asserts, at compile time and by member *name*, that `SetDeleted` has no `body`, no
`offset`, no `position` and no `revision`. That is the assertion that would fail first if
someone "fixed" deletion by making it a `replace_body` with the text emptied — a change
which looks equivalent because the block stops being shown, and which silently destroys
the content §4.8 exists to retain. A runtime check on serialised bytes would have needed
`Wave::Store` in a shell test, and a shell test that reaches into the store's canonical
encoding to make a point about the shell is the boundary ADR 0007 exists to hold. So the
check is on the type, at the layer that owns it.

**Deletion is the one write here that is not optimistic.** A contribution and a reply
both render before submission, because a paragraph the user just wrote must not vanish
into a round trip. A tombstone does not: there is no text at stake, the flag travels in a
single operation, and a block that strikes through and un-strikes through is worse than
one that waits a few milliseconds. The log is the truth and the refusal arrives
immediately. This is a deliberate asymmetry and the refusal test pins it, because the
obvious "make it optimistic for consistency" instinct would add a visible flicker.

`Restore` is offered on a tombstone and `Delete` is not — never both. They are the same
operation with a different argument, and offering both invites the reader to think
deleting and restoring were different *kinds* of act, which is the belief that makes
people hesitate to press either one.

## 2026-10-05 — T-107 found a reader bug that no fixture could have found

Clicking the real Delete button against a real `wave.db`, on a wave whose only root block
had a reply under it, removed the anchor from the view and left the reply orphaned at
depth 0. The strike-through was never rendered.

The cause was in `StoreConversationSource`: it dropped any thread with no live blocks,
citing §4.8's "the thread becomes empty and is discarded by the read model". But §4.8's
line describes a thread **nothing points at**, and §4.5.1 says specifically that a
tombstoned anchor "renders as a tombstone with its replies beneath it". The reader had
implemented the general case and broken the specific one, and every test passed:

- the store test for the drop rule seeded a thread with two blocks and tombstoned both,
  with nothing anchored — which is the case §4.8's sentence is actually about;
- the shell's tombstone tests use `ScriptedSource`, which is handed a view directly and
  never reduces a thread to nothing;
- `aDeletedAnchorStillShowsItsReply` did exist, and passed, because the scripted source was
  built with the anchor already deleted and the reply already present — a state the
  reader could not previously produce at all.

The fix keeps the drop rule and narrows it: a thread survives if it has a live block **or**
if a reply thread anchors to one of its blocks. Both halves now have tests, and the second
one asserts the retained tombstone still carries its body — because "retained" is the
whole claim and a tombstone rendered as an empty row would satisfy everything else.

The lesson is the same one as T-106's invisible Reply button, and it is now the third time
it has paid: **a fixture is a statement about what you already believe.** The scripted
source asserted the shape T-107 wanted to produce, so it agreed with every assertion made
against it. The defect lived in the code between the log and the fixture, which is exactly
the code a fixture replaces. Assertions cover what is true of the thing you built; only
running the thing covers whether the thing is right.

## 2026-10-05 — T-111: a title is edited where it is displayed, and replaced rather than added

Clicking the title turns the label into a `QLineEdit` in **its own slot**, via
`QLayout::replaceWidget`. The first version inserted the editor after the label and then
removed the label from the layout — and nothing put the label back when the edit ended. It
was left a floating child of the header at its last geometry, painted *on top of* the
participants line. An offscreen grab showed two titles overlapping. Every test passed,
because every test asked the pane what the title **was** rather than what the screen looked
like, and `renderedTitle()` was correct the whole time.

`replaceWidget` fixes it structurally rather than by adding the put-back that was forgotten:
swapping is one call in each direction, so the undo cannot disagree with the do. The general
lesson is the one from T-106's invisible Reply button and T-107's reader bug, now for the
third time — **the thing you are maintaining is not the thing the user looks at.** A widget's
*value* can be correct while its *geometry* is nonsense, and only one of those two is
reachable by an assertion on the value.

The event filter on the title is also deliberately narrow: it acts on a release whose press
began on the same label, because a drag that started in the body and ended on the title has
selected something, and turning that into a rename would throw the selection away.

**A re-read closes an open rename, and it closes it first.** `setConversation` used to set
the title from the view and *then* call `cancelRename`, which restores the pre-edit title —
so a rename by somebody else arrived, was overwritten with the name the user was looking at,
and vanished. Found by a test named `aReReadDuringARenameClosesTheEditor`, which is what it
says; the ordering inside it was wrong and the name is the honest description of what it
should assert.

Renaming is **optimistic**, unlike T-107's delete. A title that waits for a round trip to
change is a title the application appears not to have heard, and the whole claim of this
task is that a rename feels like an act on an object. A refused rename puts back
`m_titleBeforeRename` — the string that was on screen when the user started typing, not
`m_view->title`, which happens to be the same today and is a second guess the moment a
re-read lands mid-edit.

No `expected_revision`, unlike `replaceBody`. §4.2 is last-write-wins with no merge and says
so; a conflict check there would invent a conflict the operation does not have, and the
refusals would be a client's opinion rather than the host's. §4.2 is also owner-only, which
makes refusal the *ordinary* outcome for most participants — hence a refusal test asserting
the old title comes back and a title is never left on screen that no other reader will see.

Validation: dev configure and build with -j 10, all 9 ctest targets passed; tst_shell 98
(up from 87), tst_store_source 31, tst_mainwindow 6, tst_seams 13, tst_eventlog 40,
Foundation 31, zero failures or skips. Release configured and built with -j 10. The title
was clicked with a synthesised mouse press and renamed with a synthesised Enter on a real
window over a real `wave.db`; the event read back is
`conversation.rename {"title": "Kickoff — revised"}` — no block id, no offset, no revision.
The wave list carried the new name on the next read, which is the "non-message activity
counts" half of the task.

## 2026-10-05 — Reading a wave from the Inbox closed it

Reported by hand, from using the running application: clicking an unread wave in the Inbox
showed nothing. The wave had to be clicked a second time, from All Waves, to see its
contents — by which point §6 had marked it read and it had left the Inbox, which is what made
the second click work and hid the cause.

The chain, all of it correct in isolation:

1. The user clicks the row. `currentChanged` fires, the pane emits `conversationActivated`,
   the window opens the wave.
2. Opening marks it read (§6 — the cursor advances on *opening*, which T-102 got right).
3. `markRead` clears the unread flag and announces it.
4. The list model rebuilds under the **Inbox** filter. The wave is no longer unread, so it is
   no longer in these rows.
5. `endResetModel` invalidates the view's current index, so `currentChanged` fires *again*,
   this time with an invalid one.
6. The handler saw an empty id, concluded "the user deselected", emitted
   `conversationActivated({})`, and the right pane closed.

Step 5 is the whole bug. **`currentChanged` firing with an invalid index means the selection
went away, not that the user asked for it to.** The handler conflated "no selection" with "no
selection because I asked for one".

The fix asks the question it was actually being asked. Before closing, it asks whether the
conversation is still one the **source** lists:

```cpp
if (stillExists(leaving))
    return;   // still here, just not in this list — the wave stays open
```

A list is a *view* of the source. "Not in these rows" is a fact about the view; "not in the
source" is a fact about the world, and only the second one means the wave is gone. `stillExists`
is now one named method used by both handlers that can reach this state, because the first
attempt put the check in `selectionInvalidated` — which never runs, because `currentChanged`
has already reset `m_current` by then.

**§3.1 is what makes the check the right one rather than merely convenient.**
`conversations()` lists what this actor may see, so a wave this actor was removed from is
absent from it — and that *is* a genuine close, with content that must leave the screen. Had
the check been "is it still in the filtered rows", reading out of the Inbox and being removed
from a wave would have been indistinguishable, and one of the two would have had to be wrong.
`aRemovedParticipantStillClosesTheOpenWave` pins the second half, because a fix for this bug
that stopped closing waves would be worse than the bug.

Three tests, and the middle one is the one that matters:

- `openingAnUnreadWaveFromTheInboxDoesNotCloseIt` — drives `openConversationIn`.
- `clickingAnUnreadRowInTheInboxKeepsTheWaveOpen` — drives `selectRow`, which goes through
  `QListView::setCurrentIndex` and the pane's own `currentChanged`. **This is the path a
  user's hand takes**, and it is where the defect lived. A fix in only one door would pass one
  test and miss the bug, which is exactly what my first attempt did.
- `aRemovedParticipantStillClosesTheOpenWave` — the other half.

All three fail at `6cb5ff1` and pass after.

## 2026-10-05 — A false alarm, recorded because it nearly became a "fix"

While hunting the above I reported a second defect: a tombstone row measuring 42px for 51px of
text, clipping the last line of a deleted paragraph. It was measured correctly — `59px`, `51px`
needed — once the event loop had run.

`ConversationBody` measures rows on a pass queued with `QTimer::singleShot(0, …)` after a
render, because a word-wrapped `QLabel` cannot be sized by a layout. **Measuring before that
pass runs reports a row that is briefly too short for its text.** My probe took 8
`processEvents()` turns and got a transient; a sweep at 20 turns showed zero clipped rows at
every width from 700 to 1920, tombstone and live alike, before and after any change.

I reported it as a real bug before checking that it reproduced, and the two "proofs" I reached
for were both worthless: a sweep that differed between the two versions of the code in *no*
case, and a unit test that passed against the broken code and therefore could not fail.

What survived is worth keeping and is not a bug fix. Row height is now computed from
`body->width()` — the label's real width — instead of predicting it from the row's width minus
the author column, the buttons and the spacing. That arithmetic was never *guaranteed* to
equal what the layout grants: it varies with the indent and with which buttons a row carries,
and a tombstone is the one row whose siblings and metrics all differ (italic, and a *Restore*
where a live block has a *Delete*). It happened to agree at every width tried, which is luck
rather than a property. Measuring the thing removes four lines of prediction and with them the
`getContentsMargins(left, top, right, bottom)` ordering trap.

The test that came out of it, `aLongBlockSettlesToARowAsTallAsItsText`, **passes before and
after** — it is a guard and a piece of documentation, not a regression test, and it says so.
Its most useful line is twenty `processEvents()` calls with a comment saying why.

Two lessons, and both are the same one:

- **Reproduce before you report.** A defect you cannot reproduce on demand is a defect you do
  not have. The cost of the false alarm was an hour and a commit message that would have
  described a fix for a non-bug.
- **A test that passes against the broken code is not a test.** Checking that is cheap — stash
  the fix, run the suite, see which tests fail. It is the only step that distinguishes a
  regression test from a decoration.

## 2026-10-05 — T-108: a participant bar that knows membership and nothing else

`ParticipantBar` is handed `QStringList`s of addresses and a list of addresses this client may
offer removal for. It is **not** handed roles, and that is the load-bearing decision of the
task.

`ConversationSource` already documents `participants` as "membership, not roles: the GUI has no
authorisation decisions to make". Adding a role per member would make a widget that knows who
is an owner, and from that moment every affordance it hid or showed would be a *client's
opinion about authorisation* — which `AGENTS.md` reserves to the server, and which §7.3's
refusal discipline exists to prevent. So the consequence is accepted plainly:

**the bar offers a Remove button on every participant it may act on, including the last owner,
whose removal §3.1 will refuse.**

That reads like a bug and is the opposite. A button that is sometimes refused is worse than one
that is never wrong; the alternative — hiding it by guessing at roles — is a guess about
authorisation made by the one component that must not make one. The refusal is reported, and
`theLastOwnerIsOfferedARemoveThatTheHostRefuses` pins the whole sequence.

`MainWindow::setRemovableParticipants` defaults to the **empty** list. A window nobody
configured therefore offers no Remove buttons at all: membership is something you can see
rather than something you can change, until somebody says otherwise. Defaulting to "everybody"
would have made the capability invisible and the buttons always-on.

**Membership changes are not optimistic**, unlike a contribution, a reply or a rename. A
participant the host refused must not appear in the header, and the header is what people use
to decide who they are talking to — a stronger lie than a block being briefly late. So the
field keeps the typed address on failure and the header changes only after a re-read.

The `role` parameter on `addParticipant` exists because §4.3's inverse is "restore the previous
role with `add_participant`": a writer that could only grant `Participant` could not express its
own inverse, and the inverse is what undo needs. The *pane's* default is `Participant`, and
`addingIsSentAsAParticipantNotAsAnOwner` pins it — typing somebody's address is not a grant of
authority.

## 2026-10-05 — T-108: the add row was never deleted, so Add could never be enabled

Found by driving the real window: `field->setText("ada@waves.local"); add->isEnabled()` came
back **false**. The participant field was a dead end.

`rebuild` deleted the participant rows because they were in `m_rows`. The add row was not in
that map — it was created straight into the layout — so every re-read stacked another one.
Three reads meant three `participantAddRow`s and three `participantField`s stacked in the same
column. `findChild` returns the **first** match, so a caller got the oldest field, while the
widget's `m_field`/`m_add` members pointed at the newest. Typing into the visible field
refreshed a button nobody could see; Add stayed disabled; the bar was unusable.

Every one of the 117 tests passed, because all of them drove
`ConversationPane::addParticipant` — the pane's method — rather than the button. The feature was
tested at a layer above the defect, which is the usual way a defect like this survives: the
affordance under test was a different one from the affordance that existed.

Two fixes, both structural rather than defensive:

- `m_addRow` is held so `rebuild` can delete it, and `m_field`/`m_add` are **nulled first** so
  nothing can read text off a widget that is about to be deleted. A dangling `m_field` is how
  the previous version read an orphan.
- The fresh button is put into the right state at construction (`refreshAddEnabled`), because
  the bar's writability outlives a rebuild. Otherwise a re-read between opening a wave and typing
  re-disabled Add and the field became a dead end *again*.

`aReReadDoesNotStackTheAddRow` counts the rows, the field and the button after three re-reads.
Verified by mutation: restoring the buggy version fails it. It was written *after* the fix,
which is the only reason it could be — the original `aReReadRebuildsTheParticipantRowsWholesale`
counted only `participantRow`, which is precisely the widget that was being cleaned up
correctly.

## 2026-10-05 — T-108: a guard, and how I established it was only a guard

`anUnansweredMembershipChangeIsNotReportedAsAFailure` is the fourth test in a row that I tried
to make fail and could not. The obvious mutation — treating `Submission::InFlight` as a refusal
— passes either way, because `ConversationWriter::submitOne` **clears** `lastError()` on the
`InFlight` path, so the fall-through reports an empty string and the assertion cannot tell the
two apart.

The pane branches on the three-valued `submission()` rather than on the `bool` regardless. That
is not for this test: the `bool` is `!= Refused`, so `InFlight` already passes through it, which
makes an `if (submission() == InFlight) return;` guard *dead code today*. Dead code in the path
that decides what a user is told is worse than none. Spelling out all three cases means a future
change giving `InFlight` a non-empty `lastError()` cannot silently turn every pending
submission into a visible failure.

The test says in its own comment that it is a guard and not a regression test. That sentence is
the point: the previous entry in this archive is about a test which passed against the broken
code while being presented as a fix, and the cheapest defence is to say plainly which kind of
test each one is.

## 2026-10-05 — The open wave is a document

Reviewed the stage-1 window against `wave-model.md` and the client the impetus is
reconstructing. The log, the seams, and the CRDT gate are sound. The window is a
chat form: a docked composer, a button on every row, a title list, and an inbox
that drops a wave when you open it. T-109 and T-110, done as written, would have
put a slider on that form and called the gate passed. Stage 2 is "the same UI"
behind a socket, so the form would have become the product.

ADR 0008 keeps the operation set. A block is a paragraph. Several reply points on
one turn are several paragraphs placed with `InsertIntent`, which the host already
resolves. One thread per block stays; the sentence in §4.5.1 that called that
rule "how Wave modelled it" was wrong, and the spec now says so. Wave's several
threads per blip came from several lines in one blip. Two threads on one
paragraph waits for T-404.

Inbox and unread are split. Unread stays `last_seen_event_seq`. Inbox becomes an
archive flag set by Done. Opening writes neither. Playback is
`ConversationSource::conversation(id, upTo)`, so the shell still never sees the
store. The gate is a seven-step script in `ROADMAP.md`. The how is
`docs/plans/2026-10-05-stage1-document-surface.md`.

T-112 is the first code, and it is only the writer. `createConversation` mints a
§1.1 id and sends §4.1. `insertInThread` sends `parent_thread_id` plus an
`InsertIntent`. `appendToRoot` still sends no intent, so the tail cannot name a
neighbour that has already moved. The between-paragraph test fails if that intent
is dropped: the block lands at the end and the ids no longer match. A null host
is refused before a batch exists.

## 2026-10-05 — T-113: the open wave is a column of paragraphs

The chat skin was a docked composer, a "Started by" line, and a Reply and a
Delete on every row. T-113 takes that off. The field that appends to the root
thread sits in the scroll column under the last paragraph, and the spare height
sits under the field. A stretch inside the body puts the field back at the
bottom of the pane.

Reply, Insert below, and Delete or Restore stay real buttons and stay hidden
until the row is revealed. A button that is only not-yet-shown becomes visible
when the window is shown, because a parent's `show()` reveals every child that
was not hidden on purpose. The buttons call `hide()`. The three visibility
tests that used to require the button to be up immediately now reveal the row
first. A test that only finds the button by name would have stayed green.

Insert below sends `insertInThread` on the root thread with
`InsertIntent::after` that paragraph. The optimistic copy is inserted after the
same neighbour, and the test fails if the paragraph is appended instead. The
quiet line still uses `appendToRoot`, which names no neighbour. A reply is
still an anchor and no position.

Consecutive paragraphs by one author share a gutter. A reply between them
breaks the run, so the next paragraph names its author again. The colour is a
shell hash of the address. It is not stored and it is not a role.

A reply thread collapses to a count. The set of collapsed ids lives on the
body and dies with it. The default is expanded, so the existing "replies are
siblings, indented, still rendered" tests keep passing. Skipping a collapsed
thread is not the same as never having seen it: the orphan pass draws anything
the walk did not visit, and the first collapse test failed because the reply
came back at the root. A collapsed thread, and the threads under it, are marked
visited.

Re-rendering still rebuilds every row. That is acceptable until playback
(T-117), and it destroys the editors. The pane copies a draft before the
rebuild and puts it back after, unless the pane has already cleared that
editor — which a commit does before the source answers, so the answer does not
restore a draft over the text the host just stored. A change to a different
block finds the editor still open and has to return the keystrokes. The
collapse re-render is queued. Deleting the toggle inside its own click is how
that button crashes.

Rows are still keyed by block id. Full rebuild of untouched rows is the part
T-117 is not allowed to keep.

Gate steps 2–4 were driven through `MainWindow` against a real `wave.db`: two
tail paragraphs, the middle one inserted between them, a reply under that
middle paragraph, and an in-place edit of the first. The log and the window
agreed. Offscreen `tst_shell` is 126, and the suite is 9/9. T-114 is next.
The stage-1 gate is still the seven-step script, and it is not passed.

## 2026-10-05 — T-114: a face strip, and why Add is a panel and not a menu

`ParticipantBar` stops being a column of full-address rows each with a Remove
on it, and becomes one horizontal row of chips. Label is §1.1's local part, the
full address is the tooltip, and the icon is a painted swatch of
`participantColor` — the same function the paragraph gutter uses, so a reader
learns one color per person across the whole window instead of one per view.
Remove is an action in the chip's own `QMenu`. Add is a chip.

Two of those decisions are worth the reasoning, and one of them is a trap I
walked into.

**The swatch is painted, not `QIcon::fromTheme()`.** This file makes the one
exception to the icon convention and says so. A themed icon answers "what kind
of thing is this"; the chip's icon answers "which person is this", and no icon
theme has an answer for an arbitrary address. The *add* chip does use
`list-add-symbolic`, because that one is "what kind of thing is this" and the
theme has an opinion — but it keeps the word "Add" beside the icon, because a
bare "+" that renders as nothing under a theme that lacks the name is an
affordance nobody can find. That is not hypothetical: the grab shows the icon
resolving here, and it would show nothing at all on a machine without it.

**Add is a `Qt::Popup` panel, and the reason is a refusal.** The obvious
implementation is a `QMenu` with a `QWidgetAction` holding a line edit. Two
things are wrong with it. A dismissed menu *destroys its actions*, and the
pane has to put a refused address back in front of the user so a typo can be
found and corrected — so the thing holding the text has to outlive the
submission. And `QMenu::popup()` blocks, which makes the one control in this
bar undriveable headlessly. The panel is built once in the constructor and only
shown and hidden, so its field survives every submission, it is a child of the
bar (which is what lets `findChild` reach it before it has ever been opened),
and Qt dismisses it on an outside click for free. `Qt::Popup` also turned out
to dismiss it on Escape, which is the third thing below.

**Escape was handled, and the handler was dead code.** I wrote an event filter
that called `closeAddEditor` on `Qt::Key_Escape`, commented that a popover which
cannot be dismissed with the key every other dismissible thing answers to is a
trap, and moved on. The mutation pass deleted the handler outright and every
test stayed green — Qt closes its own popups on Escape. So the handler was dead
code carrying a comment that claimed it was load-bearing, which is worse than
having none. It is gone, and `escapeDismissesTheAddEditorWithoutSendingAnything`
now pins the behaviour *against the platform* rather than against our code,
which is the stronger claim: it cannot be satisfied by a handler we wrote for
the purpose, and if Qt ever changes its mind the test fails and the handler
belongs back.

**The chip order was reversed, and only the geometry noticed.** The strip
inserts each chip before the add chip at a fixed index. Every chip therefore
landed in the same slot and pushed its predecessor right, so a two-member
conversation drew as `sam, clinton`. `participants()` was correct throughout,
because it reads the list rather than the layout — so every assertion about
membership passed, the harness printed the chips in source order because it
prints `participants()`, and only the *x coordinates* disagreed. This is
`ONBOARDING.md` § Traps, first item, in its purest form: a widget's value can be
right while its geometry is nonsense and only the second is on screen. The test
that caught it asserts on `mapTo` after showing the window and giving the event
loop a turn — in an unshown window every child sits at (0, 0) and the test would
have compared two zeroes and concluded anything.

**The strip reshuffled on every launch, and no assertion could ever have
caught it.** Run the harness twice against one `wave.db` and diff: the same two
participants came back as `clinton, sam` and then `sam, clinton`. The projection
holds `participants` in a `QHash` and `StoreConversationSource` iterated it with
`cbegin()`. Qt randomises `qHash`'s seed per process unless `QT_HASH_SEED` says
otherwise, so that iteration order is different in every process. Fixed by
sorting on `joined_seq`, which is a fact of the log and therefore canonical,
rather than on the address, which would have invented a second order that
reshuffles whenever somebody's address changes.

The reason this is T-114's defect and not T-102's is worth recording. Before
this task the header was a *column of full addresses*, which is a set; the test
for a set is `.contains()`, and `reportsTheCreatorAndCurrentParticipants` has
been green and correct the whole time. Turning it into a *row of chips* makes
position the index a reader actually uses — "the blue one" — and an unordered
collection stops being a harmless detail. Found by running the thing twice and
comparing, which is a check no test suite performs on itself. Five runs of the
new `participantsComeBackInJoinOrder` with the sort removed produced three
different orderings.

T-115's digest colours need the same treatment, and the comment in
`StoreConversationSource` says so.

## 2026-10-05 — T-114: the tests that had to move, and one that was vacuous

ADR 0008 predicted this cost: "the shell tests that press always-visible Reply
and Delete buttons get rewritten with the surface they described. That is the
cost of having tested the chat form thoroughly." Three T-108 tests asserted on
the old surface and were rewritten rather than deleted.

`theHeaderShowsEveryParticipantAndHidesWhenThereAreNone` asserted that each
member's **full address** appears in `renderedParticipants()`. That was a real
assertion about a real screen when the strip was a column of addresses, and it
became false the moment the chip shows a local part — which is the entire point
of a chip. So "is in the header" is now `shownAsAFaceChip()`: a member is in
`participants()` *and* has a chip. The summary string holds neither full
address, and a test that reaches for it to ask a membership question is asking
the wrong widget.

`aReReadRebuildsTheParticipantRowsWholesale` counted `participantRow` children
and `aReReadDoesNotStackTheAddRow` counted `participantAddRow` children. Both
count by object name, which is how the second one became **vacuous** for this
task: `noRemoveButtonAppearsForSomebodyThisClientCannotRemove` counted
`participantRemoveButton` children and found zero — which is also what it would
find if the remove affordance had been renamed and the name no longer existed
anywhere. A test that cannot fail when the feature is renamed is not testing the
feature. It now asks the bar, through `offersRemove()` and `menuFor()`, which is
also a better thing to assert: it says what the client offers rather than
enumerating what a class happens to call its children.

Worth noting that the stacked-add-row defect from T-108 is now *structurally*
impossible rather than tested against: the add chip and its editor are built
once in the constructor and never rebuilt, so there is no per-render window in
which a second one could be created. The test survives, and now asserts the
thing the old bug actually looked like from a user's side — that after three
re-reads the field on screen still drives the Add button — rather than a count.

## 2026-10-05 — T-114: a latent bug in the pane, recorded rather than fixed

`ConversationPane::addParticipant`'s `Applied` branch calls `clearPending()`, and
`ParticipantBar::submitPending` has already emptied and closed the editor before
it emitted. So the call is a no-op today. At stage 2 it stops being one:
`InFlight` becomes the ordinary case, a user can reopen the editor and begin
typing a second address while the first submission is in flight, and `submitted`
arriving for the first will wipe the second out of the field.

This is T-202's problem to solve and not T-114's — the fix needs the submission
id the editor was submitted with, which the editor does not record, and
guessing at it here would be exactly the kind of speculative state AGENTS.md
warns against. It is commented at the call site so the next agent finds the
hazard next to a harmless-looking line rather than having to rediscover it.

The mutation pass found this by accident: removing the pane's `clearPending()`
call changed nothing, because `submitPending` closes the editor too. Two owners
for two different events (a submission, and `showNothing` where none happened),
and a test that is satisfied by either. Removing both at once fails
`typingAnAddressIntoTheAddEditorAndSubmittingSendsIt`, which is the end-to-end
property that actually matters.

## 2026-10-05 — T-115: the digest is a value the source derives, and a row is a value the delegate paints

`ConversationSummary` gains a `ConversationDigest`: the newest event **this actor may see**,
its author, and a bounded excerpt. `StoreConversationSource` computes it in one query for the
whole page. The middle pane stops being a column of bare titles, which is what
`wave-impetus.md` says is the failure — "if Alice changes three paragraphs and Bob adds a
participant, those are all *new activity*, despite no new 'message' necessarily existing."

**The derivation is behind the seam, for the same reason `unread` is.** ADR 0007's argument
extends without effort: the consumer asks what the latest change is and does not decide which
event that is, how long an excerpt of it should be, or which operations count as activity. A
model that picked the newest event out of a view it was handed would be a widget reading the
log, and §7.3's "not visible" and "no change" would become the same row. There is a
`static_assert` on `summaryAt`'s shape for exactly this, and the reason it is about `summaryAt`
rather than a new member is that the model's whole surface is "forward the source's value".

**The excerpt is bounded in the source and elided in the widget, and the split is not
arbitrary.** A `block.insert` payload carries a whole paragraph and the middle pane is a list
of rows, so the source bounds it at 160 characters — shipping every body to a list pane is its
own kind of waste. The *pixel* cut is the delegate's, because the source does not know how wide
a row is and must not be told. `simplified()` does the flattening on its own; the explicit
`\n`/`\r`/`\t` replacements that preceded it were dead weight, and the mutation pass is what
established that (removing them changed no test).

**The ceiling is per conversation, and one query could not have done it otherwise.** The
visibility bound arrives as an inlined `VALUES` list because `visibleSeqFor` answers §3.1's
question per conversation. A scalar subquery would have invited applying one conversation's
ceiling to another, and at stage 1 every actor has seen everything — so a version that ignored
the ceiling entirely would pass every test in this repo and describe events a second actor may
not read. `theDigestIsBoundedByWhatTheSecondActorMaySee` lowers `seq_high_water` directly, which
is the only way to reach the code that implements it.

A first attempt at that test asserted that two actors saw different ceilings from one
conversation. They do not, and could not: `seq_high_water` is a fact about the *projection*, and
an actor's own view is bounded separately by the membership predicate. The test failed for the
right reason and now asserts the distinction that exists — one ceiling per conversation, two
conversations at different ceilings — which is the case a shared scalar would actually get wrong.

## 2026-10-05 — T-115: an empty title could not be stored, and the failure said "committed"

`aRenameProducesADigestAndAnEmptyTitleStaysEmpty` failed on `NOT NULL constraint failed:
conversation_state.title`, and the diagnosis was not what it looked like.

`QString()` is **null**; `QString("")` is **empty**. Qt's `QVariant` driver reports a null
`QString` as a null `QVariant`, and a null `QVariant` binds as SQL `NULL` — which
`conversation_state.title`, being `TEXT NOT NULL DEFAULT ''`, rejects. So §4.2's empty title,
the state T-111 exists so an untitled wave can be named rather than called "Untitled", could not
be created or renamed into.

The reason it survived T-008 through T-114 is the reason it is worth writing down: **it failed
silently, and it failed after the log had already accepted the event.** `applyBatch` reported the
write committed, `lastError()` was empty, and the only sign was a `qWarning` from the projection
while the read side went on serving the previous title. A projection that cannot apply a
committed event breaks the invariant the whole design rests on — the log is canonical and replay
reconstructs everything — and the caller was told it had worked.

Fixed with `bindText` in `Bind.h`, next to `bindSeq` and `bindOptionalSeq` because that is the
file whose whole job is "binds SQLite or Qt will get wrong". Every text column a projection
writes goes through it, so the next `TEXT NOT NULL DEFAULT ''` column is covered by
construction rather than by remembering. `block.body` was the other one, and §4.6 lets a
paragraph be emptied, so `anEmptyBodyIsStoredRatherThanDropped` covers it too.

Neither defect was found by reading. Both were found by a test written for a different reason
that happened to ask a question nobody had asked before.

## 2026-10-05 — T-115: `uniformItemSizes` is a coupling, and the row is a value

A digest row is two lines when the title wraps and one when it does not. `uniformItemSizes`
tells the view every row is the same height so it can measure one and not measure any — so with
it on, a wrapped title is clipped and an unwrapped one is padded. **No test that counts rows
notices**, because the rows are all there and all correct. `theRowsAreNotAssumedToBeTheSameHeight`
asserts the flag *and* that two rows genuinely differ in painted height, and the mutation that
turns the flag back on is caught by the first assertion alone.

`ConversationRow` exists so the row's content is assertable without pixels, the same reason
`ConversationBody` exposes `RenderedBlock`. The delegate is a thin painter over it, so
"is the title bold", "how many lines did it wrap to", "what colour is the digest" are all
questions about a value rather than about a screenshot.

Which left one hole, and the mutation pass found it: **a test that asserted the row knows the
actor's colour cannot tell whether the delegate paints it.** Mutating the painted colour to the
base text colour caught nothing, because `digestColor` is computed in `ConversationRowLayout` and
the test read the row. `theDigestIsActuallyPaintedInTheActorsColour` paints into an image and
scans the digest band, which is `ONBOARDING.md` § Traps, first item, one level down: the value
can be right while nothing is drawn. It needs a tolerance rather than equality — glyphs are
antialiased, so a stem pixel is a blend and an exact match on a whole word is a rarity — and it
needs `lastPaintedRow()` rather than the pane's own `renderedRow`, because the delegate painted
at 260px while the pane measures the real viewport, and the two rows are different rows.

**The screenshot said something no assertion could.** Four waves, four digest kinds, all four
digests in the same red because one actor wrote them all, row heights 57/42/42/27, the untitled
wave showing only its digest. All correct. And *unread as bold is very subtle at this font
size* — I could not tell a bold row from a plain one in the image without the harness output
beside it. ADR 0008 asks for the flag as weight rather than a second column, and that is what it
gets, but the gate should look at this with fresh eyes: at this size it may not be enough on its
own. Recorded rather than changed, because a second unread signal is a design decision and the
gate is where that call gets made.

## 2026-10-05 — T-115: two more dead-code findings, and one unreachable branch left honestly untested

Removing the redundant whitespace replacements above was the second time this session that the
mutation pass found code whose comment claimed it was load-bearing and was not — the first being
T-114's Escape handler. The habit is now: write the comment, then ask whether removing the line
changes any test, and believe the answer over the comment.

The opposite case is `digestForEvent`'s `else`, for an event type this version does not know.
It is **unreachable through a store whose projections folded**: `Canonical` resolves the type on
the way in, so an event this version cannot parse never reaches the projection and never becomes
the newest event. Reaching it would need a raw row in the `event` table — a log this version
cannot replay, i.e. a corrupt store rather than a newer feature. So the branch is not tested,
and the code says so rather than implying coverage. It stays because the failure it avoids is not
a blank row but a *plausible* one: an unrecognised event falling through to §4.6's payload
would be rendered as somebody's paragraph. The reachable half of that distinction — `None` versus
a change with no text — is pinned by `aRowWithNoDigestIsStillARow`.

A fourth finding was mine, not the code's: the harness reported `read_state SELECT failed:
Driver not loaded` and it looked exactly like a product defect. It was a missing
`LocalStore::open()` in the throwaway. `ONBOARDING.md` § Traps, item 8, and the reason it is
worth reading twice.

## 2026-10-05 — T-116: the schema was amended before the string, and `CREATE TABLE IF NOT EXISTS` is not a migration

The schema spec says "a schema change is a spec amendment (schema §4), not an edit to a
string", and §2 already carried a note scheduling this column for T-116 without it being in
the DDL. So §2's DDL, its prose, and §3.3's inbox query were amended first, and only then
was `Schema::localDbDdl()` changed. §3.3 had asserted `unread_events` as the ordering key
with no claim it was the Inbox predicate; it now says explicitly that it is not any more,
because that sentence would otherwise have been the kind of thing that is true when written
and quietly relied on afterwards.

**The amended DDL alone would have broken every existing device.** `CREATE TABLE IF NOT
EXISTS` does not add a column to a table that already exists — checked against SQLite 3.53
rather than reasoned about, because that is what T-002 did and it found three errors reading
had not. A `local.db` written by T-008 through T-114, opened with only the new string
applied, still has a three-column `read_state`, and every query naming `archived` fails with
"no such column". So `LocalStore::open` now *gates* on `PRAGMA user_version` where it used to
*stamp* it: version 1 is migrated with `ALTER TABLE ... ADD COLUMN`, the current version is
opened, and a newer one is refused — schema §7's rule for `wave.db`, applied to `local.db`
because the same reasoning holds and harder, since a cursor cannot be un-moved.

The column is added only when `PRAGMA table_info` says it is absent, rather than because the
version implies it. The two can disagree — a file this build created is already at the v2
shape while still stamped 1 until `open` finishes — and inferring from the version is how a
migration runs `ADD COLUMN` on a column that exists and fails.

## 2026-10-05 — T-116: a stale Done silently dropped the archive

`LocalStore::markDone` writes both facts in one statement, because "filed away but still
unread" and "caught up but still in the Inbox" are both states a user cannot act with.

The first version guarded the cursor the way `markSeen` does — `DO UPDATE SET ... WHERE
excluded.last_seen_seq > read_state.last_seen_seq` — and **copied the guard over the whole
update**. SQLite's `ON CONFLICT ... WHERE` filters the update, not individual assignments, so
a Done pressed against a stale view of a conversation whose cursor had already moved on was
discarded entirely: no archive, no cursor move, no error. The wave stayed in the Inbox and
nothing said so.

The comment above that SQL claimed the archive was set unconditionally, which was the belief
the test then checked and found false — so the comment was the reason the test existed. The
fix moves the condition into the assignment: `MAX(read_state.last_seen_seq, excluded...)` for
the cursor, unconditional for the flag, verified against real SQLite in all four cases (stale
Done, fresh Done, and the `INSERT` path for a wave with no row at all).

This is also where the `?4`-twice binding in `markSeen` matters to a reader of `markDone`:
there, the value is bound twice because Qt counts *occurrences* of a numbered parameter. Here
`MAX` reads the excluded value from the row being upserted, so a second bind is a
parameter-count mismatch rather than a redundancy.

## 2026-10-05 — T-116: the tests that had to move, and the one that was backwards

ADR 0008 predicted this cost exactly: "the tests that expect `markRead` on open, get rewritten
with the surface they described. That is the cost of having tested the chat form thoroughly."
Eleven tests moved. The interesting ones are not the ones that merely changed a seeded flag.

`openingAWaveFromTheInboxDoesNotCloseIt` used to assert the harder thing — that opening an
unread wave, which marked it read and so dropped it out of the filtered list, must not close
it. The defect was real, the `stillExists` fix is real, and the test's *premise* is gone:
opening writes nothing now, so there is nothing to survive. The replacement asserts the
stronger property — the list does not move under the reader at all — which removes the hazard
rather than surviving it. `aWaveThatLeavesTheInboxByFilingIsStillOpenAndStillReadable` brings
the hazard back by the one route that still exists, deliberately, so the fix stays tested
against something.

`openingAConversationMarksItRead` becomes `openingAConversationWritesNoReadState`, and its
sign flipped. The old version asserted `readMarks.size() == 1`; the new one asserts *empty*,
and that negative is the whole task: it is the assertion that stops a future agent
"restoring" mark-read-on-open as a bug fix, because it would look like one.

**One assertion was written backwards and it is worth recording.** `openingAConversationWritesNoReadState`
in the store suite asserted `lastSeen(...).has_value()` with the diagnosis "reading a
conversation recorded a cursor". Those contradict each other: the claim under test is that
reading writes *nothing*, so the row must **not** exist. As written the test passed the moment
something *did* write read state — it rewarded the exact defect the task exists to prevent. A
test that rewards the bug it is meant to catch is worse than no test, because it is green.

## 2026-10-05 — T-116: three mutation results that were about the harness, and one that was not

The first pass reported three "nothing failed" results and two of them were my own mistakes,
which is the reason the pass asserts a mutation applied before believing the result.

- Two mutations of `applyConversationFilter` were run against `tst_store_source`, which never
  calls the filter. Run against `tst_shell`, both are caught by six tests each.
- One mutation tried to edit mark-read-on-open, which no longer exists. The faithful mutation
  is to *add it back* — the rule a future agent would reintroduce as a fix — and that is
  caught by six tests including the two rewritten above.
- One was real: disabling `markDone`'s unset-actor guard changed nothing. `conversations()` has
  the same guard and is covered; the write path was not, and a write is the worse of the two to
  get wrong. `doneRefusesWithoutALocalActor` now covers it.

One gap is left standing and documented rather than papered over. Deleting `markDone`'s
`if (!visible.has_value())` early return leaves `*visible` dereferencing an empty
`std::optional` — undefined behaviour rather than a wrong answer, so a suite watching for the
wrong answer sees nothing happen and passes. Threading a `NoSeq` sentinel through would make
it catchable and is the one thing `Types.h` says not to do for absent values.

## 2026-10-05 — T-116: the screenshot found an 830-pixel-wide button

Done was added to the header with `addStretch(1)` and then `addWidget(m_done)`, which gave the
button every remaining pixel of the pane. Its text was right, its enabled state was right, its
effect was right, and every assertion passed on geometry that is nonsense — `ONBOARDING.md` §
Traps, first item, the sixth time this project has paid it.

Fixed with three words: the stretch goes before the widget and the widget gets
`Qt::AlignRight`. The harness now prints the button's geometry beside the pane's, so the next
one of these is a number rather than a picture.

The same grab also confirmed the product rule from the outside: after Done, the filed wave was
absent from the Inbox, the **read-but-never-filed** wave was still in it, and the filed wave
stayed open in the right pane with its button reading "Filed" and disabled. That second case is
the one the old `unread` filter hid entirely.

## 2026-10-05 — T-117: the fold disclosed a private paragraph, and only a mutation found it

The first playback implementation folded the log up to whatever `upTo` the scrubber held. It
was correct against every test I wrote, because every test used one actor who could see the
whole conversation. Then the mutation pass weakened `const Seq cut = upTo.value < visible->value
? upTo : *visible;` to `const Seq cut = upTo;` and `aScrubCannotSeePastWhatTheActorMaySee`
failed with sam's view containing Clinton's private paragraph.

This is §9.2 and ADR 0007 meeting a number. The read is *for* an actor, so the sequence it is
cut at is not a position in the log but a position in **what that actor may see**. Two
properties fell out of writing that down:

- The clamp is `min(upTo, visibleSeq)`, and it is not a defensive nicety: without it, dragging a
  slider is an authorisation bypass. Any future "simplification" of that line is a security
  change, not a refactor.
- The head fast path — serve from the live projection instead of re-folding — is only correct if
  the projection's frontier *is* the actor's ceiling. If a projection was built for one actor and
  handed to another, the fast path silently returns too much. So the fast path checks the
  frontier and the fold path clamps, and both are asserted by the same test.

The test that catches it is the one worth keeping: it asks sam to scrub *past* his ceiling and
asserts the private body is absent. A scrubber has no upper bound of its own; the bound comes
from the ACL, and the widget does not know it.

## 2026-10-05 — T-117: `headActivity` is what makes "at the head" a fact rather than a flag

The pane needs to know whether it is showing the newest state, to decide whether the document,
Done, the face strip and the composer may be written. Three implementations are wrong. A
remembered bool is wrong twice a day. A separate "is at head" from the source duplicates
`lastActivity` and drifts. The view already knows: it carries both ends of the scrubber's range,
and they are equal exactly when you are at the head.

That also removed an ordering bug I introduced in the same task. `m_atHead` was computed beside
the Done button, halfway down `setConversation` — so `m_participants->setWritable(...)` above it
read the *previous* view's answer and left the face strip writable while the reader was scrubbed.
Every existing assertion still passed, because none of them used a writable fixture: with no
writer, `setWritable(m_writer != nullptr)` and `setWritable(m_writer != nullptr && m_atHead)` are
the same value. The mutation pass reported the gap, the test was rewritten with a writable
window, and the ordering fault surfaced immediately.

The rule that came out of it: **a flag that other decisions depend on is computed before the first
of them, and the only way to guarantee that is to put it at the top.** Not to remember the order.

## 2026-10-05 — T-117: the greyed-out composer was lying, and a disabled widget is where you read the reason

Driving the real window against a real `wave.db` — not the suite, which was green — the scrubbed
composer read **"Open a wave to add to it."** over a wave that was plainly open. The field was
correctly closed; the sentence was wrong, and it blamed the reader for something that was not
their mistake.

The cause is a genuine modelling gap rather than a missing string. The pane passes
`std::nullopt` to `ConversationComposer::setConversation()` whenever it scrubs back, so "no wave
is open" and "a wave is open and this is an earlier state of it" arrive as the same value, and
the composer infers the first. It cannot know better: `setAtHead` did not exist.

So the pane now says so explicitly, from the same `m_atHead` it gives the playback bar and the
body — all three agree by construction rather than by being kept in step. It also gates
`isWritable()`, because the guard is there for the case where the pane is wrong; `isSendable()`
was already false off the head for two reasons at once, so no mutation of either could be
observed. `theComposerRefusesToAppendOffTheHeadEvenIfAnIdSurvives` asks the composer directly
with an id and a writer, because the pane cannot be relied on to make the second guard matter.

The test asserts *which* reason it gives, not merely that the field is disabled. Every test in
this task before that one would have passed over the bug.

## 2026-10-05 — T-117: a comment that promised a bounded query, and a test that slept for 20 ms

Two things found while finishing, both about a claim being wrong rather than about behaviour.

**`eventsUpTo` read the whole conversation and filtered in C++**, under a comment explaining why
SQLite could use the primary key for *both* bounds. Identical output, and the comment was the
opposite of the truth, on the one operation that repeats — the play timer asks for a prefix every
tick. `readRange` now takes an optional upper bound and puts it in the `WHERE` clause; dropping it
is caught by four tests including the disclosure one.

**A stale comment named the wrong owner.** `ConversationProjection.h` said `LocalTransport` uses
a throwaway for playback. It was true when playback arrived as a transport operation; ADR 0007
moved it behind `ConversationSource` and the header kept the sentence. A comment naming the wrong
class is worse than no comment, because the next reader goes looking for the flag in a class that
has nothing to do with it.

And **a test failed intermittently**: `QTest::qWait(20)` waiting for a 5 ms timer, asserting the
position had moved. On a loaded machine the timer had not fired and the position was still 1 —
which says nothing about playback and everything about the scheduler. It now waits on the
condition with `QTRY_VERIFY_WITH_TIMEOUT`, and then asserts the cuts playback *asked for* —
exactly `2, 3, 4`, in order — rather than how long it took. That is a stronger claim than the
sleep was: a player that jumped 1→4 in one tick would render three states to nobody, and only the
second assertion notices.

The same task's harness drove Play with a `QCoreApplication::processEvents` loop and the
position never moved, which read exactly like a broken timer. `processEvents` returns once the
queue is empty and never runs the dispatcher's timer wait; a `QEventLoop` is what the application
actually has when a user clicks Play. Worth writing down because the symptom points confidently
at the wrong layer.

## 2026-10-05 — T-117: the mutation pass, and the one result left standing

Nineteen mutations. Eighteen caught. The survivor is §9.2's forbidden mutation — playback folding
into the live projection — and it is **unobservable by construction**: the live projection's reads
go through its memory, and the writes it would perform are idempotent re-applications of the same
events, so the head and the row count come out identical either way. `aScrubIsInvisibleToTheLive
Projection` asserts the observable edge of the guarantee, the in-memory frontier. The real
guarantee is structural: playback is handed a *different object with no connection*, so there is
no flag to forget to set. A mutation that cannot be observed is not a gap in the suite; it is
evidence that the design moved the property somewhere it cannot be violated.

Three results were about the harness, and each was a way of being fooled rather than a way of
being careful:

- Two mutations of one of several identical `>=` comparisons reported NOTHING FAILED over a
  genuinely broken stop, because `onTick` checks the head both before and after incrementing.
  Mutating every occurrence, or none.
- Restoring the source after the last mutation without rebuilding left the mutated object files
  linked, and ctest then reported three failures that were not in the tree. The script rebuilds at
  the end now, and that failure cost a confusing detour because the tests were *right* about a
  tree that no longer existed.
- A test that only asked whether the composer's disabled state could not see the sentence it was
  displaying.

One process note, offered rather than acted on: `PROJECT-STATE.md` says "~30 lines" and had reached
67 before this task, mostly because each session appends a lesson to it. This one trimmed rather
than added, but the honest fix is to let the archive hold the reasoning and keep the state file to
where we are. It is not this task's business to delete other sessions' lessons.

## 2026-10-05 — Stage 1 gate: all seven steps, and two bugs in the script that ran them

The gate passed. `ROADMAP.md`'s seven-step script, run as written in one window, offline,
against a real `wave.db` built by `EventStore` and read back through `LocalStore` — no stubs and
no mocked widget. 24 checks. Then re-run under AddressSanitizer, which reported nothing. The
three-pane form built by T-101–T-111 never passed this; T-112 through T-117 replaced it, and the
replacement is what got checked.

| Step | What it proved |
|---|---|
| 1 Create | `createConversation` and the header both name the wave |
| 2 Three paragraphs, second between | order is `first, second, third` — the anchoring case, not an append |
| 3 Reply under the middle, soft-delete the anchor | anchor renders struck through, reply still beneath it, `1 reply` collapsed |
| 4 Edit in place | one event written, body and revision both replaced |
| 5 Add a participant; last owner refused | sam joins and leaves; Remove is *offered* on the only member and §3.1 refuses |
| 6 Done | Inbox empties, All keeps it, not unread; the button reads "Filed" and is off |
| 7 Scrub before the edit | earlier text shown, document/Done/strip closed, a write reaches nothing, head restores, Play walks 1→9 and stops |

Step 5 is the one worth reading twice, because "offered and refused" is two different owners.
`ParticipantBar` is offered Remove on the only member *on purpose*: it holds a capability list and
has no idea who an owner is, and a widget that knew would be deciding authorisation. §3.1 is the
server's rule and it refused. The harness asserted both halves — `offersRemove()` true, then the
member still present afterwards.

### The gate script had two bugs, and both looked like product failures

**A range-for over an accessor that returns by value.** The transcript helper iterated
`pane->conversation()->participants`. `ConversationPane::conversation()` returns
`std::optional<ConversationView>` **by value**, so the range-for bound iterators into a temporary
destroyed at the end of the range-init expression. It read freed stack and corrupted the heap:
the process aborted inside `malloc` for an unrelated `QByteArray` two steps later, with the
backtrace pointing at `i18n()` in `PlaybackBar::refreshLabel` and nothing whatsoever to do with
the actual fault. Nothing in `src/` does this — worth re-grepping whenever an accessor's return
type changes shape. It is the same family as `ONBOARDING.md`'s fixed-name scratch connection: a
lifetime that outlives its owner, noticed somewhere else entirely.

**"Before the edit" is not "one before the head".** Step 7 computed `headActivity - 1` at the
moment it ran. By then steps 5 and 6 had written three more events, so the edit was three back
and the scrub landed *after* it — a FAIL against a perfectly correct product. The gate says "scrub
to before the edit", and that sequence is a fact about the edit, not a constant offset from
wherever the head happens to be when you get round to asking. Captured from
`lastActivity` immediately before the edit, which is the only value that means the sentence.

Both are worth writing down because the gate is a *script*, and a script with a wrong assumption
reports the product's verdict on the script's question. The gate's own first draft had three.

### One thing the gate did not check, on purpose

The wave list keeps showing the live digest while the document beside it is scrubbed back. That is
deliberate and not yet argued anywhere: playback is a read on *one open conversation's* document
(ADR 0007, T-117), and the list summarises every conversation including ones this reader is not
inside. Rewinding the list because one row's document is historical would be a different rule, and
a stranger one — you would lose sight of what happened elsewhere while reading the past of one
wave. It is noted here rather than decided, because stage 2 changes the question: with a live
server, "what is new" is not something the client should be holding still.

## 2026-10-05 — T-201: the server owns the log, and the credential store is three decisions

Stage 2's first task, and the two questions in it are worth writing down because both had an
obvious wrong answer.

### The server links `Wave::Store` rather than getting its own storage

The server owns the canonical log from here. The obvious alternative — a separate server-side
persistence layer — looks cleaner: the host never links code that also runs in a client. It is
the wrong trade here, because the canonical *encoding* would then have two implementations that
must agree byte for byte, and a disagreement there is a fork of the log rather than a bug report.
Reusing `EventStore` means the server cannot drift from the client's idea of what an event is,
because it *is* that code — including the hash chain and the conformance suite that already
passes.

The client's `wave.db` does not go away. It becomes a cache over the server's log, which is
exactly what `AGENTS.md` says a snapshot is; stage 1 simply had the client playing both roles.

### `server.db` is a different file, and not `LocalStore`

Three reasons, and the third is the one that would have bitten:

1. The log is append-only and hash-chained; sessions expire and users get disabled. Mutable
   rows do not belong in a file whose integrity argument is immutability.
2. "Drop every session" and "reset the log" must not be the same operation. The first is a
   Tuesday; the second destroys history.
3. `LocalStore` is *deliberately disposable* — §6 read state is per-device and never federated,
   and a reinstall legitimately marks everything unread again. Credentials are the opposite.
   Reusing that class would have put credentials next to a class whose header explains that its
   contents are throwaway, and the next reader would reasonably infer they were too. It is also
   how you end up treating `CREATE TABLE IF NOT EXISTS` as a migration, which this project has
   already paid for once.

### Argon2id for passwords, SHA-256 for tokens, and why they disagree

Both hashes are in one file and deliberately have different costs.

- **Passwords: Argon2id**, system `libargon2`, encoded form so `m`, `t` and `p` travel with the
  hash and the work factor can be raised later without invalidating anybody. 64 MiB and three
  passes. Not `QCryptographicHash` — that is a fast hash, the wrong tool for a guessable secret,
  and the most common way a password store gets cracked. `CMakeLists.txt` refuses to configure
  without `argon2.h` rather than falling back, because a build that quietly used a fast hash
  would be worse than a build that does not build.
- **Tokens: SHA-256.** 32 bytes of `QRandomGenerator`, stored only as a digest. There is nothing
  to *guess* about that — only to replay — so a work factor buys nothing and costs the server a
  64 MiB allocation per request. And storing the digest is what makes a stolen `server.db` a
  list of user *names* rather than a list of live logins.

Three refusals for one login, and that is the point: an unknown user, a wrong password and a
disabled account all produce the same answer. Anything that tells them apart — a different
error, a different return type, a measurable pause — is an account-existence oracle, and at stage
2 that is a leak rather than a hypothesis.

### The registry has no table, and a test says so

`EventStore::conversations()` already answers "which conversations exist". A registry table would
be a second source of truth, and the failure it permits is not a stale row — it is a conversation
that exists for the server and for nobody else, which is an authorisation bug wearing the costume
of a cache. `theRegistryHasNoTableOfItsOwnToDisagreeWith` reads `sqlite_master` and fails if a
conversation table ever appears.

### Five mutations, five caught, and the security ones matter

Rewriting the token insert to store it verbatim, making the password check always succeed,
dropping the expiry predicate, ignoring `disabled`, and making a duplicate `createUser` report
success: each is caught, by at least one test and usually six. The one that failed to *build* was
my mutation's fault, not the test's — the same failure mode as the three from stage 1's pass, and
the reason every mutation script asserts it applied.

### Three defects in my own work, all found by running the thing

**A hand-rolled DDL splitter.** T-201's first `UserStore::open` split the schema on newlines and
executed each line. A multi-line `CREATE TABLE … ) STRICT;` cannot survive that, so every single
run failed with `incomplete input`. `LocalStore` already says why there is one implementation —
"so there is one multi-statement implementation rather than two that can drift" — and I wrote the
second one on the same afternoon. `Schema::applyDdl` is what it uses now.

**The fixture never opened the store under test**, and four tests failed on `createUser` returning
nothing. At a glance that reads as `createUser` being broken. It also asserted
`!fixture.users.isOpen()` on the first test, which had been written as a check and was really a
wish.

**Three test bugs in a row**, each of which read as a product defect: two unbound `?`
placeholders reported "cannot read the user table" (the storage claim is untested, so the
diagnosis has to say that rather than implying corruption); a purge test that aged out its own
only session, so its precondition was false; and an age-out predicate of `expires_at < now` that
matches nothing, because a session with a one-second life expires in the *future*.

The common shape: every one of these asserted something true of the world as it wished it were,
and the harness had to be debugged before the product could be. That is the same lesson as the
stage 1 gate's script, and it is why `ONBOARDING.md` keeps telling me to run the real thing.

## 2026-10-05 — T-202: the second implementation, and what only two clients could show

T-202 is the task that decides whether T-003's interface is right, because a second
implementation is the only way to find out. Three things are worth writing down.

### The wire carries the canonical bytes, and checks them on receipt

An operation and an event travel as the exact bytes `Canonical::payloadBytes` produced, inside a
**JSON string**, and the receiver rebuilds the operation, recomputes `Canonical::eventId`, and
refuses the frame if it disagrees with the `event_id` that arrived with it.

The string is load-bearing and the first draft got it wrong. A bare payload cannot be decoded at
all — `decodePayload` is keyed by type, and a `block.insert`'s canonical bytes do not say they
are one — so each operation is `{type, payload}`, the shape an event already used. The string
matters for a subtler reason: `QJsonDocument` round-trips a JSON *string* faithfully but not a
JSON *value*. A number, a key order or a `\uXXXX` escape can all come back different, and one
differing byte is a different canonical encoding and therefore a different `event_id`. So as a
value, the id check would have been comparing two things this codec had mangled in different
ways; as a string, the bytes arrive intact and the check is real.

`rejectionReasonFromId` is new to wavecore because the codec needs it, and it refuses an unknown
id rather than defaulting. The tempting `*out = StaleRevision; return true;` fallback — added to
quiet a switch warning — would make an unknown reason from a future peer read as a stale revision,
and a client told "stale revision" rolls the user's edit back.

### Outcomes come back by signal, so the server routes by `batchId`

`LocalTransport` emits `batchResolved`; it does not return anything. The socket server registers
the submitting peer under the batch id *before* calling `submit`, because the transport answers
during the call. A server that reached for a return value would be the one implementation of the
seam that does not believe the seam is asynchronous — which is exactly the mistake a second
implementation exists to expose.

### Three defects, and the first one needed two clients to appear

**The delivery cursor was one map for the whole server.** The first subscriber to arrive consumed
a conversation's history and every subscriber after was told the conversation was empty. Every
one-client test passed. The cursor now belongs to the **peer**, because a cursor is a fact about a
reader, and sharing one makes delivery depend on who asked first — not a thing a host may do.

**A batch that did not arrive over the socket was never delivered.** `onBatchResolved` returned
early when no peer was waiting for that batch id, so a write submitted any other way was committed
and silent. The reply and the delivery are now two separate questions: the reply goes to the
submitting peer if it is still here, the delivery goes to subscribers whoever wrote, because
subscribers are owed what is in the log rather than what arrived by WebSocket.

**A refused token was kept.** `hasToken()` answered true after the host had already rejected it,
so every later `connectToHost()` replayed a bad token and went nowhere.

And two of the failures were my own tests rather than the product, which is now the pattern I
expect from new work in this area:

- `QVERIFY2`'s reason is evaluated **even when the assertion passes** — it is a function
  argument. `QVERIFY2(!failure.has_value(), qPrintable(failure->reason))` dereferenced an empty
  optional on the *passing* path and aborted in `initTestCase`. A diagnosis that cannot be
  computed safely is a diagnosis that will crash the suite when things are working.
- "Wait until the client is Offline" was satisfied at t=0, before a connection had been
  attempted, so it passed without the server ever seeing the bad token. It now asserts the client
  **never becomes** Online.

### The honest gap, stated rather than implied — and corrected afterwards

**First written, and wrong:** I recorded that "§3.1's ACL is T-206 and is not implemented". That
was too broad and, worse, too vague about where the hole is. It is worth recording the correction
because the wrong version was the comfortable one.

What is actually true:

- **The store enforces §3.1 on both paths.** `visibleSeqFor` answers "not visible" for a
  non-member, so `conversation()` and `conversations()` return nothing; and
  `HostValidator::mayWriteBlocks` refuses one, which is a `Refusal` and carries no detail.
- **`SocketServer` does not enforce it on the read path.** `handleRequest` and `handleSubscribe`
  check *hosting* and nothing else, so an authenticated non-member can request any conversation
  this server holds and will be sent the events. **That is a live disclosure over the wire, and it
  is T-206.**

T-203 found it. Its two-client tests forgot to add sam as a participant, and sam came back
**refused** rather than rejected — which read as "the server refuses edits" and was actually §3.1
working and the fixture being wrong. Had I not assumed the ACL was absent, that failure would have
been filed as a server bug.

The lesson generalises past this task: *"§3.1 is not implemented"* is the kind of sentence that
makes a reader stop looking, and this repository had written it three times. The specific claim —
*which* path enforces it, and *which* does not — is the useful one.

`theLogIsTheCanonicalLogAndTheWireAgreesWithIt` compares delivered events to committed events as
**canonical bytes**, not with `Event::operator==` — that operator is `= default` on a struct
holding a `std::variant` of operations that have no `==` of their own, so it does not compile,
and the bytes are the better assertion anyway.

## 2026-10-05 — T-203: the mechanism existed, and the task was mostly saying so out loud

§4.6's `revision` is a per-block counter the host increments, `applyBatch` runs in a
transaction, and the inversion test already asserted the counter never moves backwards. So T-203
was not a missing increment. It was that stage 2's *shape* — several clients, one host — makes
four properties matter that stage 1 had no reason to state, and nothing yet said they held.

**A client cannot choose its revision, structurally.** The payload is `block_id`, `body`,
`body_format`, `expected_revision`, and there is no field for the new revision. That is the
single-writer rule, and it is worth a test: a bare `revision` member would be a protocol
amendment and an alarming one, because it would let two clients name the same revision for
different bodies — the exact collision `expected_revision` exists to detect.

**An invented `expected_revision` is a rejection, not an accommodation.** A client claiming
revision 999 must be refused, and — this is the part worth stating — must leave the log alone.
Nothing tested either before.

**Concurrency is per block.** Two clients editing different paragraphs both succeed. A server
that serialised revisions per *conversation* would be the more tempting implementation and the
wrong one: it rejects legitimate simultaneous work, which is the cost Wave paid for years.

**The counter goes forwards across an inversion, not just nowhere backwards.** The existing
assertion was `>=`. §4.6's MUST NOT is about a counter left where it was, because then the
undone edit's own number could be minted again by somebody else.

Two mutations of the increment — removing it, and deriving it from the client's claim — are each
caught by five tests. The second is the interesting one: it is the plausible wrong
implementation, and it differs from the right one by a single expression.

## 2026-10-05 — T-203: a refusal where a conflict was expected, and the wrong sentence I had written

The two-client test failed with sam's edit **refused** rather than rejected. He had never been
added as a participant, so `HostValidator::mayWriteBlocks` did exactly its job. My fixture was
wrong and the product was right.

That is only interesting because of what I had already written down. Three separate documents
carried the sentence *"§3.1's ACL is T-206 and is not implemented."* If I had believed my own
note, that failure would have been filed as "the server refuses edits", which is a severe and
wrong bug report, and it would have sent the next reader looking in the authorisation code
instead of in the fixture.

What is actually true, and what is now what the documents say:

- **The store enforces §3.1 on both paths.** `visibleSeqFor` answers "not visible" for a
  non-member, so the reads return nothing; `HostValidator::mayWriteBlocks` refuses one.
- **`SocketServer` enforces it on writes** — they go through the store — **but not on reads.**
  `handleRequest` and `handleSubscribe` check *hosting* and nothing more.

So an authenticated non-member can ask the server for any conversation it holds and will be sent
the events. That is a live disclosure over the wire, and it is **T-206**. It is recorded in
`PROJECT-STATE`'s carry-forward, in the handoff, in the stage 2 plan, and in a comment on the one
socket test that covers the hosting check — deliberately in the *one* test that will need updating
when T-206 closes it, and not asserted either way, because a test that pinned the leaking
behaviour would be a test protecting the hole.

The generalisable lesson, and the reason this is worth two sections rather than a footnote:
**"§3.1 is not implemented" is the kind of sentence that stops a reader looking.** The specific
claim — *which* path enforces it and which does not — is the one that finds the bug.

## 2026-10-05 — T-203: the seam guard caught the include, which is what it is for

Adding `qHash` for `Counter<Tag>` (so a test could prove no two events share a `seq`) needed
`<qhash.h>`, and `tst_seam_independence` failed the required suite: *Types.h includes
non-allowlisted header qhash.h*.

The tempting move was to add `qhash.h` to the allowlist. The guard is a reviewable list, and
editing a guard to make your own change pass is the one thing it exists to prevent. `QHash` was
already allowlisted — it is the class header, and `qhash.h` is the C one behind it — so the
include the build actually wanted was available and the guard had simply caught me reaching past
it. Changed to `<QHash>`, and all 12 targets pass.

Two things also came out of the coding rather than the design, both recorded because they are the
kind of thing that recurs:

- **Unqualified `qHash` inside `namespace Wave` never reaches Qt's overloads.** Name lookup finds
  `Wave::qHash` and stops. The inner call needs `::qHash`, and the error message is about
  `size_t&` — which has nothing to do with anything written on that line.
- **`Counter` needs a hash generically, not per tag.** A per-tag list is a list to forget; the
  only ways to get a `QSet<Seq>` were to add `Seq` by hand or to stop asserting that no two events
  share a sequence number.

## 2026-10-05 — T-204, part one: a client needs a door into the store that is not the writer's door

Half of T-204, committed as half. The missing piece before anything else could happen: from
stage 2 the client does not write the log, and `EventStore::append` is a **host** operation
wearing a client's interface — it computes `seq`, `recorded_at`, `event_id` and both chain
hashes. A client that kept calling it would author a second history beside the server's, and the
two would agree until they didn't.

So `EventStore::ingestDelivered(events)` is the other door, and it **verifies** rather than
assigns: `event_id` must match these bytes, `seq` must be the immediate successor (or already
held, which is §7.1's idempotent retry and a *success*), `prev_hash` must be what this cache
holds at `seq - 1`, and `history_hash` must be reproducible from its own bytes. All of it in one
transaction.

Seven tests, and the interesting ones are the forgeries: a body rewritten in transit under
someone else's `event_id`; a self-consistent history that chains onto genesis rather than onto
this cache; a claimed `history_hash` the cache cannot reproduce; a batch spanning two
conversations.

### The bug my own tests caught in my own new code

Five of the six refusal paths returned `Failed` **without rolling back**. Qt commits an open
transaction when the connection goes away, so a *refused* ingest wrote its rows anyway — the
precise failure the method exists to prevent, and the one
`ingestRefusesAGapAndWritesNothing` was written to catch. Every refusal now goes through a
single `refuse()` that rolls back first.

`ingestRefusesAGapAndWritesNothing` was written **before** the fix, deliberately. A refusal test
written after the code it justifies is a description, not a test.

### A gap in `seq` is refused, and that is a deferral I am choosing not to hide

`WaveTransport` is explicit: gaps "are legal in the result and must not be treated as
corruption: a gap is what an ACL-filtered event looks like to an actor who cannot see it" (§2).
`ingestDelivered` refuses one.

That is correct for what the host sends today, which is contiguous, and wrong the moment T-206
makes the host filter per actor. It is not a small relaxation, and the reason is the chain: an
event after a gap cannot be chained onto anything this cache holds, so its `prev_hash` cannot be
verified and its `history_hash` cannot be reproduced. Accepting it means the cache holds a
history it cannot check — and then something has to say so out loud, because playback would
otherwise trust a chain that was never verified.

Refusing fails closed and writes nothing, which is the safe direction for the method whose entire
job is deciding what becomes permanent local history. So it stands, it is asserted, and the
assertion's comment says what it is giving up. **T-206 settles it**, and the shape of the answer
is: an unverifiable link is a fact the cache records, and playback reports where its chain stops
being checkable.

## 2026-10-05 — T-204, part one: three ways a test fixture lies about the protocol

Two of the seven ingest tests failed before the code under test ever ran, both in ways that read
as product defects.

**Block ids are globally unique, not per conversation.** The mixed-batch fixture built two
conversations using `blockFor(1)` and `blockFor(2)` for both. The second conversation's insert
was refused, its log came back empty, and the test then called `first()` on an empty `QList` —
a `QFATAL` that took the whole suite down rather than failing one test.

**A conversation tag has to be hexadecimal.** `conversationFor` zero-pads its tag into the 32
lowercase hex characters §1.1 demands, so `"other"` produces an id the validator rejects. The
create is then refused and the conversation is simply never built. `"cafe"` works and `"other"`
does not, which is not a distinction anybody would guess. The tag is now `"beef"`, and the helper
says why.

## 2026-10-05 — A docs audit, and the reason it found so much

Asked whether the documentation was up to date, consistent, and purged of stale claims. It was
none of those, and the worst of it was in the two files that matter most.

| File | What was wrong |
|---|---|
| `README.md` | "Stage 1 has not started; next is T-101" — four stages and a gate out of date, on the front door. Counts said 7/7 and event-log 40. The layout block omitted `docs/plans/` and described `docs/handoff/` as only notes to other projects. |
| `AGENTS.md` | **"Baseline after T-008: 7/7 ctest targets pass"** and "Next task: T-202", both long since edited in a previous session. |
| `docs/ONBOARDING.md` | Listed `event-log 47` **and** `event-log 40` in one sentence; still called the server library `waveserverdb`/`Wave::ServerDB` after the rename. |
| `docs/PROJECT-STATE.md` | `event-log 47` where it was 54. |
| stage 2 plan | Its T-201 footer said the target was `waveserverdb`; its own T-202 footer said it had been renamed to `waveserver`. Contradictory in one document. |

**The AGENTS.md one is the lesson, and it is the same failure as everything else this file
records.** I had "updated" that baseline earlier in the session with a Python `str.replace`, and
`str.replace` does not fail when the anchor is absent — it does nothing and reports success. So a
change I believed I had made was never made, and I found it a few hours later by grepping.

That is the *same* defect as the mutation `sed` that matched nothing, which I have now caught
three separate times and written about twice. The difference is that it was aimed at a document
rather than a test, so there was no failing assertion to point at it — only a claim in a file
somebody would believe.

So the edits above were made through a helper that raises if an anchor is not found, and every one
was verified by re-reading the line afterwards. Worth generalising to the ritual's document edits:
**a documentation change with no test is a change with no check**, and the only cheap check is
grepping for the sentence you meant to write.

`AGENTS.md`'s own rule — "an assertion without a diagnosis is a bug in the assertion" — extends to
a claim without a check, and a number in a document is a claim about a build.

### PROJECT-STATE was 120 lines and promised ~30

Trimming it to 80 removed only duplication with ONBOARDING § Traps; every unique fact stayed,
including one (`joined_seq` as the source of join order) that the first cut of the trim dropped
and that the "did the trim lose anything" check caught.

Going further would mean deleting lessons somebody earned, so the remaining gap is now stated in
the file itself under § Trim rather than left as a quiet lie in a header. It is not this audit's
call to make silently.

---

## 2026-10-06 — T-204: the client's read model is a cache, and the cache is not a transport

**What was decided.** `Wave::LogCache` (`src/store/include/wave/LogCache.h`) is the client's
local copy of the host's log and the read model folded over it. It owns the SQLite connection and
the per-conversation `ConversationProjection`s, ingests delivered events through
`EventStore::ingestDelivered`, and emits `cacheAdvanced` after folding. `StoreConversationSource`
takes `LogCache *` and `WaveTransport *` and names neither `LocalTransport` nor `EventStore`.
`LocalTransport` folds through a shared cache and keeps `projectionFor()`/`connection()` as
forwards, so no stage-1 call site changed. `main.cpp` takes `--server <ws url>` (or
`WAVE_SERVER`) and `WAVE_PASSWORD`; without them it is the stage-1 offline path.

**Why the projections moved out of `LocalTransport`.** They lived there because at stage 1 the
client *was* the host: one process committed and one object folded, so one object doing both was
not two answers to anything. From stage 2 they are different processes — `LocalTransport` is then
on the **server**, and the client's read model is filled by whatever the host delivered. A read
model reachable only through `LocalTransport` is a read model no stage-2 client can have. The
optional second constructor argument (defaulting to a private cache) is what keeps every stage-1
call site honest rather than merely unchanged.

**Why `cacheAdvanced` exists rather than a source listening on `operationsDelivered`.** Two
listeners on one signal run in connection order, which is not a guarantee anybody can read. A
source that re-read on the transport's signal would sometimes be handed the read model *before*
the fold that invalidated it — intermittently, and the symptom would read as a rendering fault.
`cacheAdvanced` cannot be emitted early, because the only thing that emits it has already folded.
This is the same reasoning as ADR 0007, one layer down.

**Why the watch list is seeded lazily.** The first version seeded `m_watched` in the constructor
from `EventStore::conversations()`. A `LogCache` is constructed as a member of whatever owns it,
which is *before* `EventStore::open()` runs, so the query answered "none" and the seed was empty.
A restarted client then showed a permanently stale wave with nothing to prompt a refresh — and
the cause was invisible, because an empty watch list and a correctly empty one look identical.
Seeding on the first `catchUp()` is right because that is the first moment the store is open and
the first moment anything is sent.

**`ConversationWriter::Submission::Failed`, and a crash that was already there.** `judge()` had
`Q_ASSERT_X(false, "ConversationWriter", "unhandled OperationOutcome alternative")` and
`Failed` is one of the four alternatives the protocol defines. It was unreachable while every
write was synchronous and local. `WebSocketTransport` produces exactly `Failed` outcomes for every
batch submitted while offline, so the first stage-2 client to lose its network would have aborted
the process. `Refused` was quietly doing two jobs: §7.3's authorisation refusal ("you may not, and
may not be told why") and "the host erred, nothing was committed, a retry is meaningful". Those
are phrased very differently by a UI, and conflating them tells a user their paragraph was not
allowed when in fact the network went away.

**Mutation pass: 7 mutations, 7 caught.** Dropping the `event_id` check in `ingestDelivered`;
storing without folding; `watch()` not remembering; an offline submit silently dropped;
`judge()` calling a host error `Applied`; `judge()` asserting on `Failed`; `cacheAdvanced`
emitted before the fold.

The first mutation **survived**, and the reason is worth more than the mutation. The forged event
left its `history_hash` describing the pre-substitution body, so the chain check caught it and the
test passed *with the `event_id` check deleted*. ONBOARDING's trap 19, hit exactly: several
guards, one assertion. The fix was to assert **which** guard refused it, not merely that one did.

**Three fixture faults that read as product defects.**

1. **`QVERIFY2`'s reason is evaluated on the passing path.** `historyBreakpoint(wave)->value`
   inside the message dereferences an empty optional exactly when the assertion *succeeds*, and
   the first run of the suite segfaulted there — in a test whose subject was a passing property.
   ONBOARDING trap 14, walked straight into.
2. **`QFile::copy` of a `wave.db` copies the schema and nothing else.** `EventStore::open` sets
   `journal_mode = WAL`, so committed events live in `wave.db-wal`. The copy was 4096 bytes with
   no rows in `event`, and the failure read as "the host log holds 0 events" — a product-shaped
   symptom from a harness-shaped cause. `VACUUM INTO` is the one way to get a complete, consistent
   copy of a WAL database, and anybody taking a backup of a wave installation needs to know that.
3. **In an asynchronous test, connect the observers before the socket.** `LogCache::catchUp()`
   runs on `connectionStateChanged(Online)`, which fires *inside* `connectToHost()`, so the
   request and the host's answer are both done before `comeOnline()` returns. A `connect(...)`
   written after it misses them, and the wait times out on a client that is behaving perfectly.
   The debug output made it obvious once read properly: the server logged
   `handleRequest afterSeq 3 verify true`, the client logged receiving 214 bytes, and the counter
   was still zero. `main.cpp` gets this right by construction — `cache.setSource()` while wiring,
   `connectToHost()` afterwards — so this is a fixture lesson rather than a product one.

**Found by T-204, filed as T-207.** `SocketServer::handleSubscribe` backfills on subscribe
*without quoting a history hash*, so a forked client re-downloads the whole conversation on every
reconnect and discards it rather than being told once that the two ends disagree. It fails closed,
so it is not a disclosure — but it is silent and it is wasted bandwidth.

**Not done.** The stage-2 gate has not been run. The real window has not been driven twice and
diffed. `tst_optimistic` has not been run under AddressSanitizer.

## 2026-10-06 — Stage 2 gate: two windows, and a reply that rendered twice

The gate passed. Two real `MainWindow`s, two client caches, and `wave-server listen` holding
one `wave.db`. Clinton created the wave and added sam over the socket. Clinton wrote a
paragraph, sam edited it, sam wrote one of his own, and clinton replied under sam's. Both
windows then showed, in order:

```
0 clinton  Clinton's paragraph, revised by sam.
0 sam      Sam's paragraph.
1 clinton  Clinton, under sam.
```

Face-strip order, taken from chip x-coordinates rather than from `participants()`, was
`clinton, sam` in both windows. A second process opened the same caches, caught up to seq 6,
and printed the same transcript. `diff` was empty. The host and both caches held the same six
`event_id`s, so the wire was a view of that log. `tst_optimistic` (9) was then run under
AddressSanitizer and reported nothing. 13/13 ctest pass on the dev preset; release `wave` and
`wave-server` build.

**`wave-server` did not listen.** `SocketServer::listen` has existed since T-202, and the
executable's help still said there was no socket. The gate needs a process to point
`--server` at, so `listen [port]` now binds `127.0.0.1`, prints `listening <port>`, and runs
the event loop. `create-user` is unchanged.

**An accepted reply was shown twice, and only the sender saw it.** Sam's window had three
blocks. Clinton's had four: the committed reply, and the optimistic copy still underneath it.
`commitReply` leaves the copy in `m_pendingReplies` while the submission is `InFlight`, and
`onSubmissionResolved` — the slot that runs when the host answers — returned immediately when
`m_pending` was empty. Root contributions live in `m_pending`. Replies do not. The slot now
withdraws both, and `pendingCount()` counts both, because a count of zero over a duplicate
reply is how this survived `tst_optimistic`. A late refusal reopens the reply editor on the
same anchor with the text put back, which is what the synchronous refusal path already did
and a socket never reached.

Withdrawing from the signal and from `commitReply` both is how a synchronous accept crashed
`aReplyIsSentAnchoredToABlockIdAndNoPosition`: the signal had already emptied the list, and
`removeLast()` asserted. The call removes the copy only when it is still there.

**`submission()` stays `InFlight` after a late accept.** The header says the answer arrives on
`submitted`. Waiting on the enum times out on a writer that has already been told. The first
run of the gate did exactly that, against a host that held the create event.

## 2026-10-06 — T-205: a stale revision tells the user, and their text comes back

§4.6's conflict is one block. The host rejects the second `ReplaceBody` with
`StaleRevision`. T-105 already said so, in a sentence that was false: "your text is still
in the conversation below." The edit had been rejected. The paragraph on screen was the
host's, and the user's words were gone.

The edit is remembered and not rendered. Editing stays non-optimistic, which is T-105's
decision and still the right one: painting the hoped-for sentence over the host's is the
confusion a conflict exists to avoid. The record is the block, the revision that was sent,
and the body. One editor, so one record.

`submitted` and `submissionFailed` carry a conversation and no batch id, and the first
synchronous rejection does not emit at all — `m_lastSubmission` is still `Refused`, so the
writer reports that one through the return value. `commitEdit` handles that return.
`lastWasAStaleRevision()` is set before the signal, so a late answer, which does emit, is
the same function. An empty reason drops the record. A stale one reopens the editor with
the user's text and says "Someone else changed this block first."

The revision the retry sends is the one the view holds when the editor reopens. If the
winning edit is already folded, that is the new revision and the retry can land. If the
rejection arrived first, the view still names the revision the host just rejected, and the
next re-read adopts the newer one, once. A normal editor never does this. Its revision is
what the user was shown when they opened it, and a re-read of that block underneath them
does not move it — `anOpenEditKeepsTheRevisionItWasOpenedWith` is the test that pins that.

An answer for a wave that is not on screen does not write on the one that is. A stale edit
in that position is kept and shown when its wave is opened again. The composer clears its
error whenever its conversation id changes, so that sentence has to be set after the
composer is told which wave this is. Any other settlement of an edit, while its wave is
closed, is dropped: there is nobody to tell without disturbing the open one.

A rejection that is not `StaleRevision` still leaves the host's paragraph and does not
reopen the editor. `StaleRevision` is the conflict. The others are the host saying the
operation was bad, and putting the draft back would dress that up as a merge.

The signal still cannot say which in-flight submission it is settling. A stale edit is
taken to be the edit when one is remembered, and an optimistic paragraph waiting beside it
is left alone. The other way round — some other answer arriving first — can still be
attributed to the wrong record. That is the same limit the reply path already has, and the
writer's signal was left as it is.

Validation: dev `ctest` 13/13, `tst_shell` 176 QtTest results (four new). Release `wave`
and `wave-server` build.

What this does not do: T-206, the read-path disclosure, and T-207, membership discovery
and the subscribe backfill. Neither was touched.

## 2026-10-06 — T-206: a non-member receives nothing, and a member receives the whole log

The disclosure was narrow and real. Writes already went through `HostValidator`, which
refuses a non-member. `StoreConversationSource::visibleSeqFor` already hides a
conversation from one. `SocketServer::handleRequest` and `handleSubscribe` checked
whether this server *held* the conversation, and then sent every event. An authenticated
peer could pull any wave the host had.

The predicate is `EventStore::actorMayRead`: one row in `participant` with `left_seq`
unset. Owner, participant and reader all may read. A missing conversation, a member who
has left, and a query that failed are the same false, so the caller cannot tell them
apart. The socket sends §7.3's constant refusal for all of them. The detail string stays
on `refusedFrame`.

`handleRequest` asks before it checks a quoted history hash. The mismatch frame carries
the host's hash. A non-member who sent a guess would otherwise learn that the
conversation exists and where its chain stands.

A subscriber who is removed is taken off the delivery list the next time that
conversation appends, and is sent nothing — not the removal, and not what comes after.
Their next explicit read is refused. Pushing a refusal at the moment of removal would
drop their whole session, which is a bigger answer than "this conversation is no longer
yours", and the session may still be good for waves they remain in.

**No per-event filter.** §2 says a gap is what an ACL-filtered event looks like, and
`ingestDelivered` refuses one because an event after a hole cannot be chained onto
anything the cache holds. T-204 left that as T-206's question and guessed the answer
would be to record an unverifiable link. The filter this host applies is coarser than
that: membership is the conversation. A current member is sent every event, in order. A
non-member is sent none. The cache is not handed a range it cannot check, and it still
refuses one. A finer filter, when a conversation has events a member must not see, has
to bring that chain question back with it. It is not this task.

`twoClientsShareOneConversation` subscribed sam before anyone had added him. That was
the disclosure, used as a fixture. He is added first now.

Validation: `tst_socket` 18 QtTest results, run twice. The three new ones are a
non-member subscribe, a non-member request that quotes a hash and must not get a
mismatch, and a reader who can read until he is removed. Dev `ctest` 13/13. Release
`wave` and `wave-server` build.

What this does not do: T-207. A client still cannot discover a conversation it has
never been handed an id for, and `handleSubscribe` still backfills without quoting a
history hash.

## 2026-10-06 — T-207: the host tells a session which conversations it may read

Two holes, one task. A fresh client had no conversation id to ask about, and the
closed frame set had no way to be told one, so `main.cpp` showed an empty wave list
forever. And `handleSubscribe` backfilled from the start of the log without a
history quote, so a forked cache downloaded the host's events and `ingestDelivered`
threw them away.

`membership` is a server frame. Ids only, in join order, for conversations where
`left_seq` is unset. It is sent when the session starts, including an empty list,
and again when that set changes. Empty the first time is the answer "you are in
nothing". Silence would be "not yet told", and a failed lookup sends nothing rather
than claiming the actor is in nothing. No title, count, or hash: any of those would
describe a conversation the frame is not allowed to describe.

`LogCache` replaces its watch list from that frame and then asks. It does not seed
the list from its own store. A cache can only name conversations it already holds,
which never discovers the first one, and subscribing to one the actor has left is
a refusal that drops the whole session. Coming online does not ask by itself. The
membership frame that arrives with the session does, including after a reconnect.

`subscribe` now carries `after_seq` and the history hash, the same pair `request`
carries. The host checks membership, then the hash, and only then records the
subscription and sends the backlog. A mismatch is the mismatch frame, no events,
and no subscription. The next append is not pushed onto a past the caller does not
hold.

The list is which logs to ask for. It is not a second membership record. A client
that was removed and already holds the log is not sent the removal — T-206 — so
their local view can still show the wave until something else catches up. They are
not subscribed to it, and the session stays up.

Validation: dev `ctest` 13/13. `tst_optimistic` 10 (a fresh cache learns the wave
without `watch`, and a forked cache sees two mismatches and zero ingest refusals).
`tst_socket` 20 (the session is told, including after an add and a remove; a bad
quote is not backfilled and is not sent the next append). `tst_wire` 46. Release
`wave` and `wave-server` build.

What this does not do: T-301. Anchor relocation is the next decision, and it is an
ADR, not a frame.

## 2026-10-06 — T-301: a within-block anchor is an identity, and losing it rehomes the reply

ADR 0005 left two fallbacks and called the visible-relocation one "close to what
Wave actually did." The Apache client does not have one relocation policy, and
the slogan does not survive contact with it.

A same-wavelet inline reply is a void `<reply/>` element in the blip body. The
manifest holds the thread. The element's location is recomputed by walking the
document, so inserting text before it moves the reply and the reply stays
inline. Deleting the element keeps the thread. The model reports location `-1`,
and the renderer moves the thread view onto the blip's ordinary reply slot.
There is no relocation event and no badge. Backspace and delete beside the
element are swallowed. Private replies in that client are a blip id;
`anchorOffset` is in the schema and unused. Annotations shrink like carets, and
they were not reply addresses.

So the recorded policy is the outcome of that client, with our types instead of
`-1`. `AnchorStatus::Detached` means the block is here, the token is understood,
and the node is gone: render on the block, keep the thread, keep the token.
`Stale` stays "this adapter cannot read the token," which is why
`WholeDocumentDocument` still returns it for every nonempty position and must
not return `Detached`. `Gone` stays "the block is absent." A shift that keeps
the identity is `ResolvedOffset`. No new operation, no offset hint, one thread
per block. §5.2 says the same thing. The editor rule — the node is not a caret
target — is normative for stage 4 and has no implementation yet, because there
is no node yet.

T-305's probe is narrower than "did the engine report an update." An update also
fires when someone types in front of a reply. The probe is: delete the anchored
item and expect `Detached`; insert before it and expect the same identity,
resolved.

Validation: dev `ctest` 13/13, 25.27s. `unknownPositionNeverBecomesWholeBlock`
checks the diagnostic: an unreadable token is `stale`, and `detached` is not
offset 0, not `stale`, and not `gone`. QtTest slot counts are unchanged. No
engine, no wire change, no new operation. Release was not rebuilt; dev linked
`wave` and `wave-server`.

What this does not do: T-302. Draft preview is the next task. Stage 4 still has
no engine.

## 2026-10-06 — T-302: a draft preview is relayed and never written

A draft is not an operation and not a flag on submit. `publishDraft` and
`withdrawDraft` are on `WaveTransport` and they are not submissions: no
outcome, no sequence number, no path into the event log. Offline, a preview
is dropped. `Failed` is for a submission the user can see, and a keystroke
queue would be a second log.

The closed frame set grows from six and six to eight and eight. The client
sends `publish_draft` and `withdraw_draft` and does not name itself. The host
stamps the authenticated actor onto `draft` and `draft_withdrawn`. A client
frame from the server is still refused and the connection closed. §9.4 is the
spec. The operation set stays closed. ADR 0009 is untouched: `cursor` is where
to draw a caret, and it is not a `Position`.

The throttle is one constant, 100 ms, the middle of the 50–150 ms band. The
first preview of a block in a quiet window is sent at once. Later notes for
that actor and that block inside the window replace the held text, and the
flush sends the latest. The client and the host both coalesce, and the host's
window starts when the frame arrives, so an honest client's second hop is
already due and the burst waits once. A hostile client is bounded by the
host. A withdraw is immediate, cancels a preview the window has not sent, and
does not restart the window. Text longer than 64 Ki characters does not
encode and does not decode. An empty block id does not either. Empty text is
a legal draft.

The host relays to the other subscribers of that conversation who may still
read it. No echo to the publisher. No backlog on subscribe. The host does not
check that the block exists. A non-member gets the same refusal as subscribe,
and the wire frame is still empty. A removed subscriber is dropped from
delivery and sent nothing further, including no refusal, because any
`RefusalFrame` takes that client offline. When the publisher's session ends,
the host withdraws the previews it had already relayed and drops one that was
only held. `LocalTransport` does nothing with a preview: one participant
talking to the store it also is has nobody else to show it to, and emitting
would paint the author's own keystrokes as someone else's. Nothing is written,
`committedSeq` does not move, and `operationsDelivered` does not fire.

The full socket suite segfaulted in `aDraftFromSomeoneWhoMayNotReadIsRefused`
after that test had already passed in isolation. An earlier test connected
`refusedFrame` to the fixture, capturing a stack `int`. The fixture lives for
the whole binary, so the new refusal incremented the dead local. That address
was the spilled `this` of the later frame, and `++` turned `0x7fff…` into
`0x8000…`. The connection now dies with a `QObject` guard, which the later
tests already used.

Validation: dev `ctest` 13/13, 24.81s. QtTest totals: socket 23, wire 50,
foundation 32. Release was not rebuilt.

What this does not do: T-303, painting the preview. T-304, committing it on
pause. The stage-3 gate is still open.

## 2026-10-10 — T-406 planning: collabtext caught up; Wave's own seams must catch up too

The clean collabtext `feat/fuguemax-placement` revision `f266e7f` is not the
engine appraised on October 4. A fresh installed Core consumer gate passed its
strict Wave-shaped and independent Markdown probes (16/16 and 4/4), and five
focused Debug test targets passed. Scoped position tokens, typed text apply
outcomes, an external pin registry, repaired insertion order and durability
tests are present. The first consumer-gate attempt failed only because ccache
tried to write in the read-only collabtext worktree; moving its cache under
`/tmp` let the same gate pass. The dated appraisal records the exact evidence
and limits. No Wave source or collabtext source was changed by the evaluation.

The old stage-4 queue hid two Wave-side facts. First, `Document` is a test-only
interface today: the production `ConversationProjection` folds `QString` bodies
directly. A collabtext-backed implementation could compile and still affect no
real conversation. Second, a first reply's within-block position has no field
in `InsertBlock` or `ThreadProjection`, and its void marker cannot be created
atomically with the thread under the current payload. Neither gap is an engine
bug. They are missing application contracts and must be repaired before a
durable delta or precise reply is accepted.

`CTPT/1` has a supported persistence reader; `CTBO/0002` remains alpha
interchange. Wrapping a delta in Wave's own version byte does not make the
underlying decoder available for future replay. The roadmap now places an
archival reader proof before first delta admission and a delta-aware fallback
reader before deployment. Old accepted event bytes stay untouched. `ReplaceBody`
remains host-revision-checked, and the host must generate one accepted engine
transition rather than letting replicas independently convert a string.

ADR 0009 is retained. collabtext's strict attachment identifies a text item;
Wave's reply position identifies a void node. The new task tests the difference
instead of treating a passing attachment test as a marker implementation. A
first-reply event must carry both marker creation and thread placement, and the
pin projection must be derived from accepted Wave history. The current model
has no thread deletion, so a live reply's pin is not released on block deletion
or author departure. Physical GC stays disabled while the candidate's G06/G08
work remains open.

This is a plan, not T-305 acceptance. Stage 3 remains open at T-303. T-305
still needs its pinned Wave-specific marker, legacy-history, replacement and
reader probes and a dated ADR 0005 verdict. The new T-407 through T-410 tasks
make the stage-4 sequence reviewable without changing stage order or choosing a
library before its integration contract is proved.

## 2026-10-10 — T-903/T-904: make the current handoff and next task executable

The docs were rich in rationale but gave an unattended agent conflicting
navigation. `AGENTS.md` and `ONBOARDING.md` had different reading orders;
`PROJECT-STATE.md` had grown into a second archive; onboarding still opened
with an obsolete stage-2 status and treated the settled ADR 0009 relocation
choice as pending. `TASKLIST.md` named T-303 and T-304 without telling an agent
how to bridge the already-working draft transport to the shell or what would
prove the visible stage-3 gate. These are workflow defects even when the code
and accepted decisions are sound.

The short state page now points to one queue and a stage-3 plan. Onboarding
holds the durable implementation traps and identifies historical handoffs as
dated evidence. The plan names current code entry points, the transport-neutral
boundary, draft presentation lifecycle, pause commit edge cases and a real
two-client acceptance run. T-303 and T-304 remain open: prose and a link do not
show a user typing in another client's window. T-903 is complete because the
state page is short again; T-904 is complete because the next agent has a
bounded, testable route. The plan is guidance under ROADMAP, ADRs and specs,
and its implementation choices may be refined without an ADR so long as those
contracts and the stage gate hold.

The audit also found stages 5–8 named mostly by short deliverables. That is
enough for product direction but not for an agent to invent offline
acknowledgement semantics, private-object visibility or provider authority.
T-500, T-600, T-700 and T-800 now require binding contracts before their
respective implementation queues. A companion stages 5–8 plan states entry
conditions, build order and real-world gates while leaving undecided payloads
and interfaces for those contract tasks. This preserves stage sequence and
gives future agents a place to start without silent architectural decisions.

## 2026-10-10 — T-303: draft transport reaches the document surface

The T-302 transport relayed previews but neither the editor nor the renderer
used it. `ConversationWriter` now forwards the transport-neutral draft methods
and signals, so the shell still links neither wire nor Store. A received draft
is held only in the active pane's presentation map and painted as a sibling
label beside the committed block. It is never folded into `ConversationView`,
unread, playback or the log. The cursor uses Qt UTF-16 code units for display
and never becomes an ADR 0009 position.

The first end-to-end test exposed a missing editor-signal connection; the
first screenshot exposed a preview with insufficient contrast. Both were
corrected before accepting the task. Focused tests cover withdrawal,
multi-editor isolation, oversized draft cleanup, revision change, playback,
caret restoration and the stale-conflict editor's restored text. A real host
and two GUI clients showed previews in both directions while the canonical
event count stayed fixed, and 13/13 ctest targets passed. T-304 still owns
pause/blur durability and the stage-3 gate.

## 2026-10-10 — T-304: pause commit remains an ordinary event

Stage 3 now crosses the deliberate boundary between provisional rendering
and durable editing. A 750 ms idle timer or editor blur submits one
`ReplaceBody` against the revision the editor actually saw. The editor and
caret remain on screen during the answer; text typed while it is in flight
waits for the accepted revision before a second submission. A body-edit
specific writer outcome prevents another operation's answer in the same
conversation from being mistaken for that pause's answer. The host still
assigns the revision and canonical sequence; the draft channel still writes
nothing.

The first blur fixture failed because the offscreen editor did not own Qt
focus after reopening, so `clearFocus()` could not exercise `FocusOut`. A
synthetic focus event tests the widget handler; the real two-window test
checks the pause path, convergence, a fresh cache, non-member isolation and
offline unsaved text. Enter during an outstanding pause waits for the final
accepted body; Escape cannot undo an accepted autosave. The full 13-target
ctest suite passed. Stage 3's gate is complete; T-305 is the next task, and
the stage-4 engine remains gated rather than chosen.


## 2026-10-11 — T-905: begin consumer adoption, preserve the production gates

The delivered collabtext handoff was found under ~/dev/collabtext rather than
~/collabtext. Its local adoption tag resolves to
0d21670896d02dda3dc44d18d37f9657935333ed, a clean snapshot. Read the handoff and
v14 manifest; no new engine acceptance is inferred from their producer fixtures.
Stages 0–3 are complete, so T-305 can start adoption now without waiting for an
upstream master merge or broad performance work. Production still follows the
T-406 compatibility decision, T-407 real Document path and stage-4 user gate.

Corrected the plan's stale stage-3 status and source-collection claim. Retained
all open implementation obligations, made installed Core's missing persistent
text undo surface explicit, and refreshed T-902 to dogfood today's two-client
application. A candidate-bound operation reader must survive upgrades; a SHA
or Wave wrapper alone is insufficient. Wave retains persistence/publication and
pin transaction ownership, uses public Core only, and leaves lifecycle reclamation
disabled. Upstream needs Wave and Markoff evidence at the same final SHA; this
session authorizes no external message, upstream merge or publication.
## 2026-10-11 — T-305: retain the pinned collabtext candidate

Built a Wave-owned executable against the relocated installed package at
`collabtext-adoption-2026-10-11` (`0d21670896d02dda3dc44d18d37f9657935333ed`).
The probe replayed a producer-generated initial body and one whole-body
replacement to two fresh engines, checked UTF-16 editing versus UTF-8 scoped
positions on `A😀é`, resolved an original boundary token after operation replay,
and observed strict attachment detachment when its selected character was
removed. Candidate operation bytes round-trip through the same candidate's
codec. See `docs/reference-notes/reports/2026-10-11-collabtext-consumer-probe.md`.

Verdict: retain this snapshot as the preferred shared-text candidate. The
installed consumer boundary and typed outcomes fit Wave's adapter direction.
The experiment is synthetic; it does not replay EventStore data, establish a
future operation reader, or satisfy ADR 0009's independently surviving void
marker. It grants no authority to persist deltas. Those decisions stay with
T-406/T-407/T-408 before production integration. T-305 is done; T-406 is next.
## 2026-10-11 — T-406 started: convert the consumer probe into maintainer questions

The installed Core probe made three integration limits concrete. A strict
`TextAttachment` names an existing character and detaches when that character is
removed; it cannot implement ADR 0009's separate void identity. CTBO/0002
round-tripping proves only that this candidate reads its own bytes, while the
handoff explicitly reserves a persistent-reader promise for CTPT/1. Core undo
can emit operations, but the public text facade does not expose durable undo
history restore. The one-event Wave log and engine-neutral boundary remain
binding.

Prepared `docs/handoff/collabtext-integration-feedback.md` with the consumer
context, exact questions, and acceptance traces for those capabilities. This is
an internal handoff draft; no external message was sent. T-406 remains open
because the marker, format-reader and undo contracts must be decided before the
protocol amendment and implementation can be complete.
## 2026-10-11 — T-406: deterministic legacy body projection probe

Strengthened the installed consumer probe. Two independent engines, given the
same synthetic producer identity for a `block.insert`-shaped body event,
independently generated identical operation bytes. After replaying that exact
prefix, two translators using a distinct synthetic identity for a
`block.replace_body`-shaped event again generated identical bytes. Two more
fresh engines replayed both transitions to the same visible body. The 1/1 test
passes against the relocated adoption package.

This supports, but does not prove, a Wave strategy that derives a disposable
projection actor from each canonical event ID. The actual ID mapping, collision
rules, production transaction and cross-version position stability remain
untested. The prepared collabtext maintainer handoff now asks whether this fits
Core's identity model. No event format or binding protocol decision is made yet;
new durable delta events still need an archival reader.

## 2026-10-11 — T-406: exercise legacy projection from a reopened EventStore

Extended the Wave-linked collabtext adoption probe to append a fixture
conversation, `block.insert`, and `block.replace_body` to EventStore, destroy the
store object, reopen the database, and verify the event IDs and history hashes
are unchanged. Two independent Core translators then derive their projection
actors from the actual stored event IDs, generate identical operation bytes,
and fresh engines replay the operations to the same body. The focused test
passes against the relocated installed candidate.

This now proves deterministic conversion from a durable old-log fixture, but
does not route production projection through `Document`. The actor derivation
still needs collision/domain rules and a cross-version stability contract; the
candidate still lacks the typed void marker and a durable CTBO reader promise.
T-406 remains active and no delta event is authorized by this experiment.

## 2026-10-11 — T-906: create conversations from an empty client

Added a “New Wave” action to the conversation list. It asks for a title and
submits `CreateConversation` through the existing `ConversationWriter`; the
server remains authoritative, and deferred submissions update the status bar
when accepted or refused. The conversation authority host is supplied at
startup through `WAVE_HOST`, defaulting to `waves.local` for development and
documented separately from the WebSocket endpoint.

The two-client socket test provisions a fresh account with no conversations,
creates one through the GUI, verifies its canonical event actor, then admits a
second client and confirms catch-up. The focused test and full 13/13 CTest suite
pass. This closes T-906 while leaving T-406 as the Stage 4 gate and T-907 next.

## 2026-10-11 — T-907: distinguish authority from the local cache

The shell's status now gets a typed authority location from the application
composition root and observes connection changes through `WaveTransport`.
Local mode reports availability on this device; server mode reports explicit
WebSocket connecting, connected, disconnected and suspended states. The
conversation source does not branch on transport, and its diagnostic now names
the client-side data as a local cache so it cannot be mistaken for the server's
canonical EventStore.

Shell tests exercise both authority presentations and state transitions. A real
socket integration case verifies disconnect, reconnecting, reconnected, and a
fresh client session. All 13 CTest targets pass. T-907 is complete; T-406 still
blocks Stage 4 implementation.

## 2026-10-11 — T-406: make the maintainer questions actionable

Refined the prepared collabtext feedback into explicit response choices
(supported by this candidate, planned with a target, or unsupported), prioritized
the marker and archival-reader gates, and added relocated-package reproduction
commands. The legacy actor experiment is explicitly non-normative, with a
domain-separated Wave projection identity posed as a concrete design question.
Separated operation compensation/invertibility from local undo-stack recovery
so an optional Core snapshot API does not accidentally become a stage-4 gate.
The draft remains internal and unsent pending user authorization.

## 2026-10-11 — T-902: dogfood the two-client application before the CRDT switch

Used an isolated Wave server and two real GUI clients to collaborate on the
current collabtext adoption notes. A new paragraph arrived in the peer cache
20.4 ms after Enter; the second of two pause-committed body replacements arrived
741.2 ms after the last keystroke, consistent with the 750 ms commit timer. The
server recorded one event per accepted action, and an Escape from an
open body editor withdrew its ephemeral preview without adding an event. Both
clients rendered the final accepted text. Evidence and measurement limits are
in `docs/reference-notes/reports/2026-10-11-dogfood.md`.

The dogfood also exposed two user-facing gaps: a fresh client cannot create a
conversation, and a WebSocket client labels its local cache `local event log`,
which obscures the server's canonical ownership. Added T-906 and T-907 to track
those follow-ups. The fixture had to seed its conversation through the public
writer API; this was not counted as GUI creation evidence.
## 2026-10-11 — T-406: adopt the answered collabtext consumer contract and re-probe

The `collabtext-wave-core-2026-10-11` candidate resolves to
`ffe9875ee35a525f422eff3c1aaee2841f55d962` (0.2.0-alpha.3, manifest v15).
Its public contract answers the prior Wave handoff: typed zero-width markers
with CTBO/0003 and CTPT/2, retained CTBO/0002 and CTPT/1 readers from this
adoption cut, bounded local history snapshot/restore and compensation, and a
versioned `ProjectionAllocator` for deterministic disposable replay. Reader
obligations do not promise ABI stability or generated-byte determinism across
versions, and do not extend to earlier experimental alpha stores.

Wave re-ran its relocated installed consumer and EventStore probes against the
candidate. The consumer trace checks Unicode marker insertion, token and
operation codecs, whole-body text removal preserving the marker, explicit
detachment, and compensation restoring the same identity on a peer. The
EventStore fixture confirms IDs and hashes survive reopen and now uses one
stable `ProjectionAllocator` per full-prefix translator; event IDs are not
actors. Both focused probes pass. Evidence is in
`docs/reference-notes/reports/2026-10-11-collabtext-wave-core-response.md`.

This resolves Core capability uncertainty, not Wave's stage-4 model or cutover.
Production `Document` routing, atomic first-reply marker/thread creation and pin
projection, literal Wave-owned durable-reader fixtures, protocol-level delta
admission/invertibility/version negotiation, `ReplaceBody` conflicts,
formatting scope, fallback, and real-client tests remain open. T-406 stays
active and no durable delta writes are enabled. The previous event-per-actor
probe and the old marker/reader gaps are historical evidence superseded by this
entry and the current consumer plan.

## 2026-10-11 — T-406: freeze the protocol amendment and legacy bytes

ADR 0010 and the protocol amendment now define `block.apply_delta`, the opaque
`wdlt1`/`wpos2` wrappers, host admission, revision behavior, replacement-event
conversion, inline reply atomicity, compensation, and v1/v2 history boundaries.
The first inline reply carries marker insertion and thread creation in one
canonical event; a rejected or deferred document trial never reaches the log.
Formatting remains in the Stage-4 deliverable as typed document state, while
T-409 owns span identity and edit semantics. This keeps the milestone explicit
without pretending the current engine API already implements a formatter.

Added a standard-library Python CE-1 vector verifier and the same frozen legacy
replacement bytes, event ID and history hash to `tst_eventlog`. Both the
independent verifier and C++ test pass, so the amendment has evidence that a
pre-amendment replacement still hashes identically. This is deliberately only
an envelope test: independent delta document replay and executable wire
negotiation remain T-406 gates, and the task stays `[~]`.

Updated the installed consumer README to point at the answered candidate and
current report rather than the superseded adoption snapshot. This removes a
common setup trap for the next consumer test without changing the candidate pin
or enabling durable delta writes.

## 2026-10-11 — T-406: negotiate event versions before session visibility

The wire now carries version offers on both password login and token
reauthentication. Wave's current server supports only v1; it selects v1 from a
mixed offer, returns a typed `unsupported_version` result for a v2-only offer,
and permits a v1 retry without first establishing a session or disclosing
membership. The current WebSocket client offers only v1 and records the selected
version. This keeps the negotiation path executable while ensuring the server
does not advertise a v2 history reader before it exists.

The codec preserves the old no-offer `hello` and no-version `welcome` shapes for
pre-negotiation peers. Tests cover offer validation, old-shape round trips,
selection, incompatible offers, v1 retry, token reauthentication and the real
client's negotiated version. The full suite passed 13/13 before the final
accessor assertion; `tst_wire` and `tst_socket` both pass on the final code.
Independent event/document replay and retained marker reader fixtures remain
open, so T-406 stays active.

## 2026-10-11 — T-406: replay a literal delta event in an independent consumer

Added a static `block.apply_delta` event whose `wdlt1` value contains a valid
CTBO/0002 operation generated by the pinned installed candidate. The Python
verifier checks the event schema, canonical event ID, history link to the frozen
v1 replacement event, unpadded base64url form and retained operation prefix. A
Wave-independent C++ consumer reads the same fixture, validates its event and
history hashes, decodes the operation through the public collabtext reader and
replays it into two fresh engines scoped from the event. Both reconstruct the
expected text. This proves the agreed envelope can carry and replay one durable
delta without a Wave engine type.

The fixture does not model `reply.action=create`, so it does not prove marker
and thread atomicity, host admission, producer persistence, or a cross-version
reader. Those T-406 checks remain open; no durable Wave delta write is enabled.

## 2026-10-11 — T-406: freeze marker and position wire bytes

The installed public consumer now checks literal CTBO/0003 marker-operation
bytes and a literal CTPT/2 token against the current candidate, then decodes the
frozen CTBO frame and applies it to a second replica. This complements the
existing CTBO/0002 archive fixture and makes the exact marker writer output
reviewable. It is candidate-bound evidence; each replacement adoption candidate
must replay these fixtures before the Wave pin moves.

## 2026-10-11 — T-406: validate the atomic first-reply event

Added a literal seq-4 `block.apply_delta` event after a frozen v1 history and a
regular v2 delta. Its single payload carries a CTBO/0003 marker insertion and
`reply.action=create` with the corresponding CTPT/2 token and reply block data.
The Python verifier checks its strict shape, canonical event ID and chained
history hash. The installed public consumer decodes the operation and token,
replays the full mixed prefix into two independent scoped engines, and verifies
the token does not resolve before the event but resolves at byte boundary 17
after it. This proves the wire event can carry the coupled change; host-side
admission, thread projection and pin registration remain untested.

The user clarified that there is no userbase or install base to maintain. The
compatibility contract therefore starts at the pinned adoption candidate, and
pre-adoption alpha stores/package versions need no migration. Keep literal reader
fixtures for formats emitted from this cut and rerun them against each candidate
before moving the pin; remove old-alpha upgrade tests from the Stage-4 gate.

## 2026-10-11 — T-406: bind scoped producer identity and close the spec gate

ADR 0011 and protocol §4.9.3 now define one random durable producer actor and
unsigned counter per device/document stream. The host claims producer ids only
with an accepted event after authorization, binds them to the event principal
and scope, and refuses source/principal/scope collisions without disclosure.
The server replacement writer uses separate durable authority; the deterministic
legacy projector remains replay-only. Storage schema §9 defines the local actor
and counter row for T-408 to implement.

The protocol, identity model, independent mixed-history event fixtures, retained
format goldens and version negotiation now meet T-406's acceptance clause. The
full Wave dev suite passed 13/13, including the loopback wire and optimistic
integration targets. T-406 is complete; production allocator, host admission,
Document projection and reply-pin work remains in the ordered Stage-4 tasks.

## 2026-10-11 — T-407 puts `Document` on the production projection path

The neutral `Document` was a test-only seam even though it is the intended
boundary for replacing whole-body storage with shared text. T-407 made that
boundary real in the server's projection, client cache ingestion, replay rebuild
and historical cuts. `ConversationProjection` owns a document implementation;
accepted inserts call `createBlock`, accepted body replacements call
`setBody` against the prior projected revision, and a throwaway projection owns
its own document. This keeps playback isolated by construction.

The structural fold stays pure and retains its existing body fields for current
SQL cache and conformance comparisons. Those fields are now transitional
materialization: `StoreConversationSource` reads structural metadata from SQL
but obtains displayed body text from `Document`. A test corrupts only the SQL
body cache and proves a read still returns the document body, so a future return
to direct SQL content reads will fail visibly. SQL failure recovery rebuilds
the document from the prior state along with restoring the fold.

The existing old-log replay and rebuild checks, two historical playback cuts,
server/client socket and optimistic tests, and all 13 CTest targets passed.
This completes T-407 and lets T-408 pin the installed engine and prove reader
compatibility before any durable delta write is considered.

## 2026-10-11 — T-408 pins installed readers and durable producer authority

T-408 adds an opt-in Wave-owned adapter linked only to the installed public
`CollabText::Core` target. The pinned candidate's literal CTBO/0002, CTBO/0003
and CTPT/1–2 readers pass in an independent consumer; mixed delta and reply
fixtures also remain readable. The default Wave build does not discover or link
the alpha package.

Wave's `local.db` is now schema v3. A per-device actor and unsigned counter are
scoped to conversation, block, primitive and epoch; SQLite reserves ranges
atomically, gaps are permanent, and replay advances the counter high-water mark.
The Core candidate reserves `UINT64_MAX` as its exhaustion sentinel, so ADR 0012
records the limit as a narrow correction to ADR 0011. Deterministic legacy
whole-body conversion uses the candidate's versioned projection allocator and
is replay-only; it does not write canonical events or derive identity from event
ids.

The pinned standalone consumer passed. The opt-in build passed all 15 CTest
targets, including socket and optimistic loopback gates; a separate default-off
build passed all 13 standard targets. T-408 is complete. T-401 now replaces the
production whole-body `Document` implementation behind the same seam; durable
delta admission remains gated by T-403.

## 2026-10-11 — T-401 puts the pinned engine behind `Document`

ADR 0013 binds the missing Wave-only local-edit and accepted-update methods
before the adapter uses them. `Document` returns only Wave statuses and complete
`wdlt1` bytes; the baseline whole-body implementation reports `Unsupported`.
CollabText operation, allocator and engine types remain in the opt-in adapter.

`CollabTextDocument` maintains a deterministic per-block projection for replay
and rebuild. Local writes reconstruct an isolated writer from the accepted
prefix using Wave's durable per-stream allocator, apply the edit optimistically
to the document, and return the encoded update. Accepted updates retain
canonical order; causal deferral is typed, retained and resolved when its
prerequisite arrives. Existing whole-body history continues through the
versioned deterministic projector.

EventStore recovery, live cache projection, LocalTransport trial construction
and ConversationSource playback can receive separate Documents from one
factory. The application uses that factory only in the opt-in adapter build;
the normal build does not find CollabText. Event ids and history hashes survived
restart. The opt-in suite passed 16/16, the clean default-off suite 13/13, the
release preset built, and the real opt-in app passed its offscreen startup smoke.
T-401 is complete; canonical delta admission, transport relay and two-client
convergence remain T-403/T-405.

## 2026-10-11 — Cut pre-release consumers over together

Wave has no installed users or adopted persistent data. We are not building a
v2-to-v1 history reader or migrating experimental alpha stores; those would add
another projection path without protecting a consumer. ADR 0014 makes the
Stage-4 release a coordinated protocol-v2 cutover after the server, cache,
replay and real window support the complete event set. The adopted CollabText
reader fixtures remain mandatory, and `block.replace_body` remains a specified
operation; only cross-version Wave-client and pre-adoption migration guarantees
are removed.

## 2026-10-11 — T-404 marker undo stays on the device

CollabText's shared operation log reconstructs marker visibility, but it does
not reconstruct the originating actor's undo cursor. Wave persists the public
`LocalHistorySnapshot` fields in a versioned opaque `local.db` row keyed by
document stream, and restores them only after replaying the accepted prefix.
This remains local state: it neither changes canonical acceptance nor gets
replicated. The saved cursor advances only after the accepted update is folded;
failure to save local undo metadata cannot make an already accepted event look
rejected. The T-404 restart, movement, adjacent-deletion, detachment and
playback checks pass in the current candidate.

## 2026-10-11 — T-409 formatting spans follow text identities

Inline formatting stays in the existing `block.apply_delta` operation. Each
span has a stable UUID and two scoped CTPT/1 text boundaries; no integer range
is written to history. Overlapping emphasis combines, and overlapping links
use a UUID tie-break, so independent spans are retained and normalized
independently of delivery order. Creation/deletion are compensated by toggling
the same span id. ADR 0015 and protocol §4.9 bind the event shape before the
adapter changes.

## 2026-10-11 — T-409 projections suppress spans after referent loss

The first executable affinity check found that resolving two deleted endpoints
after a later insertion could make left/right affinity appear to enclose new
text. The adapter now honors CollabText's lost-referent resolution flags and
suppresses that span until compensation restores the referenced identities.
This preserves identity semantics without rewriting endpoint bytes or falling
back to offsets. Tests also exercise edge/interior insertion, Unicode
boundaries, overlap arbitration, format tombstone/restore, host replay,
restart, source delivery and structured rendering.

## 2026-10-11 — T-403 admission and T-405 consumer gate are separate

T-403's host, canonical append, exact-byte replay and projection implementation
is complete, but the running editor remains on negotiated protocol 1. Keeping
the real-window delta requirement in T-403 would make that task impossible to
close before T-410's coordinated v2 cutover and would duplicate T-405's explicit
two-window convergence gate. T-403 now closes on admission/replay evidence;
T-410 enables the protocol, and T-405 proves the real consumer flow afterward.

## 2026-10-11 — T-410 ships one protocol and document engine

With no installed users or adopted data, app and server builds now require the
pinned CollabText adapter, and the socket client/server require protocol 2
with `wdlt1` and `wpos2` offered before membership access. The server no longer
selects v1 or accepts an omitted/incomplete capability offer; reconnect repeats
the v2 offer. Codec support for decoding old handshake shapes remains useful
for diagnostics, but those shapes do not establish a session. Real simultaneous
delta editing and restart convergence remain T-405's gate.

## 2026-10-11 — T-405 proves the protocol-v2 editor path

Hosted clients now generate the smallest UTF-16-safe replacement span from
their verified cache prefix and submit it through the existing writer seam.
This preserves unchanged identity when the editor saves a whole visible body,
so concurrent additions do not become overlapping full-block deletes. The
real-window fixture uses the required CollabText adapter, durable producer
identities and local history as production does. It drives two updates minted
from one prefix in both host arrival orders, verifies both deltas and both
visible contributions, replays identical event IDs/hashes in a fresh client
and reopened store, and checks a historical cut. The old default-off build
branch served only pre-adoption gating and no longer protects an installation.

## 2026-10-11 — T-500: bind offline queue and snapshot recovery

Stage 5 keeps the host event log canonical and treats local state as three
separate layers: a snapshot of a verified accepted prefix, immutable pending
batches, and unsaved/conflict drafts. ADR 0016 and protocol §7.5 define queue
commit as the offline durability boundary, producer reservations before
operation generation, catch-up before upload, exact batch retry and host receipt
settlement, current ACL checks, refusal handling, quota behavior, and indefinite
receipt retention until a safe retry horizon exists. Snapshot frontiers pair
sequence with history hash; pending work never enters the event log or snapshot.

The caller confirmed there is no existing user or installation base, so the
alpha `outgoing` and `local_snapshot` tables may be replaced without preserving
their unused layouts. This removes migration work while preserving canonical
event history and its immutable identities. Existing producer-reservation and
duplicate-batch tests are the executable evidence for current primitives;
snapshot, queue, reconnect and revocation interruption fixtures are assigned
to T-501–T-505 in the sequencing plan before their implementation gates.

## 2026-10-11 — T-501: cache verified conversation views locally

The snapshot cache stores a complete user-facing `ConversationView` per actor
and conversation, with a Wave-owned versioned envelope, exact accepted sequence
and history hash, and a SHA-256 checksum over its payload. It is never an
authorization source: current membership is checked first, and any stale,
corrupt, unsupported or mismatched cache falls back to verified accepted
history. The old alpha snapshot table was disposable, so local schema v5
replaces it with actor scope and hash metadata inside one schema transaction.

The installed CollabText engine does not expose a portable shared-document
checkpoint through Wave's `Document` seam. Its actor-local undo snapshot cannot
stand in for one. T-501 therefore caches the full rendered view while keeping
accepted event replay as the document-engine recovery path; this remains enough
for offline read without introducing private engine storage into Wave. The cold
source test also required making the documented no-`LogCache` source mode real
through `EventStore::actorMayRead` and replay. Snapshot hits exposed a second
issue: a projection lazily built after delivery already contained that delivery,
so `LogCache` now skips events at or before its verified projection frontier.

The new fixture proves actor isolation, cold no-transport access, corrupt
fallback and stale-frontier rebuild. Full dev CTest passed 16/16 with loopback
enabled, and release configure/build passed.

## 2026-10-11 — T-502: persist immutable outgoing batches before transport

`local.db` v6 replaces the unused alpha per-operation queue with an
actor-scoped immutable batch envelope and a versioned receipt. This matches the
actual retry unit: the host deduplicates by batch id, so persisting operations
as independently mutable rows could not prove an exact retry. The enqueue
transaction completes before `WaveTransport::submit`; the wrapper records
in-flight state, persists the host receipt before relaying it to the optimistic
writer, and converts receipt-write failure into a retryable result. Accepted
operation bytes are discarded only after the applied receipt is durable;
rejected/refused work remains available for conflict handling.

The actor-scoped queue is a `WaveTransport` decorator in `wavestore`, so the
core writer does not depend on SQLite and the shell still does not link the
store. The tests reconstruct the same batch and producer reservation through a
fresh local-store connection, inject enqueue and receipt persistence failures,
reject a conflicting receipt, and verify a duplicate acknowledgement leaves
the canonical host sequence unchanged. The user confirmed there is no existing
installation base, so schema v6 drops the alpha queue transactionally instead
of carrying a compatibility migration. Full dev CTest passed 16/16 and the
release build passed.

## 2026-10-12 — T-504: prove cache-only offline window reads

The real window reports durable queued operations through the
`ConversationSource` read seam. Queue counts are actor-scoped and distinguish a
storage read failure from zero; receipt changes refresh the status display. The
status labels queued work as waiting to sync, keeping it distinct from accepted
history and from unsaved editor text.

The integration fixture opens a WebSocket-backed client without connecting,
reads previously accepted cached content, and writes one operation through the
durable queue. After closing it, a fresh window opens with its own disconnected
transport and reconstructs the accepted view while reporting the retained queue.
The complete dev suite passed 17/17, including loopback integration; the release
configure/build and diff check passed. T-503 now owns catch-up and ordered retry.

## 2026-10-12 — T-503: reconnect and merge durable edits

The queue decorator now owns the reconnect sender below `WaveTransport`: it
reconnects only when the WebSocket connection was explicitly started, waits for
current membership and a verified cache catch-up barrier, and retries immutable
batches in creation order with one in flight per conversation. Retryable and
history-mismatch outcomes stop that conversation's sender until a new successful
catch-up; terminal batches remain durable and prevent dependent edits from
leapfrogging. A token renewal path was needed because automatic reconnect cannot
prompt for a password; unsupported protocol offers are rejected before renewal.

The stage-5 integration fixture proves an offline edit is stored, survives
process restart, catches up the other client's accepted edit before retry, and
converges to identical accepted history on both clients. A stale-cache fixture
proves mismatch never uploads. Full dev CTest passed 17/17 with loopback enabled,
release configure/build passed, and `git diff --check` passed. Systematic crash,
send/ack, rejection and revocation points remain T-505's gate.

## 2026-10-13 — T-505: interrupt offline edits at recovery boundaries

Both SQLite stores now request WAL with `synchronous = FULL`, making successful
transaction commit the explicit durability boundary for canonical events and
the local outgoing queue. The queue tests abort an insert before commit and
abruptly terminate a child after commit; reopening proves rollback leaves no
work and committed work retains its exact batch. The latter is process-crash
evidence, not a claim about hardware power loss.

Real client/server fixtures drop an acknowledgement after host commit, revoke a
disconnected participant, restart two offline writers editing the same block,
and exercise terminal rejection/refusal while dependent work is queued. Exact
event bytes and history hashes converge on both restarted clients; revoked or
blocked work is retained locally. The existing missing-sequence fixture proves
the cache fails closed without a partial write. Full dev CTest passed 17/17 with
loopback enabled, release configure/build passed, and `git diff --check` passed.
This closes Stage 5; Stage 6 begins with T-600's private-object contract.

## 2026-10-13 — T-600: bind private sub-conversation ownership and visibility

The reserved `conversation.create.anchor` field now has a complete contract in
protocol §4.1.1 and ADR 0018. A child is an independent, one-level, same-host
conversation. Parent and child access never imply one another; only child
members learn its id, and the parent link appears only to actors authorized for
both. Creation and initial invitations share one all-or-nothing child batch.
The current operation set has no conversation deletion, so anchor tombstones
and the child history persist; position-identity loss rehomes the anchor to its
block under ADR 0009. Revocation stops future server disclosure but cannot erase
previously delivered bytes. There is no installed population or alpha data to
migrate, and this uses the existing reserved operation field.

The wire vectors specify create/invite, membership, cross-scope denial and
revocation. `tst_wire` verifies the anchored create payload's exact canonical
bytes and round trip. Full dev CTest passed 17/17 with loopback enabled, release
configure/build passed, and `git diff --check` passed. T-601–T-603 now have
separate object/ACL, rendering and end-to-end privacy gates.

## 2026-10-13 — T-601: enforce private child-object admission and wire ACL

Anchored creation now validates the parent's current writer membership before
examining its identity or content, then requires a same-host root parent, live
anchor block, and a position the document adapter can resolve or has detached
under ADR 0009. The child remains an ordinary independent conversation id with
its own log and membership projection; the existing atomic batch transaction
commits the create and initial invitations together.

The wire audit found that unauthorized submissions reached `LocalTransport`
and were returned as `Resolved`, echoing the guessed conversation id. The socket
now refuses non-member submissions before dispatch, like history, subscribe and
draft routes. A raw WebSocket test verifies Carol's membership and ID-free
constant refusals across these routes, proves Bob's child membership does not
grant parent reads, and verifies a failed initial invitation leaves no child.
The socket target passed 26/26, full offscreen dev CTest passed 17/17, release
configure/build passed, and `git diff --check` passed.

## 2026-10-13 — T-602: render authorized child anchors in the parent

`StoreConversationSource` now derives child links from the current actor's
conversation memberships and each authorized child's anchored creation event.
The links are a visibility projection, not parent-log events or snapshot data,
so an unchanged cached parent frontier cannot hide a new link or preserve a
revoked one. A link is attached to its parent block, follows a detached
within-block identity under ADR 0009, and keeps a tombstoned anchor visible.
The shell shows a generic “Private reply” affordance and asks the existing
authorized source path to read the child again when followed.

Source and real socket/window tests prove that dual-authorized Alice follows the
anchor while parent-only Carol receives no child membership, id, link, title or
content. The full integration suite exposed an old timing assumption in the
offline composer test: it opened a conversation after any membership appeared,
before that conversation's accepted prefix had necessarily arrived. Waiting for
the target wave and prefix made the flow deterministic. The host fixture helper
also now restores both the shared writer and transport actors together. Full dev
CTest passed 17/17, release configure/build passed, and `git diff --check`
passed.

## 2026-10-13 — T-603: prove private participant-set divergence

The stage-6 integration now exercises both directions of independent access.
Raw socket capture proves Carol receives only the parent membership and parent
history across initial login and token reconnect; a child history, subscription
or draft probe receives the constant refusal. Bob's child membership does not
include the parent, and a raw parent-history request returns that same refusal
without parent title or body bytes. Real windows prove Alice and Bob can read
the child, Bob cannot render the parent, and Carol sees no child link or private
text at the head or in historical parent playback. Playback remains a local
source read. Search is deferred to T-802 because the product has no search route
or index yet. The full dev suite passed 17/17, release configure/build passed,
and `git diff --check` passed; Stage 6 is complete.

## 2026-10-13 — T-700 provider authority and catch-up

Stage 7 now has a binding boundary before provider implementation. One home
owns each canonical `<random-id>@<provider-domain>` conversation, membership,
sequence, accepted bytes and idempotency receipts. Provider replicas are
complete verified caches; actor-facing reads retain ACL-filtered gap semantics.
This distinction prevents a replica from claiming a verified prefix after
silently skipping an event.

XMPP remains useful for domain identity, service discovery, targeted committed
invitation notices and lossy invalidation, but it is not the history or
submission protocol. ADR 0002's old `XmppTransport` consequence blurred that
boundary, so ADR 0019 supersedes that consequence and keeps the rest of ADR 0002,
including the XMPP choice and MUC rejection. XEP-0060's transient payloadless
notification form has no item ID, so the preferred version hint uses a bounded
persistent notification-only node with version as item ID; if a service cannot
provide that, a direct two-field invalidation is permitted.

There is no Wave install base or retained deployment data. T-701 therefore
starts with canonical host-qualified IDs and carries no old local-ID migration
or fallback resolver. The new provider spec and fixture cover invitation,
trust, revocation, uncertainty, catch-up, mismatch, gaps and private-object
isolation for T-701–T-706.

## 2026-10-13 — T-702 local home authority

The socket server now has one configured canonical home domain, selected by
`WAVE_HOST` (development default `waves.local`). It refuses to start on a log
containing foreign-home conversations, refuses sessions for actors outside its
own domain, and checks the home before looking up any requested conversation
or processing a submission/draft. The foreign-create regression proves no
foreign object is persisted; a foreign history request gets the same constant
refusal, and a mismatched store cannot be bound to another home. Provider-level
authenticated forwarding and canonical remote event responses remain T-705,
where that route exists. Focused authority test and full dev CTest (17/17),
release configure/build and `git diff --check` passed.

## 2026-10-13 — T-705 provider service transport

The provider service is now a separate, mutually authenticated HTTPS data path.
The server binds the TLS client certificate's canonical DNS SAN to explicit
local provider trust, then serves only ID inventory, complete hash-verified
history pages and home-admitted batch forwarding. It reuses `EventStore` and
`LocalTransport`, preserving the home's canonical log, authorization and
idempotency receipt behavior. The typed client verifies the discovered home
identity, current trust, history chain and accepted event/receipt pairing before
returning data to its consumer.

An in-process live mTLS test covers all routes, exact duplicate results,
untrusted peer rejection, actor/provider binding and trust revocation. The full
19-target dev suite and release build pass. Two-provider recovery after restart
and link outage is a T-706 replication gate, rather than a second T-705 service
gate; that test needs two independently configured providers and verifies
catch-up using the transport built here.

## 2026-10-13 — T-703 patch QXmpp's accepted S2S socket

The live S2S listener test exposed a dependency defect that prevented any
cross-provider XMPP flow: QXmpp 1.16.3's `QXmppIncomingServerPrivate` discarded
the accepted socket and constructed an unrelated `XmppSocket` from its QObject
parent. The same defect remains in the inspected 1.18.0 source. A one-line
downstream patch now attaches the accepted socket, with a pinned build helper
and a Wave regression that fails against stock QXmpp and passes against the
patched library. This keeps the accepted XMPP architecture and auth model while
making the dependency behavior testable. It does not complete T-703: the
two-provider dialback, discovery, presence and targeted invitation gate remains
required.

## 2026-10-13 — T-703 cross-provider XMPP gate completed

The two-provider flow exposed a second QXmpp defect: its strict bare/full-JID
comparison ignored a valid resource-qualified response to a request addressed
to a bare service account. A second pinned patch accepts the response only when
stripping its resource yields the exact requested bare JID; full-JID requests
retain exact matching. `tst_provider_federation` then passed eight consecutive
runs through S2S dialback, discovery, presence and targeted invitation
delivery. Its intermittent teardown heap failure came from the test log buffer
being destroyed before cleanup processed queued QXmpp logs; moving the buffer
before the cleanup guard fixed that lifetime. T-703's acceptance gate now
passes; T-704 live invalidation and T-706 replication recovery remain open.

## 2026-10-14 — T-704 committed invalidation publication

Invalidation publication belongs after the canonical append resolves, not in
the writer or the XMPP codec. `SocketServer` now queries current participant
domains from `EventStore`, rechecks provider read entitlement and sends only the
conversation id and committed sequence. A failed entitlement query produces no
notice. The two-provider test exercises this production path by committing a
rename and observing the exact sequence over S2S. The old T-704 plan asked for
consumer catch-up evidence, but that consumer is not implemented until T-706;
we clarified the boundary rather than pulling replica persistence and recovery
forward. The receiver signal itself cannot advance state. A follow-up review
against the binding T-700 plan and spec found that startup/reconnect/periodic
reconciliation is explicitly assigned to T-704, so publication alone does not
complete that task. T-704 stays open until the T-706 replica consumer provides
the required catch-up evidence. The full dev suite passes 20/20, and the focused
live provider and entitlement tests pass.

## 2026-10-13 — Provider replicas use the same verified event store

T-706 joined the provider service and XMPP invalidation publisher with a real
durable replica consumer. The home remains the only writer. A notice is only a
fetch hint: each provider inventories current membership and advances from its
persisted sequence/hash after the service client verifies a complete history
page. Startup, reconnect and periodic inventory use the same path, so missed,
repeated and stale notices do not need separate correctness rules.

The independent-provider ACL test exposed an important storage detail: accepting
replica event rows without rebuilding the projections made a complete replica
appear empty to local authorization checks. `ingestDelivered` now builds
producer claims, anchor pins and conversation projections inside the same
transaction as the verified page. The transaction boundary matters because an
ACL decision must never see a frontier that has committed without the derived
membership state corresponding to those events.

The recovery gate now runs through Beta's actual WebSocket consumer route as
well as the provider service: concurrent edits are serialized at Alpha, an
identical batch retry returns the retained result, private-child visibility is
checked independently from its parent, and a restarted Beta store catches up
after Alpha's service outage. This closes T-704's catch-up requirement along
with T-706; there is no consumer-install compatibility obligation to preserve.

## 2026-10-13 — Stage 8 remains on the canonical event model

T-800 bound the five selected extensions before implementation. Attachments use
immutable digest-addressed bytes with a typed event reference; committed bytes
remain available because accepted history has no compaction or hard-delete
operation. Search and semantic playback are disposable projections, robots are
ordinary authenticated actors constrained by both membership and credential
scope, and the first gadget is a declarative checklist rather than executable
content.

No Stage-8 feature needs a new conversation operation today. That preserves the
closed operation set while leaving each task responsible for proving its typed
body and ACL path. A future need for a new operation must amend protocol 0001,
including replay, inversion and denial vectors, before implementation.

Because Wave has no installed users, providers or retained data, the Stage-8
portfolio can use a coordinated protocol-3 cutover after all five gates pass.
We do not need a speculative rolling-compatibility layer for clients that do
not exist. Private children retain independent ACLs across search, attachment
reads, robot scope and semantic playback. ADR 0020 and spec 0005 bind these
choices; each feature still needs its own end-to-end CTest gate.

## 2026-10-13 — T-802 search is a disposable, actor-bound projection

The store rebuilds current and historical text from accepted events, while the
shell depends only on `ConversationSearch`. Full Unicode case folding uses ICU
privately in `Wave::Store`; the core seam stays Qt-Core-only. The socket derives
the actor from its authenticated session and rechecks the readable-set
fingerprint immediately before disclosure. Restart, provider-replica catch-up,
non-member isolation and revocation between evaluation and serialization are
covered by executable tests. T-803 is next; the coordinated protocol-3 boundary
still waits for every Stage-8 feature gate.

## 2026-10-13 — T-803 robots use revocable scoped credentials

Robot connections now prove a provider-issued 256-bit secret whose digest is
stored in `server.db`. The server derives the actor from that credential, checks
current conversation and operation allowlists on every submission, and then
uses the same membership and role authorization as a human participant. The
socket receives no renewable bearer token; rotation replaces the secret and
revocation blocks submissions on already-open sockets. `tst_robots` verifies
event attribution, denial boundaries, rotation, revocation and replay.

The first full regression run caught that switching the transport to robot
credentials had also made `setCredentials` clear an established human token.
The existing reconnect test intentionally supplies the same actor with an empty
password before restarting the host. Preserving the token for the same actor
and clearing it on actor change restored that contract. All 23 dev CTest targets
and the release build pass; T-804 is next.

## 2026-10-13 — T-804 keeps gadgets declarative and revision checked

The first gadget is a single registered `checklist/v1` node in the existing
typed block format. The host validates exact fields, Unicode scalar limits,
stable item ids and item counts; a native checkbox submits the complete typed
body through the existing `block.replace_body` revision check. No script or
HTML enters the log. Unknown historical nodes retain their original body string
and render as unsupported plain text with body editing disabled, while the host
rejects attempts to write an unsupported type or version.

The two-client gate found that adding a raw canonical-body field to every
`BlockSummary` changed equality for ordinary text snapshots even though their
visible state had not changed. `StoreConversationSource` now supplies that field
only for checklist editing and unsupported fallback. `tst_gadgets` verifies
member parity, the stale-revision rollback, restart and historical replay, and
non-member denial at both socket and source boundaries. All 24 dev tests and the
release build pass; T-805 is next.

## 2026-10-13 — T-805 semantic playback is an authorized derived read

Semantic navigation now lives behind `ConversationSource`. The store builds
and caches a disposable event-kind index only after verifying canonical
history; it checks current membership before returning a target or head, and
rebuilds when the log advances or a source restarts. Each UI action routes its
sequence through the ordinary historical view, leaving replay as the single
renderer. Parent and private-child histories are queried independently, and
revocation prevents even the head from being returned. The store-backed gate
also drives all three playback controls. All 25 dev CTest targets and the
release build passed; the coordinated Stage-8 demo gate remains.

## 2026-10-13 — T-806 releases the Stage-8 portfolio on protocol 3

The default socket client and server now negotiate protocol 3, and the provider
service requires one `X-Wave-Protocol: 3` marker before serving any route. This
is a coordinated cutover: a protocol-2-only client receives no membership, and
an unmarked or version-2 provider receives HTTP 426. With no installed users,
providers or retained data, a mixed-version fallback would preserve no useful
deployment and would leave the selected typed payloads unavailable to normal
consumers.

Stage-8 features now run on the production path without test-mode switches. A
live two-client shared-conversation workflow covers attachment upload, download
and history replay; current and historical search; a revision-checked checklist
update; a scoped robot contribution; semantic playback; and parent-only search
isolation for an anchored private child. The durable attachment test closes and
reopens the event and blob stores to confirm replay. The full dev suite passes
25/25 and the release build passes. T-707 was cancelled because its stated
strategy-shift condition has not occurred; a future shift should open a new ADR
and task instead of leaving a dormant queue entry.


## 2026-10-13 — T-908: make the shipped system visible and runnable

The user had a finished engineering queue but no deployment, demo or practical
explanation. T-806's shared “demo” was an authenticated socket integration test,
not a launchable experience. Added a dedicated composition root and Python
supervisor: two independent production provider stacks, two local QXmpp servers,
a loopback S2S proxy, generated mutually trusted TLS identities, separate client
XDG roots and ordinary event-log seeding. Providers share a demo host process,
not stores or authority; the guide explicitly limits failure-isolation claims.
A foreground launcher keeps cleanup, persistence, reset and diagnosis concrete.

Initial live seeding failed because private create/invitations and content were
combined incorrectly; creation/admission now uses its atomic batch before the
content insert. The host uses durable document producers and retained history
like the production server. The verifier builds a fresh authenticated client
cache and proves a CollabText text edit, not merely a replacement or library
mutation, traverses Beta to the canonical Alpha home and back.

A real restart failed with `event store contains a conversation for another
provider`: the Stage-7 startup guard rejected legitimate persisted replicas
before any consumer could reconnect. With a replica synchronizer configured,
startup now allows those caches; each read/write route still requires current
entitlement and actor ACL. The expanded federation test reopens the consumer
listener, asserts no foreign membership before fresh inventory, then verifies
Bob receives the authorized replica. Without a synchronizer the original guard
still rejects a foreign store. This is a repair within ADR 0019, not a new model.

Actual window captures exposed a vertical stretch separating the header from
the document, and checklist rows sized from the empty text label, clipping the
native controls. Removed the header stretch, reserved wrapped typed-widget
height and hid the unused checklist text label. The live gadget test checks
child geometry and header placement. Capture mode waits for authenticated
connection and stable geometry/sequence; an immediate grab had recorded both
unfinished layouts and a still-connecting cached window.

The walkthrough offers Carol as an optional third real client: she sees the
parent but neither child identity/link. It states that live draft previews are
same-provider only, and that attachment transfer, private creation and robot
management lack full GUI workflows. README, AGENTS and ONBOARDING still pointed
to completed earlier stages; reconciled those summaries with TASKLIST's later
Stage-8 decisions instead of treating them as new work.

Evidence: the verifier passes twice across complete provider restarts; three
fresh authenticated Qt captures were inspected; the final required dev suite
passes 25/25 in 137.28 seconds; dev/release configure/build pass. The kit is left
seeded and stopped, ready for `./scripts/demo.py`. This establishes reproducible
startup and the named gates, not a claim that a person has completed the manual
walkthrough or that public hosting has been packaged.


## 2026-10-13 — T-909: drive the gestures the demo checks missed

The user's first hands-on session found three failures: clicking Alice's picnic
text did nothing; hover buttons narrowed the text into a column; deleting Bob's
reply as Carol crashed Bob. T-908 proved authenticated startup, API writes and
static rendering, but did not drive these interactions. The existing shell
test named `clickingABlockOpensAnEditorOnIt` called `beginEditing` directly.
It now presses the actual label, types and closes the visibly sized editor.

A label accepts its own mouse event for selection, while the filter recognized
only the row's `blockId`. Resolve the pressed label to its block row and consume
the handled event. Hide the replaced label and measure plain-text editor height
in font lines rather than treating document line count as pixel height.
Hover actions now occupy a separate flat sibling row below the paragraph,
leaving its reading width unchanged. Insertion scanning skips action siblings
so an editor still lands after the anchor's reply subtree.

The actual user core (PID 1475852) proves the crash: over 40,000 stack frames
repeat `revealChrome`, `setVisible`, synthetic enter/leave and `eventFilter`,
ending in `QTextEngine::resolveFormats`. Deferring hover work by stable block
identity and guarding visibility changes/row teardown prevents that recursion
and stale-widget callbacks. The canonical structure, operations and engine
interfaces are unchanged.

Real cross-provider editing exposed another failure: Beta refused an authorized
foreign draft, and the consumer treated that constant refusal as a failed
session. Replica endpoints now check entitlement and actor ACL, then drop
unsupported ephemeral previews and withdrawals. Unknown/unauthorized objects
still receive the constant refusal. Protocol §9.4 records this implementation
boundary; cross-provider live drafts remain outside the delivered route and
no ephemeral text enters history. Durable edits remain host-authorized.

The new live gesture regression launches two independent provider stacks with
three real client caches/windows. Alice and Bob type through actual editors;
Bob replies and Carol deletes three replies, including one Bob is editing.
It waits for an accepted Bob block id, not the optimistic copy. A deleted last
reply may disappear with its empty unanchored thread under §4.8, so the gate
checks an accepted tombstone in each cache and no live reply in any view rather
than demanding that discarded thread remain painted. This corrected an overly
strict first assertion; it does not change deletion semantics.

Evidence: the gesture scenario passes offscreen and on native XCB in Xvfb
(6.459 s), and its capture is inspected. Shell QtTest passes 186/186. The final
ordinary required CTest command passes 25/25 in 108.61 seconds; dev/release
configure/build pass. Initial isolated runs redirected only test S2S sockets
to alternate local ports with a temporary shim while the user's demo held
5269. The demo subsequently stopped, so the final suite ran without the
shim. No test touched or reset `.demo/`; the user's accepted conversations
remain intact. Existing clients must be restarted to load the fixed binaries.

## 2026-10-13 — T-910: assess the product beyond the completed engineering queue

The user requested a broad report after using the demo. The architecture/product
review separates shipped workflows, tested capabilities, proposed directions
and unverified code-review risks. It explains that client transport is a
replaceable Wave seam, XMPP is provider control/discovery, and HTTPS carries
provider data under one immutable home authority. Groupware embedding is
promising but the public shell currently exports a whole MainWindow, not a
supported reusable conversation widget. Recommendations do not amend the
roadmap or silently authorize new model changes.

Current code suggests separate follow-ups for formatted-body click handling
and recoverable text after asynchronous root-contribution refusal; neither
is claimed as a reproduced failure. The report reuses T-909's scoped behavioral
evidence without calling a documentation review a new product gate. Qt and
Matrix primary documentation support the external comparisons. Older core
README and WaveTransport comments still predicted XmppTransport and a future
CRDT; these were reconciled with accepted ADR 0019 and delivered Stage 4.

## 2026-10-13 — T-911: adopt product work before further architectural expansion

The user explicitly asked to turn the T-910 assessment into an executable queue
and roadmap, ordered from the clearest useful work to questions needing deeper
planning/testing. Stages 9–11 now order reliability and complete existing-format
workflows, a supportable single-provider pilot, then operational federation.
Stage 12 is planning-only: groupware direction, richer authoring/robots, undo/
review/drafts, identity/awareness/personal state, and long-term authority/privacy/
data lifecycle require the user's concrete choices and new governing contracts.

Task cards give prerequisites, scope, acceptance and specific escalation
triggers. The shared execution plan requires actual gestures and native review,
separates automation from user evidence, and includes mandatory user/operator
gates after each implementation stage. Routine repairs remain authorized;
external deployment, irreversible data policy and unresolved model changes are
not inferred from broad headings. Current history is preserved, and future pilot
data gets a prospective preservation/upgrade contract rather than repeating
alpha-era no-data exceptions. No production architecture decision is changed
by adopting this queue. AGENTS/current state/onboarding now point to T-1000.

## 2026-10-13 — T-1000: route formatted paragraph clicks through the viewport

The T-910 review's formatted-click concern reproduced in a shown MainWindow. A
QTextBrowser sends real pointer events to its viewport, where no filter was
installed; the old filter also stopped at the browser's `blockId` rather than
resolving the enclosing `blockRow`. T-1000 adds the viewport filter and explicit
text-widget-to-row resolution. It defers editing until release so a short click
opens the editor while a drag remains a native text selection; a click on a typed
link remains outside paragraph editing. No protocol/model decision was needed.

Evidence uses both a diagnostic shell fixture and a two-provider integration
case: Alice appends a paragraph, derives and submits a typed bold mutation through
her authenticated writer, and the test waits until the accepted format appears
in Alice, Bob and Carol's projections before clicking it in the real window.
This closes the gap identified while reviewing the task evidence; the test is not
limited to hand-built render data. The user's demo owns `::1:5269`, so the full
CTest pass rerouted only test-process calls to 45269 with the existing local
socket shim; it left the demo untouched. Native capture, 188 shell assertions,
25 CTest targets and dev/release builds pass.

## 2026-10-13 — T-1001: separate immediate recovery from durable recovery UI

The late asynchronous root-rejection path reproduced in code: after withdrawing
the optimistic copy, the pane had no remaining user-visible text. The pane now
restores a single rejected root contribution into the composer, following the
existing user-controlled retry path; focused shell regressions pass for late
root and reply refusal/rejection behavior. The root regression proves there is
no automatic retry and a deliberate edited retry has a new batch id. The
loopback queue-persistence test now submits through a real window: its injected
SQLite failure leaves the draft editable, shows the error, creates no durable
queue row and does not advance host history.

Restart recovery is not expressible through an existing shell API. ADR 0016
requires terminal user content to remain locally recoverable; ADR 0017 forbids
exposing the stored outgoing queue to the GUI. Further inspection showed that a
new retry placed behind its rejected predecessor would remain blocked, while
allowing later batches to pass could lose their dependency. The plan now
requires explicit queue replacement/discard semantics and batch-correlated
writer settlements before specifying the `local.db` migration. This model
decision remains open for the user; T-1001 stays in progress.

## 2026-10-13 — T-1001: make rejected work explicitly recoverable

The user chose restart-safe recovery. ADR 0027 amends ADRs 0016–0017 and
protocol §7.5: an edited retry gets a fresh immutable batch id linked atomically
at the failed batch's logical position; temporary retry keeps that id and bytes.
Discard remains a hard barrier, and each later dependent batch is presented in
order for explicit edit/rebase or discard. None is uploaded just because its
predecessor was discarded. A typed local recovery capability and local schema
v7 preserve the store/shell boundary and all accepted history semantics. This
closes the design question; implementation and restart/window evidence remain
open under T-1001.

## 2026-10-13 — T-1001: implement durable queue recovery

Added the additive local schema-v7 recovery linkage, actor-scoped recovery read
seam, atomic replacement/discard actions, replacement-aware queue pumping and a
Local-menu recovery dialog. A replacement is a new immutable batch at its source's
logical position; discard leaves later dependent batches gated for explicit
recovery. Correlated batch-start/settlement notifications now keep multiple
optimistic root posts and replies independent when host answers arrive out of
order. Migration, replacement/discard/barrier, orphan prevention, dialog display
and out-of-order shell settlement regressions pass. Full non-loopback CTest passed
17/17 and the shell suite passed 190/190; unrestricted CTest still fails eight
socket-listener targets because this environment refuses loopback ephemeral
bindings. T-1001 remains open until a real-window recovery/restart flow is driven;
the current shell dialog test verifies its real window against a scripted
recovery source, while durable recovery and restart migration are covered in
separate store tests.

## 2026-10-13 — T-1001: verify real-store recovery and close the task

The recovery window now runs against a reopened `LocalStore`, `StoreConversationRecovery`,
`StoreConversationSource`, `QueuedWaveTransport` and the canonical event store.
An edited replacement commits locally before its optimistic block is rendered;
the test observes that boundary before host submission. The local host accepts the
fresh replacement at the original block identity and then its dependent reply.
A separate explicit discard leaves its dependent reply actionable in local state
and absent from accepted history. SQLite triggers fail between replacement and
discard metadata writes; after rollback and reopen, the source and dependency are
still available, and an explicit discard survives another reopen. Both build
presets pass and the full loopback-enabled CTest suite passes 25/25. T-1001 is
complete; T-1002 is next.

## 2026-10-14 — T-1002: refuse unsafe plain-text fallback for typed bodies

The first real-window edit exposed a concrete data-loss path: the text editor
flattened a typed body, then an unsupported CRDT update fell through to a
`text/plain` replacement. ADR 0028 makes fallback permission an explicit,
local-only capability decided by the document implementation. The writer now
refuses before submission when the body is structured, and the shell keeps the
draft in the same editor with a useful reason. Snapshot codec v2 retains typed
summary fields; old disposable snapshots rebuild from canonical history.
Evidence covers native editing, exact accepted bytes, attachments/checklists,
formatting through both concurrent arrival orders and replay, both build
presets, and the complete 25/25 socket-enabled CTest suite. T-1003 is next.

## 2026-10-14 — T-1003: make save, pending and cancel states visible

The editor must not infer durability from queue totals: multiple windows and
submissions can change those totals concurrently. ADR 0029 therefore adds a
payload-free, batch-correlated local signal after queue transaction commit and
forwards it only through the writer that owns that submission. The UI can now
distinguish unsent edits, durable local queueing, host acceptance, retry and
rejection while the footer continues to report connectivity separately. Gesture
guidance explains pause/blur, Enter, Shift+Enter and Escape; rejected text is
retained, and Escape does not imply undo of an accepted or submitted batch.
Shell and live two-window checks pass, including offline queue then reconnect;
inspected waiting/accepted captures, both build presets and socket-enabled full
CTest 25/25 complete T-1003. T-1004 is next.

## 2026-10-14 — T-1004: expose bounded attachment transfer in the GUI

The attachment capability is injected separately from `WaveTransport`, keeping
file bytes out of the canonical event log and preserving the existing protocol
and server authorization boundary. The UI uploads first, then submits one typed
attachment reference as a standalone root block; an upload or submission failure
cannot leave an accepted-looking reference. Download uses the authenticated
transfer capability, native save confirmation and `QSaveFile` for atomic output.
The 25 MiB bound and one-shot transfer contract remain unchanged. Native
Alice/Bob provider gestures verified identical saved bytes by SHA-256 and
path/byte-free event data; oversized input and transfer failure submit no
reference. Dev/release builds, shell tests 194/194, focused native workflow 3/3
and full socket-enabled CTest 25/25 pass. T-1005 is next.

## 2026-10-14 — T-1005: create and edit checklists in the window

Checklist authoring fits the accepted `checklist/v1` schema and ordinary typed
body operations; no gadget runtime or merge semantics are needed. A native
dialog creates the initial label/items and edits preserve ids for renamed rows.
Each update replaces only the checklist node inside the current typed body and
uses the displayed block revision. If that compare-and-swap fails, the client
retains the attempted values per conversation so the user can reopen and review
them against the refreshed canonical state. Two authenticated clients verified
create, add/rename/remove, toggle, stale refusal, typed-node preservation,
restart and playback. Both builds and all 25 socket-enabled CTest targets pass.
T-1006 is next.

## 2026-10-14 — T-1007: isolate account sessions behind profiles (in progress)

The profile UI is app composition policy, so profile persistence and session
reconstruction stay in `src/app`; `waveshell` receives only a switch-account
gesture and generic transport status. A stable UUID selects each profile's
separate event cache, local queue/read state and document-producer stores. The
settings record contains only profile metadata; server passwords and the
transport's session token stay transient. Existing CLI/environment automation
continues to use its original data root without merging the legacy demo store.

The empty-profile Alice login, two-profile switch/restart, profile-specific
producer identity and secret-absence checks pass. Full dev CTest is 26/26 and
both build presets pass. The task remains open for native-display review: only
the isolated Xvfb form and account flow could be driven here, so native display
dimensions/scaling have not been observed.

## 2026-10-14 — T-1007 follow-up: make rejected login recoverable

The GUI was exercised with a rejected password against the disposable demo
provider. Its actionable status text had been clipped after a long local-cache
diagnostic; it now takes priority until a successful connection clears it. The
same profile can be reopened from Local → Switch account and retried with the
correct password, and neither password appears in settings. The error capture
is stored as `docs/images/t1007-auth-recovery-xvfb.png`.

The unreachable-endpoint socket test initially kept its expected reconnect loop
alive until fixture teardown, which caused later socket cases to fail
intermittently. It now disconnects after observing the generic problem. The
socket suite passes 30/30 and full dev CTest passes 26/26. Native-display review
is still required before T-1007 closes.

## 2026-10-14 — T-1006: create and manage private replies in the window

The GUI now creates an anchored child and initial invites as one existing
protocol batch. A dialog lets the creator select parent participants and add
outside-parent addresses, then shows the exact included audience. The provider
route remains home-authoritative: ADR 0030 and provider spec 0004 version 3
permit a trusted replica to forward only a new anchored-child batch through a
currently entitled parent; the home validates and sequences it.

The real-window test exposed that a client retained stale local ACL rows after
the server announced revocation. The latest membership set is now stored
separately from cache watch state and gates conversation views and derived child
links immediately; a membership change refreshes an open pane. The integration
tests cover invitation, replica forwarding, parent/child isolation, child-only
nesting refusal, last-owner refusal, removal and reconnect. Dev/release builds
and full socket-enabled CTest 25/25 pass. T-1007 is next.

## 2026-10-14 — T-1010/T-1011: repair Stage-9 editing and discovery findings

The first user run supplied the missing product-level evidence for Stage 9.
Accepted autosave refreshes must preserve the active editor's caret and focus;
starting an edit must not implicitly select its whole paragraph. Keep actions in
a distinct row, retain them while the pointer crosses the gap, and measure the
wrapped status label below the edit surface. Private replies use the existing
audience dialog and get an explicit label. Rejected-batch dependants remain
behind ADR 0027's barrier; expose the existing recovery path rather than
weakening queue semantics. The user also found checklist creation difficult to
discover and bottom-only; inline widgets, richer authoring and edit attribution
remain future planning topics because no authoring grammar was accepted here.

The retained session data was inspected read-only: both Alice and Bob caches had
the server's 21-event history, while Bob's local queue had a rejected batch and
four dependent pending batches. This distinguished blocked local work from
missing canonical events. Shell and multi-client tests cover the repairs; dev
CTest 26/26 and release configure/build pass. Both tasks and the Stage-9 gate
remain open for the user's focused native retest.

## 2026-10-14 — T-1009: user passes the repaired Stage-9 workflow

The user retested the demo after the T-1010/T-1011 fixes and reports that
everything works. Stage 9 and both repair tasks are complete. Record the
remaining private-thread discoverability gap as an accepted UX limitation: a
child is not visibly identified as belonging to its parent except for the
indicator in the parent that opens it. Queue a clearer relationship cue for
T-1301's future conversation-canvas planning; it does not block the completed
gate. T-1100 is next.

## 2026-10-14 — T-1100: inventory the single-provider pilot state

The provider's backup boundary is the complete `WAVE_SERVER_DATA` tree, not
just `wave.db`: it includes canonical events and idempotency receipts,
`server.db` credential hashes, the durable `document-producers/local.db` actor
counters/history, and attachment staging/content-addressed files. Device
`local.db` remains separate because it holds user cursors and recoverable outgoing
work. The runbook uses a restrictive, isolated local sandbox and proposes
indefinite retention of accepted history, receipts and referenced attachments
until the user chooses a real-pilot policy.

Source inspection confirmed that `wave-server` currently binds a non-TLS
WebSocket listener to loopback and the release CMake install rule omits
`wave-server`. So the runbook does not call the current build a remote-safe
installation; T-1101 owns package/supervision and secure routing. Temporary
`create-user`/`status` smoke validation passed without touching retained data.
The user has been asked for target machine, domain, audience and retention
expectations; T-1100 remains open until those are supplied or sandbox-only work
is explicitly chosen.

## 2026-10-14 — T-1100 follow-up: exercise the stopped-state archive recipe

The draft's prose backup/restore instructions were not concrete enough for an
operator to reproduce. Added exact Linux `tar`, SHA-256 verification, isolated
extraction and status commands. Exercised them against a disposable state tree
with one disposable account: the checksum passed and the extracted server
opened successfully. This checks the mechanics and file set, not history,
receipt, private ACL or attachment fidelity; T-1102 still owns that stronger
gate. No pilot policy choices or real service use were inferred from the test.

## 2026-10-14 — T-1100: separate the local contract from real-pilot choices

The roadmap permits local sandbox preparation to continue while machine/domain
and retention choices are pending; it requires those choices before external
deployment. T-1100's runbook, state inventory, proposed no-deletion default,
local start/stop steps and archive/restore commands are complete and smoke-tested
without touching retained data. Close the documentation task and begin T-1101
against disposable localhost state. Keep the user's target, audience and
retention selection as a hard precondition for a real service or the T-1106
operator gate; the prior plan wording that held all local work was stricter than
the ROADMAP and has been corrected.

## 2026-10-14 — T-1101: first secure service implementation checkpoint

Added a separate `serve` mode with fail-closed certificate/key validation and
a loopback default, retaining `listen` as the plaintext development path.
WebSocket clients now accept `wss://` through Qt's default trust/hostname
verification and refuse non-loopback `ws://`. `wave-server` installs with a
systemd unit and secret-free sample environment; account/login passwords are no
longer accepted as command-line arguments. Added a pinned CollabText Core build
helper. The temporary install and the existing full loopback-enabled suite
passed, but socket tests required the approved unsandboxed loopback run. A
separate client over trusted WSS, certificate-failure behavior, persistence
after service restart and unit verification remain before T-1101 closes.

## 2026-10-14 — T-1101 follow-up: verify TLS and stage a relocatable runtime

Added socket coverage that refuses remote `ws://`, fails secure startup without
TLS identity, rejects a WSS certificate from an untrusted authority, and then
authenticates successfully after explicitly trusting the test CA. The complete
loopback-enabled suite passes 26/26. The release install now includes the pinned
QXmpp runtime SONAME beside the binaries and uses `$ORIGIN/../lib`; `ldd` resolves
it from the temporary install. A staged-root `systemd-analyze verify` passes.
The separate desktop-client-process/restart persistence workflow and the clean
CollabText helper build remain open; no real endpoint or host was used.

## 2026-10-14 — T-1101 follow-up: build the adopted Core from its pin

Corrected the helper to check out a newly cloned `--no-checkout` source before
testing cleanliness; otherwise it rejected its own fresh clone. Built
CollabText Core from the exact pinned commit in a clean temporary checkout and
installed it under `build-deps/collabtext`. A fresh Wave release configure/build
against that installed package passed. T-1101 still needs the separate desktop
client process and retained-history-after-restart proof.

## 2026-10-14 — T-1101: close the disposable secure-service gate

The packaged release server and two separately launched client processes
completed verified WSS account provisioning, conversation creation, restart on
the same state and endpoint, and history reads by Alice and Bob at the same
frontier. `wave-server status` confirmed the canonical id/frontier after the
clients finished. This closes T-1101's sandbox Done-when; it says nothing about
deployment to a real host. T-1102 is now active because coherent backup/restore
must preserve the full state inventory rather than relying on status/open alone.

## 2026-10-14 — T-1102: bind restore work to observable invariants

The restore gate requires more than archive extraction: exact accepted history,
attachments, private access, retained duplicate receipts, and producer counter
continuity. The plan uses an offline whole-tree archive and a distinct restore
root/port, keeping the original stopped to avoid concurrent use of provider
identity state. Online snapshots and cross-host identity cloning remain outside
the task until their consistency model is designed; local disposable proof can
proceed without pilot-domain, retention or host choices.

## 2026-10-14 — T-1102: verify the restored provider, not only the archive

Extended the stopped-tree smoke into a process-level restore fixture against
the installed release server. Three disposable users created a shared root, a
private anchored child, a referenced binary attachment, a retained accepted
batch receipt and host document producer state. After stopping the source, the
whole data tree (including observed SQLite WAL/SHM files) was checksummed,
archived and extracted into a separate tree. Both SQLite integrity and selected
canonical/user/receipt/producer/blob state matched before restored startup.
Alice and Bob verified exact history hashes and attachment bytes; Carol's
private-child subscription was refused without content. Alice's same-batch
retry returned its original sequence; the next text update advanced the
restored producer counter and added exactly one event without changing prior
history or the duplicate receipt. Dev build and all 26 CTest targets pass.
This closes only the local stopped-state gate; online snapshots, encryption
operations, cross-host identity cloning and a user-operated pilot restore
remain separate work.

## 2026-10-14 — T-1103: identify binaries and fail safely on unknown schemas

An application version alone is not enough to decide whether a desktop client
and provider can share retained data. Expose a build identity containing the
full source commit, mark dirty builds, and report retained reader schemas; only
claim the exact matching client/provider identity until another pair is tested.
Future-schema checks must precede persistent SQLite mode changes and DDL, so an
unsupported binary refuses without rewriting the data it cannot understand.

The T-1101 `3bf0660` provider state opened under the installed Release candidate
without a schema migration and retained root/private-child histories, hashes,
ACLs, attachment bytes, accepted receipt and producer continuity. The untouched
backup reopened with the baseline binary. Wave, local-producer and provider
future-schema tests verify byte-for-byte refusal. The user has already passed
the Stage-9 workflow and accepted the unmarked private-parent relationship as
a later T-1301 UX decision. T-1103 remains open because the complete CTest run
currently stalls in the optimistic demo's modal file-picker automation; its
other 26 targets pass. Do not interpret the partial suite as a release gate.

## 2026-10-14 — T-1103 follow-up: make the headless file chooser deterministic

The failure was in the GUI test driver: a fixed delay called `accept()` before
Qt had populated the chooser's selected path, so the modal dialog remained open.
The test now sets its directory and filename edit, waits for that filename to
appear, and rejects after a bounded timeout. This keeps the production dialog
and attachment UX unchanged while making the failure actionable instead of a
five-minute hang. The complete loopback-enabled suite now passes 27/27, closing
the T-1103 local retained-data gate. The preceding note's statement that the
full-suite gate remained open is superseded by this result.

## 2026-10-14 — T-1104: preserve useful diagnostics without leaking identifiers

Connection failures previously replaced the status bar's queue and recovery
counts, hiding whether the user had unsent work. Keep all three together. The
local queue bounds are now documented as 16 MiB per encoded batch, 64 MiB of
pending/in-flight encoded operations and 10,000 such batches per device. An
oversized-batch test proves the refusal is explicit and creates no durable row;
the existing injected SQLite failure test proves text remains in the composer
when the durable enqueue fails. Server refusal details remain constant.

Production warnings now omit conversation/filter IDs, batch IDs and raw backend
error strings on the audited local cache, queue and shell paths. A captured
invalid-history warning test confirms private conversation identifiers and
event text do not enter logs. The runbook maps connection, auth, queue, storage
and recovery symptoms to safe checks and actions; it does not tell operators to
edit or clear database rows. Dev and Release builds pass and full CTest passes
27/27. T-1105 is next; no retry, retention or protocol-limit policy changed.

## 2026-10-14 — T-1105: record the selected pilot target and measurable blockers

The user selected a target of 25 users, 1,000 conversations, 1,000 text events
per conversation, and 1,000 × 10 MiB attachments. The harness default of 128
bytes per text event is only a provisional assumption because the preset did
not specify text size. The user is unsure of latency and restore thresholds;
we leave those values unset and do not infer a support envelope from smaller
synthetic samples.

At selection time the workspace volume had 15,829,893,120 bytes free. The local
probe conservatively estimates 19,408,969,728 bytes including reserve and
refuses before creating data. The WSS probe's 50,000 history/user-unit and 512
MiB attachment bounds are also below target, and its additional participants
are not authenticated sessions. We preserve the target unchanged and keep
T-1105 open until the full workload can be run with 25 authenticated clients
on adequate scratch storage and the user supplies acceptable limits.

## 2026-10-14 — T-1105: make the WSS probe authenticate all pilot users

The selected workload names 25 users, so counting extra participant records as
users would not exercise the requested service shape. The WSS runner now
provisions a disposable account and independent authenticated session for each
user, makes all of them members of each generated conversation, verifies full
history catch-up for Bob and first-conversation catch-up for each additional
peer, then checks that all 24 peers receive every live update. A 25-session
smoke run passed and is retained as raw JSON. It demonstrates the test harness
and small-shape fanout only; it does not substitute for the selected workload.

The runner now accepts the selected WSS dimensions but its exact preflight
needs 19,287,515,136 bytes, with 15,615,508,480 available, so it exits before
creating temporary data. The local probe also refuses its larger estimate.
Keep T-1105 open until the full run can execute on adequate scratch storage and
the user chooses latency and restore thresholds. The earlier note's statement
that the WSS harness lacked 25 authenticated clients is superseded by this
implementation and smoke evidence.

## 2026-10-14 — T-1105: make capacity preflight failures actionable

The local and WSS workload estimators now report required and available bytes
before creating benchmark state. This turns the selected pilot's storage
constraint into a reproducible, non-destructive gate rather than an opaque
refusal. The local Release probe reported 19,408,969,728 required and
15,584,526,336 available; the WSS script reported 19,287,515,136 required and
the same available space. Both stop before writing the generated workload.

## 2026-10-14 — T-1105: verify available mounts before deferring the pilot run

The workspace volume does not have enough writable space for the selected
dataset. Inspection found a router-share mount with roughly 409 GB free, but it
is mounted read-only. The removable ext4 volume is also read-only and has only
about 9 GB free. No benchmark data was written to either mount. T-1105 remains
open until a volume with at least the probe's estimated space is writable; the
selected workload and its semantics remain unchanged.

## 2026-10-14 — T-1105: record selected-scale WSS saturation and interrupt cleanup

The user made a 42.9 GB writable scratch volume available, enough for the
unchanged selected workload's 19.3 GB WSS preflight. The run reached 3,582
canonical events across three full conversations and one partial conversation
in about 257 seconds while the provider consumed roughly 90–93% of one core.
The simple extrapolation exceeds 20 hours before attachment upload, catch-up,
or latency sampling; it is only a diagnostic signal. The exact partial counts
are recorded in `docs/capacity/t1105-wss-selected-partial.json`, and the
partial database and log remain in the user's scratch directory. The full
target remains unchanged and unsupported until the append path is profiled,
the cause is addressed if warranted, and complete measurements exist. User
latency/restore thresholds remain unset.

Interrupting the initial run also showed that `KeyboardInterrupt` bypassed the
runner's `except Exception` cleanup and left its provider running. Catch
`BaseException` at the outer resource-cleanup boundary, terminate the provider,
and preserve failure evidence. A controlled small-run SIGINT test confirms no
provider process remains and the partial tree is retained.

## 2026-10-14 — T-1105: optimize end insertion and bound the remaining append cost

A `-pg -g` profile of one 1,000-block conversation showed that resolving an
end insertion sorted the entire thread every time. Scanning for the greatest
sort key is equivalent under the `(sort_key, block_id)` order because block id
only breaks ties and cannot change the selected sort-key boundary. The order
regression and full CTest suite pass. A matched single instrumented pair showed
seed time falling 60.9→42.7 s, append p50 46.2→32.0 ms and p95 161.7→114.0 ms;
this is directional only. A normal Release WSS sample with 25 authenticated
sessions and one 1,000-event conversation took 60.9 s to seed. The profile also
shows roughly 503,500 `fold` calls and block-hash detachments: `LocalTransport`
replays the growing persisted prefix into a disposable document projection for
each submission. Avoiding that replay needs to preserve precommit document
validation, failure rollback, and all-or-nothing batches. Keep T-1105 open until
that design is implemented and the unchanged full target plus user-approved
limits are measured.

## 2026-10-14 — T-1105: bound validation reuse and record selected-scale failure

Avoiding per-operation replay requires carrying only disposable validator state,
never a second read model or source of truth. `LocalTransport` now retains at
most four `ConversationProjection` validators and checks each cache frontier
against the canonical event store before reuse. Stale entries rebuild from the
log; create, rollback, and failed append paths invalidate state. The regression
proves an aborted batch does not poison a subsequent submission and an external
append forces a rebuild. Release and all 27 CTest targets pass. A matched
25-session/one-conversation WSS sample reduced seed time 60.9→9.7 s and
contribution/live p95 130.1/132.4→7.8/15.1 ms; edit p95 was 244 ms, so this is
not a universal latency gain.

The unchanged selected-scale WSS attempt stopped at 566 conversations and
579,852 events, with 565 complete conversations and 702 blocks in the next.
The next plain-text contribution did not produce `Applied`. The probe currently
collapses explicit refusal/failure and its 30-second no-response timeout into
the same message, so the exact branch is unknown. The provider log has no
diagnostic and the kernel recorded no OOM kill; the scratch volume still had
about 39 GiB free, while the host `/tmp` tmpfs was full near the end. We cannot
attribute the failed operation to `/tmp` from the retained evidence. The user
judges this observed scale sufficient for current v1 planning and declined
another full-target run. Analyze the partial result as substantial but
incomplete scale evidence; do not call 566 a verified limit or a passing gate.
The runner now distinguishes timeout from explicit outcomes for future smaller
diagnostics. Do not repeat the multi-hour full target absent a new need, and do
not claim support or infer latency and restore thresholds.

## 2026-10-14 — User accepts T-1105 evidence and defers operator shakedown

The user said the 566-conversation result is sufficient for current v1
development, does not want another full run, and wants development to continue
with a shakedown later. Close T-1105 as the measurement/optimization deliverable
on the user's explicit disposition, while retaining the failed selected target
as a limitation. This does not mean the 1,000-conversation target passed or
establish a supported envelope. Begin T-1106 preparation from the existing pilot
runbook; leave its fresh-operator deployment, restore, and envelope acceptance
gate open until the user schedules the shakedown.

## 2026-10-14 — T-1106 shakedown preparation

Reviewed the current pilot runbook against the installed service unit, sample
environment and T-1102 restore procedure. Added the installed Release service
setup commands, account/TLS safeguards, explicit public-routing stop condition,
and a pass/stop checklist for the later operator session. All embedded Bash
blocks pass `bash -n`. No system install or endpoint was touched. T-1106 remains
open: only a fresh operator on the user-designated host can prove the runbook,
restore procedure and accepted operating envelope.

Added [`t1106-operator-report-template.json`](capacity/t1106-operator-report-template.json)
to retain build/host identity, per-gate evidence, measured p95/restore values,
user-selected limits and the explicit operating-envelope decision. Unset limits
remain `null`; the report excludes secrets and private conversation bodies.
