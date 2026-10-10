# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md); earned
implementation traps live in [`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning
lives in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–2 passed; stage 3 is open and **T-303 is next**. T-302 relays ephemeral
drafts, but the shell does not yet publish or paint them; T-304 adds pause/blur
commit, then the two-client stage-3 gate runs. The
[stage-3 plan](plans/2026-10-10-stage3-live-typing.md) is the next-task guide.

## Boundaries that govern the next work

- The server's `EventStore` is the canonical append-only log; client `wave.db`
  is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles
  operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft`; no draft is an event, unread change,
  playback step or stored cursor. The host stamps the authenticated author.
- ADR 0009 keeps reply structure separate from block content: the future
  within-block address is a void identity, not an integer offset.
- Stage 4 follows the stage-3 gate. [T-406's plan](plans/2026-10-10-t406-collabtext-integration.md)
  and [appraisal](reference-notes/reports/2026-10-10-collabtext-appraisal.md)
  set the integration gates; no engine has been accepted.

The last recorded Wave run was 13/13 ctest targets; rerun relevant tests and
drive the real window for the current task.
