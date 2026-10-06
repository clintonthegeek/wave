# AGENTS.md

> **This file is the contract.** `CLAUDE.md` is a one-line pointer to it. If you
> are an agent, this is what you read. If you change it, change it here.
>
> **State of the world:** see [`docs/PROJECT-STATE.md`](docs/PROJECT-STATE.md).
> Stages 0, 1 and 2 passed their gates. The server owns the canonical log, and
> the open wave is a document (ADR 0008). A within-block anchor is an identity
> (ADR 0009). **Next task: T-302.** New here: read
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

In this order. Do not skip to the code.

| | |
|---|---|
| 1 | [`wave-impetus.md`](wave-impetus.md) — the strategy. 486 lines, worth it |
| 2 | [`ROADMAP.md`](ROADMAP.md) — eight stages and their gates |
| 3 | [`TASKLIST.md`](TASKLIST.md) — your queue |
| 4 | [`docs/PROJECT-STATE.md`](docs/PROJECT-STATE.md) — where we actually are |
| 5 | The ADR for the area you are touching, in [`docs/adr/`](docs/adr/) |
| 6 | [`docs/reference-notes/wave-model.md`](docs/reference-notes/wave-model.md) — the distilled model |

## Session ritual

**Starting:**

1. Read `docs/PROJECT-STATE.md` in full. It is under 30 lines on purpose.
2. Read `TASKLIST.md` and find the first `[ ]` task you can do.
3. Read the ROADMAP section for that task's stage.
4. Read the ADR that governs it. **ADRs are not advisory.**
5. `git log --oneline -10` and `git status`.
6. State the situation back and confirm before writing code: "Per PROJECT-STATE we
   are at stage N; the next open task is T-X; here is what I plan to do. Confirm
   or redirect?"

**Finishing:**

1. Update `TASKLIST.md`: `[ ]` → `[~]` → `[x]`. Never delete a task.
2. Update `docs/PROJECT-STATE.md` — at most 3 sentences, replacing the previous
   top entry. **Do not regrow this file.**
3. Append the reasoning to `docs/decisions-archive.md` under a new dated heading.
4. Commit with a message that names the task ID, e.g. `T-006: fix the inversion arithmetic`.
5. Push. Every session ends with a push.

## Rules that are not negotiable

**The interfaces are the product.** `WaveTransport`, `Document`,
`FederationAdapter` (T-003) and `ConversationSource` (T-101, ADR 0007) are what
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
  `docs/specs/0001-wave-0.1-protocol.md`. The operation set is 6–8 and closed;
  that is what makes it implementable twice.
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

Baseline: **13/13 ctest targets pass**; `tst_eventlog` and
`tst_foundation` cover conformance plus isolation, restart and failure recovery. `tst_seam_independence` is a CMake script that **fails the
required test suite** if a seam header reaches another seam or a non-allowlisted Qt header — it is
a guard, not a test with a tolerance.

`cmake --preset release` also configures and builds; it is checked, not assumed.

## Code conventions

Established by T-005 and T-003. They go here and nowhere else.

- C++20, Qt 6.11, KDE Frameworks 6, CMake presets `dev` and `release`
- Targets: `wavecore` (aliases `Wave::Core`) holds the four seams and links
  `Qt6::Core` **only** — no database, no widgets. `wavestore` (`Wave::Store`) holds
  the event log and links `Wave::Core` + `Qt6::Sql`. `waveshell` (`Wave::Shell`)
  holds the window and the three panes, links `Wave::Core` + `Qt6::Widgets`, and
  **must not** link `Wave::Store` — if it needs to, the read boundary is wrong.
  The dependency runs one way only, and the header boundary is guarded by
  `tst_seam_independence`.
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
├── ROADMAP.md             stages 0–8 and their gates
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