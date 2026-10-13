# T-800 — Stage-8 typed extension contracts

**Status:** complete · **Date:** 2026-10-13
**Binding contract:** [spec 0005](../specs/0005-stage8-typed-extensions.md)

## Decision

All five Stage-8 tasks remain selected. Preserve the roadmap's value order:
attachments, search, robots, gadgets, semantic playback. Each has a separate
acceptance demo and a named end-to-end CTest target. Attachments use immutable
content-addressed bytes referenced by typed nodes; search and semantic playback
are rebuildable projections; robots are scoped ordinary actors; and the first
gadget is a declarative checklist with no code execution.

No feature adds a new conversation operation in this contract. Existing insert,
replace and delta operations carry typed body state; search/playback are reads;
robot credentials are local authentication policy. Any task that discovers a
need for another operation or published interface must stop and amend the
binding contract before implementation.

## T-800 completion evidence

- [x] `docs/specs/0005-stage8-typed-extensions.md` binds payloads, authorization,
      replay, inversion, version boundary and gate for T-801–T-805.
- [x] `docs/specs/fixtures/0003-stage8-typed-extensions.json` gives reusable
      positive, negative and boundary vectors for typed payloads, normalization
      and the robot/playback rules.
- [x] `TASKLIST.md`, ROADMAP and spec 0001 point to the same selected order and
      protocol boundary.
- [x] Each feature has a named end-to-end CTest target and explicit acceptance
      cases; the task must add and run that target before it can close. No stage
      gate can be inferred from a library-only unit test.
- [x] `git diff --check` and the changed-document relative-link audit pass.

The planned sequence is T-801 through T-805. T-707 is dormant unless the
project strategy changes; it is not a prerequisite for Stage 8.
