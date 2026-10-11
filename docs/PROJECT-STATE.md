# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; T-406 through T-408 and T-404 are complete. ADR 0014 removes pre-adoption alpha migration and mixed-client fallback obligations because there is no install base. **Current Stage-4 implementation: T-403** has durable producer claims, host replacement conversion, exact-byte replay and a local editor update path; its two-window protocol-v2 gate remains, while T-404's atomic first-reply path, local undo restart, and playback cuts pass all 16 CTest targets and the release preset builds; details are in the [T-403](plans/2026-10-11-t403-durable-text-delta-admission.md) and [T-404](plans/2026-10-11-t404-inline-reply-markers.md) plans.

## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) keeps production cutover behind stage-4 compatibility gates.
