# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–8 passed; T-911 adopts Stages 9–12 for everyday workflows, a supported pilot, operational federation and user-led decisions. T-1005 is complete: checklist creation and item/label editing use the existing `checklist/v1` schema and revision-checked replacement; stale drafts reopen for review, while replay and unrelated typed content remain intact. Provider-backed two-client evidence, dev/release builds and socket-enabled CTest 25/25 pass; T-1006 is next.


## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) records the consumer contract, and the stage-4 production cutover gates are complete.
