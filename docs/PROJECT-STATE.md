# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; T-406 remains the Stage 4 gate. There is no userbase or install base to preserve, so pre-adoption alpha package and store compatibility is out of scope; the pinned adoption candidate starts the retained-reader contract.
The installed consumer and independent Python vectors now verify mixed v1/v2 event history and an atomic first-reply event carrying marker update plus reply creation. Host-side projection/pin behavior, producer namespace/counter proof and replacement/deferred outcome fixtures remain before T-406 can close.
T-407/T-408 production gates remain open. See the [T-406 integration plan](plans/2026-10-10-t406-collabtext-integration.md), [candidate report](reference-notes/reports/2026-10-11-collabtext-wave-core-response.md) and [consumer adoption review](plans/2026-10-11-collabtext-consumer-adoption.md); the full suite passed 13/13 and the installed consumer plus Python vectors pass.

## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) keeps production cutover behind stage-4 compatibility gates.

The last recorded Wave run was 13/13 CTest targets; rerun relevant tests and drive the real window for the current task.
