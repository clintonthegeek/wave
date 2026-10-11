# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; T-406 through T-408 are complete, and pre-adoption alpha compatibility is out of scope because there is no install base. T-401 now backs EventStore recovery, cache and playback with the opt-in CollabText adapter behind an engine-neutral `Document`; 16/16 opt-in and 13/13 default-off tests pass, and the release build succeeds. **Current: T-403**, to admit durable text deltas through host authorization, canonical append, relay and cache replay; see the [Stage-4 integration plan](plans/2026-10-10-t406-collabtext-integration.md).

## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) keeps production cutover behind stage-4 compatibility gates.

The last recorded Wave run was 13/13 CTest targets; rerun relevant tests and drive the real window for the current task.
