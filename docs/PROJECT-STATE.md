# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**2026-10-05 — T-008 repaired stage-0 foundations before stage 1:** conversation
isolation, transactional cache recovery, persistent submission identity/results,
inversion, reconciliation, cycle checks, position preservation and store linkage.
**7/7 ctest targets pass; event-log 40 and foundation 31 QtTest results pass with
none skipped; dev/release builds pass.** ADR 0006 aligns order ownership and defines
CRDT compatibility gates; collabtext reliability-v2 remains the active preferred
candidate delivering all asks, and **next is T-101**, the three-pane shell.

## Decisions in force

- ADR 0001: one conversation/participant set until private sub-conversations.
- ADR 0002: XMPP routing; no MUC model; federation remains stage 7.
- ADR 0005: CRDT, not OT; test a pinned delivered engine before choosing it.
- ADR 0006: manifest owns order; Document owns content/within-block positions;
  retries retain final results; CRDT deltas need explicit replay/fallback gates.

## Carry forward

- Stage 1 has not started; network ACLs and asynchronous optimism are stage 2 work.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- New delta events need a compatibility reader/export before engine fallback.
- Test counts measure covered scenarios, not unbuilt features; check fixtures,
  specs and implementation together. Every assertion needs a diagnosis.
