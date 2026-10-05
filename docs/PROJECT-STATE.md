# PROJECT-STATE

> Slim on purpose. ~30 lines. This is the file an agent reads first to know
> where the project actually is. **Do not regrow it.** When a task closes, write
> at most 3 sentences in § Current focus, replacing the previous top entry, and
> the full reasoning into `decisions-archive.md` under a new dated heading.

## Current focus

**2026-10-04, later — stage 0 code exists; T-006 is the open hole.** Stage 0
specs, scaffold and store all landed. **T-006 is incomplete and says so in
`src/tests/tst_eventlog.cpp`: 21 conformance tests pass, 16 skip, and each skip
names its defect.** The important one: a rebuild is not yet proven byte-identical
for a conversation with more than one event, which is the project's central
claim. §7.1 batch idempotency and atomicity are both broken and 5 of 7 inverses
do not restore prior state. Next task: **finish T-006**, not stage 1.

## Where we are

| | |
|---|---|
| Stage | **0** — protocol, schema, scaffold done; event log incomplete |
| Last commit | T-006 partial, ADR 0005 (CRDT alternatives rejected) |
| Blocking | T-006's skipped conformance cases |
| First gate | rebuild is byte-identical, and §7.1's batch rules hold |

## Decisions in force

- Collapse the wave/wavelet split until private replies exist — ADR 0001
- XMPP for identity/routing, never MUC as the data model, `FederationAdapter`
  boundary from day one — ADR 0002
- CRDT, not OT. **No engine chosen.** Automerge, yrs and Loro all evaluated by
  running probes and all rejected; collabtext stays gated — ADR 0005, and 0004
  for the integration rules
- Qt 6.11 / C++20 / KDE Frameworks 6 / CMake presets, GPLv3
- Anchors are block ids, then CRDT-relative positions. Never character offsets

## Known risks

- **Scope of stage 0 is a real risk.** T-001 through T-004 are four documents and
  they bind everything after them. It is tempting to keep them open and start the
  GUI. Do not — stage 1 will produce a better spec, but only if it has already
  been forced to commit to an operation set.
- **`collabtext` is an unproven bet for the block model.** Deliberately scheduled
  for evaluation at T-304, early, so a late surprise is not stage 4's problem.
- **Sequential agents will drift.** The defence is the ritual in `AGENTS.md` plus
  `TASKLIST.md` status. If an agent finds the ritual inconvenient, that is the
  bug to fix, not the ritual to abandon.
- **T-006's skips are a trap.** 16 skipped conformance tests look like a passing
  suite. They are not. Each skip names its defect; do not widen the list, and do
  not read a green `ctest` as stage 0 being done.
- **ADR 0005 moved a decision earlier than planned.** Whether to adopt a
  documented relocation policy for anchors is now a **stage 3** task, not a
  stage-4 improvisation, precisely because no 2026 CRDT can satisfy R2+R3 as
  originally written.

## Reference corpus

Fetched 2026-10-04 into `reference/` (gitignored, 4.8 MB, 9 Wave whitepapers,
5 XEPs, Matrix C/S API, 2 blog posts). Re-fetch with `./scripts/fetch-reference.sh`.
Digests so far: `docs/reference-notes/wave-model.md`, `why-not-ot.md`. Remaining
digests are task T-007.