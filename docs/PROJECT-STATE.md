# PROJECT-STATE

> This is the file an agent reads first to know where the project actually is.
> **Do not regrow it.** When a task closes, write at most 3 sentences in
> § Current focus, replacing the previous top entry, and the full reasoning into
> `decisions-archive.md` under a new dated heading.
>
> It runs to ~65 lines rather than the ~30 originally aimed for, because the
> § Known risks are the part a fresh session cannot reconstruct for itself and
> deleting them to hit a line count would be the wrong trade. What must not grow is
> § Current focus.
>
> New here? Read [`ONBOARDING.md`](ONBOARDING.md) first.

## Current focus

**2026-10-04 — stage 0 is complete and green.** Protocol spec, verified SQLite
schema, Qt scaffold, three seams, and the event log with its reducer, replay and
inversion. **40 conformance tests pass, none skipped.** Stage 1 has not started.
The next task is **T-101**, the three-pane shell. A request is outstanding with
the collabtext maintainers (two handoffs in `handoff/`); stage 4's engine is
still undecided.

## Where we are

| | |
|---|---|
| Stage | **0** — complete. Stage 1 not started |
| Last commit | T-006: history verification and inversion conflict detection |
| Blocking | nothing |
| Next gate | stage 1's: a fake Wave that feels uncannily like Wave, alone and offline |

## Decisions in force

- Collapse the wave/wavelet split until private replies exist — ADR 0001
- XMPP for identity and routing; never MUC as the data model; `FederationAdapter`
  from day one — ADR 0002
- CRDT, not OT. **No engine chosen** — ADR 0005, with ADR 0004's integration rules
  (own your position encoding, never call `collect_garbage`, assume decoders are
  not validators) retained
- Qt 6.11 / C++20 / KDE Frameworks 6 / CMake presets, GPLv3
- Anchors are block ids, then CRDT-relative positions. Never character offsets

## Known risks

- **A green `ctest` is not stage 0 being done.** That was true while 16 conformance
  tests skipped, and the skips are now gone. Keep treating the *count* as the
  claim, not the colour: 40 passing cases is the evidence, and the protocol's §11
  checklist is what they correspond to.
- **A test harness bug looks exactly like a product bug.** The worst instance: a
  fixed `QSqlDatabase` connection name meant each test read the previous test's
  file. Two empty dumps and a phantom failure that would have had an agent rewrite
  correct store code. Check the fixture before changing the code.
- **An assertion that fails without a reason is a bug in the assertion.** Nineteen
  identical unexplained failures turned out to be nine distinct defects. Every
  `QVERIFY` here carries a diagnosis; keep it that way.
- **Half the defects found in stage 0 were in the spec, not the code** — the
  `batch_id` definition, `expected_revision` on an inverse, `wouldCycle`, the
  cycle refused-vs-rejected disagreement. The specs are binding but they were
  written before anything ran. Treat a spec/code disagreement as *most likely a
  spec bug* until proven otherwise.
- **Sequential agents will drift.** The defence is the ritual in `AGENTS.md` plus
  `TASKLIST.md` status. If an agent finds the ritual inconvenient, that is the bug
  to fix, not the ritual to abandon.

## Reference corpus

Fetched 2026-10-04 into `reference/` (gitignored, 4.8 MB, 9 Wave whitepapers,
5 XEPs, Matrix C/S API, 2 blog posts). Re-fetch with `./scripts/fetch-reference.sh`.
Digests: `reference-notes/wave-model.md`, `why-not-ot.md`,
`conversation-and-federation.md`, `sync-and-xmpp.md`. CRDT evaluation reports in
`reference-notes/reports/`. Remaining digest work: XEP-0334 (SMACKs), tracked as
part of the stage-7 plan.