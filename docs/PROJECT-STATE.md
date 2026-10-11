# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; T-305 retained collabtext candidate `0d21670896d02dda3dc44d18d37f9657935333ed` after an installed consumer probe.
**T-406 remains the Stage 4 gate**: settle operation, marker, reader and undo contracts before implementation; see the [probe report](reference-notes/reports/2026-10-11-collabtext-consumer-probe.md), [maintainer handoff](handoff/collabtext-integration-feedback.md), [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md), and the [two-client dogfood report](reference-notes/reports/2026-10-11-dogfood.md).
T-906 added client conversation creation and T-907 now reports local authority and WebSocket connection state while retaining cache diagnostics; the full 13/13 CTest suite passes.

## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) keeps production cutover behind stage-4 compatibility gates.

The last recorded Wave run was 13/13 CTest targets; rerun relevant tests and drive the real window for the current task.
