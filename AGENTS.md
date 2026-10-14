# AGENTS.md

> **This file is the contract.** `CLAUDE.md` is a one-line pointer to it. If you
> are an agent, this is what you read. If you change it, change it here.
>
> **State of the world:** see [`docs/PROJECT-STATE.md`](docs/PROJECT-STATE.md).
> Stages 0–9 passed their gates. The server owns the canonical log, and
> the open wave is a document (ADR 0008). A within-block anchor is an identity
> (ADRs 0009–0015); private sub-conversation lifecycle is bound by ADR 0018.
> **Current task: T-1100 (Stage 10), in progress.** Read the [product-completion execution plan](docs/plans/2026-10-13-product-completion.md) and [T-1100 data-contract plan](docs/plans/2026-10-14-t1100-pilot-data-contract.md).
> **Local demo:** [`docs/DEMO.md`](docs/DEMO.md). New here: read
> [`docs/ONBOARDING.md`](docs/ONBOARDING.md).

---

## What this project is

A reconstruction of Google Wave's *experience* — conversation and document
fused into one persistent shared object — built in 2026 on Qt 6, deliberately
**not** on Wave's protocol or its OT engine.

The strategy is fixed and written down in [`wave-impetus.md`](wave-impetus.md).
The load-bearing ideas, in order of importance:

1. **A conversation is a shared, persistent object that people look at and
   modify** — not a sequence of messages delivered to mailboxes.
2. **The event log is canonical.** Replaying it reconstructs visible state.
   Playback, unread tracking and replication all fall out of that one decision.
3. **Build UX-downward, protocol-upward-in-time.** Six of the seven
   indispensable Wave UX properties are achievable before genuine concurrent
   text editing. That gap is the entire project opportunity.
4. **Every hard subsystem replaces an intentionally stupid one behind the same
   interface.** The prototype is never thrown away.

## Read before you work

In this order. Do not skip to the code. Historical handoffs and old appraisal
reports are evidence of what was true at their date; they do not override the
current queue, accepted ADRs or binding specs.

| | |
|---|---|
| 1 | [`docs/PROJECT-STATE.md`](docs/PROJECT-STATE.md) — current stage and next action |
| 2 | [`TASKLIST.md`](TASKLIST.md) — status and objective completion checks |
| 3 | [`ROADMAP.md`](ROADMAP.md) — stage order and gates; it wins if the queue disagrees |
| 4 | [`wave-impetus.md`](wave-impetus.md) — the strategy. Read it once in full |
| 5 | [`docs/ONBOARDING.md`](docs/ONBOARDING.md) — seams and earned traps |
| 6 | The accepted ADR, binding spec, and current plan for the task; see [`docs/adr/`](docs/adr/), [`docs/specs/`](docs/specs/), [`docs/plans/`](docs/plans/) |
| 7 | [`docs/reference-notes/wave-model.md`](docs/reference-notes/wave-model.md) — the distilled source model, when the task concerns conversation structure |

**Source of truth:** `TASKLIST.md` says what is done; `ROADMAP.md` fixes stage
order; accepted ADRs decide the model; specs define exact behavior; plans name
the implementation path and tests. If two disagree, do not quietly pick one.
Locate the later decision, correct the stale document, and record the reason.
Do not treat a historical report, task evidence paragraph or handoff note as a
new instruction to repeat finished work.

## Session ritual

**Starting:**

1. Read `docs/PROJECT-STATE.md` in full. Its short current entry is the index,
   not the archive of lessons.
2. Read `TASKLIST.md` and find the first `[ ]` task you can do.
3. Read the ROADMAP section for that task's stage.
4. Read the governing ADR, spec and current plan. **ADRs are not advisory.**
5. `git log --oneline -10` and `git status`.
6. State the stage, task, intended change and gate in a brief progress update,
   then proceed with already authorized work. Ask only when an unresolved model
   decision or a genuinely irreversible action needs the user's choice. A task
   line marked `[ ]` is not permission to skip its prerequisites or stage gate.

**Finishing:**

1. Mark the task `[~]` while implementing it and `[x]` only after its *Done
   when* evidence passes. Never delete a task. A documentation review does not
   complete the product task it discusses.
2. Update `docs/PROJECT-STATE.md` — at most 3 sentences, replacing the previous
   top entry. **Do not regrow this file.**
3. Append the reasoning to `docs/decisions-archive.md` under a new dated heading.
4. Commit with a message that names the task ID, e.g. `T-006: fix the inversion arithmetic`.
5. Push. Every session ends with a push.

**When a gate cannot pass:** keep the task open, record the exact failing
command or missing decision in the task/plan, and do useful independent work.
Do not report a library-only test as a Wave user-flow gate, or a green ctest
run as proof of a window nobody drove.

## Rules that are not negotiable

**The interfaces are the product.** `WaveTransport`, `Document`,
`FederationAdapter` (T-003), `ConversationSource` (T-101, ADR 0007),
`AttachmentTransfer` (T-801, ADR 0021), and `ConversationSearch` (T-802,
ADR 0022), plus `ConversationRecovery` (T-1001, ADR 0027), are what
let hard subsystems be swapped underneath. If your change requires the
conversation model to know what transport, engine or store it is talking to,
**the boundary is wrong — fix the boundary.** Do not work around it.

**Never mutate state outside the event log.** The log is canonical; snapshots
are a cache over replay. Any code path that writes conversation state without
appending an event is a bug, even if it looks like an optimisation.

**Invertibility is a design constraint, not an implementation detail.** Playback
to any sequence number and undo both depend on it. Any new operation states its
invertibility verdict in the spec before it is implemented.

**Optimistic UI.** Local actions apply and render immediately. Never block the
user on a server round-trip. This was Wave's best property and we keep it.

**Structure is separate from content.** Conversation structure (order, threading,
anchors) lives apart from block content. Do not model replies as nested
`<div class="reply">` in the canonical shape — it may be a *rendering* of
structure, never the structure itself. This is the one place we follow Wave
closely, and it is close to the source.

**Anchors are block ids, then an identity inside the block.** Never integer
character offsets. A shift that keeps that identity stays resolved. Losing it
rehomes the reply onto the block and keeps the thread (ADR 0009). Wave's
private-reply offset-plus-version round trip is not our model.

**Authorisation is the server's job.** The server must never send content
merely because a client promises not to display it. "Private" implemented as a
client-side flag is not an implementation, it is a wish.

**Content addressing for replies.** A reply attaches to a block id, so inserting
text elsewhere never detaches it.

**No HTML blobs, no untyped payloads.** Gadgets and attachments become typed
document nodes. Wave's FAQ explains at length why structured HTML behaves badly
under concurrency; do not re-litigate it.

## Do not do these

- **Do not start with operational transformation, federation, or the OT stack.**
  Read [`docs/reference-notes/why-not-ot.md`](docs/reference-notes/why-not-ot.md)
  before proposing it. This is the single most re-litigated decision here.
- **Do not let a wave be an XMPP MUC**, not even internally. Read
  [`docs/adr/0002-federation-substrate-xmpp.md`](docs/adr/0002-federation-substrate-xmpp.md).
- **Do not fork or link the Apache Wave source.** It is AGPL-3.0 and retired.
  Study it; if you clone it, clone it outside this repo (`~/src/ref/`).
- **Do not commit anything from `reference/`.** It is a gitignored local mirror,
  re-fetchable with `./scripts/fetch-reference.sh`. Only `reference/README.md` is
  tracked.
- **Do not invent new operations** without a spec entry in
  `docs/specs/0001-wave-0.1-protocol.md`. Wave 0.1 has exactly eight; stage 4
  proposes a ninth only through T-406's amendment. A closed, specified set is
  what makes it implementable twice.
- **Do not skip a stage gate** because the next one looks more interesting. The
  ordering is the argument.
- **Do not introduce a wave-level grouping object.** One conversation, one
  participant set, until stage 6 — see ADR 0001.

## When you disagree

If you think a decision in `wave-impetus.md`, `ROADMAP.md` or an ADR is wrong:

1. Do not work around it. That is how the boundaries rot.
2. Write the counterargument in your response, with evidence.
3. If it holds up, it becomes a **new ADR** that supersedes the old one, and the
   old one gets a `Superseded by` line. ADR numbers are never reused or edited
   in place.

Disagreement about *how* to do something is normal and needs no ADR. Disagreement
about *what the system is* always does.

## Build and test

```bash
cmake --preset dev
cmake --build --preset dev -j 10        # always -j 10; serial builds are slow
QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure
```

Current baseline: **25/25 ctest targets pass**. `tst_eventlog` and
`tst_foundation` cover conformance plus isolation, restart and failure recovery;
`tst_provider_service` covers provider mTLS routes, and `tst_provider_federation`
covers the two-provider XMPP control path. `tst_seam_independence` is a CMake script that **fails the
required test suite** if a seam header reaches another seam or a non-allowlisted Qt header — it is
a guard, not a test with a tolerance.

`cmake --preset release` also configures and builds; it is checked, not assumed.

## Code conventions

Established by T-005 and T-003. They go here and nowhere else.

- C++20, Qt 6.11, KDE Frameworks 6, CMake presets `dev` and `release`
- Targets: `wavecore` (aliases `Wave::Core`) holds the seven seams and links
  `Qt6::Core` **only** — no database, no widgets. `wavestore` (`Wave::Store`) holds
  the event log and links `Wave::Core` + `Qt6::Sql` + `ICU::uc` for full Unicode
  search folding (ADR 0023). `waveshell` (`Wave::Shell`)
  holds the window and the three panes, links `Wave::Core` + `Qt6::Widgets`, and
  **must not** link `Wave::Store` — if it needs to, the read boundary is wrong.
  The dependency runs one way only, and the header boundary is guarded by
  `tst_seam_independence`.
- The pinned CollabText Core package is required for app/server and consumer tests.
  `Wave::CollabTextAdapter` implements `Document`; keep the engine out of
  `Wave::Core`, `Wave::Store` and `waveshell`.
- QXmpp Qt 6 is used by the server federation control plane; keep its types out
  of `Wave::Core`, `Wave::Store` and `waveshell`. The pinned upstream 1.16.3 has
  an incoming S2S socket-wiring defect and rejects valid IQ responses from a
  resource when the request targeted that account's bare JID. Build the pinned
  patched dependency with `scripts/build-qxmpp-patched.sh`, then pass
  `-DQXmppQt6_DIR=build-deps/qxmpp/lib/cmake/QXmppQt6` to the configure preset.
  `tst_provider_xmpp::incomingServerAnswersTheStandardStreamOpening` guards the
  listener fix; `tst_provider_federation` exercises bare-account discovery and
  the complete two-provider path.
- `cmake --build --preset dev -j 10` — always pass `-j 10`; serial builds are slow
- GUI tests need `QT_QPA_PLATFORM=offscreen`
- `i18n()` for all user-visible strings; never a bare string literal in UI code
- `QIcon::fromTheme()` for icons
- `KStandardAction` where an action already exists
- Dev builds isolated: `WAVE_DEV_BUILD=ON`, separate config/data dirs, `[Dev]`
  window title
- Value types in `Types.h` are deliberately **not default-constructible** when a
  default would be a lie — `SortKey` has no public constructor because clients must
  never invent an order key, and `Refusal` has none because an authorisation failure
  must not carry detail. When you need "absent", use `std::optional` or the type's
  own null factory. Do not add a public constructor to work around a compile error.
- **An assertion that fails without a reason is a bug in the assertion.** Every
  `QVERIFY` in this repo carries a diagnosis. This was learned the hard way and is
  the single most useful habit here.
- GPLv3

## Layout

```
wave/
├── AGENTS.md              this file — the contract
├── CLAUDE.md              pointer here
├── wave-impetus.md        the strategy. Read it.
├── ROADMAP.md             stages 0–12 and their gates
├── TASKLIST.md            the queue. Status lives here only.
├── reference/             gitignored spec mirror + a tracked annotated index
├── scripts/
│   └── fetch-reference.sh re-fetch reference/
└── docs/
    ├── PROJECT-STATE.md   ~30 lines. Where we are.
    ├── decisions-archive.md  append-only: why a call was made
    ├── adr/               decisions that bind future agents
    ├── reference-notes/   digests of the fetched specs
    ├── specs/             binding specs (T-001, T-002 live here)
    ├── plans/             implementation plans per task or stage
    └── handoff/           session handoff notes
```

## License

GPLv3. Apache-licensed Google Wave material in `reference/` is read-only input and
is never vendored or linked.
