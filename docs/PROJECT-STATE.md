# PROJECT-STATE

> Slim on purpose. ~30 lines. This is the file an agent reads first to know
> where the project actually is. **Do not regrow it.** When a task closes, write
> at most 3 sentences in § Current focus, replacing the previous top entry, and
> the full reasoning into `decisions-archive.md` under a new dated heading.

## Current focus

**2026-10-04 — repository initialised, no code yet.** Stage 0 has not started:
there is no `src/`, no CMake project, no schema. The next task is **T-001**,
drafting the Wave 0.1 operation set in `docs/specs/0001-wave-0.1-protocol.md`.
T-003 (the `WaveTransport` / `Document` / `FederationAdapter` interfaces) is the
highest-leverage early task, because every later stage's substitution depends on
those boundaries holding.

## Where we are

| | |
|---|---|
| Stage | **0** — protocol and schema. Not started |
| Last commit | repository initialisation, docs only |
| Blocking | nothing |
| First gate | stage 0 gate: the spec is implementable by someone who is not us |

## Decisions in force

- Collapse the wave/wavelet split until private replies exist — ADR 0001
- XMPP for identity/routing, never MUC as the data model, `FederationAdapter`
  boundary from day one — ADR 0002
- CRDT (`~/dev/collabtext`) at stage 4, not OT. Evaluation happens at **T-304**,
  before stage 4 is reached — ADR 0003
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

## Reference corpus

Fetched 2026-10-04 into `reference/` (gitignored, 4.8 MB, 9 Wave whitepapers,
5 XEPs, Matrix C/S API, 2 blog posts). Re-fetch with `./scripts/fetch-reference.sh`.
Digests so far: `docs/reference-notes/wave-model.md`, `why-not-ot.md`. Remaining
digests are task T-007.