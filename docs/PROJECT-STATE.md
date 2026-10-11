# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–4 passed; T-403 through T-410 and T-500–T-501 are complete. **Next task: T-502**, persist immutable outgoing batches and their acknowledgement mapping; the actor-scoped accepted-view snapshot in `local.db` remains a cache over verified history. ADR 0016 fixes Stage-5 queue and recovery semantics, and protocol 2 plus the pinned CollabText adapter are required for every app/server build.

## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) keeps production cutover behind stage-4 compatibility gates.
