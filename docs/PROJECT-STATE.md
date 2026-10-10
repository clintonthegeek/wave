# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md); earned
implementation traps live in [`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning
lives in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; **T-305 is next**. Two real clients showed ephemeral drafts,
then each pause committed one ordinary edit; a fresh client saw only committed
text and a non-member received nothing. The [stage-3 plan](plans/2026-10-10-stage3-live-typing.md)
holds the gate evidence; the [stage-4 plan](plans/2026-10-10-t406-collabtext-integration.md)
defines the next integration path.

## Boundaries that govern the next work

- The server's `EventStore` is the canonical append-only log; client `wave.db`
  is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles
  operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft`; no draft is an event, unread change,
  playback step or stored cursor. The host stamps the authenticated author.
- ADR 0009 keeps reply structure separate from block content: the future
  within-block address is a void identity, not an integer offset.
- T-305 re-tests a pinned engine against Wave's marker, old-log, replacement
  and reader contracts. The [appraisal](reference-notes/reports/2026-10-10-collabtext-appraisal.md)
  is evidence, not acceptance.

The last recorded Wave run was 13/13 ctest targets; rerun relevant tests and
drive the real window for the current task.
