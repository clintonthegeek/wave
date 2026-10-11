# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; T-406 is the Stage 4 gate. Upstream answered Wave's adoption questions in candidate `ffe9875ee35a525f422eff3c1aaee2841f55d962`; Wave's installed marker and stable legacy-projection probes pass against it, while protocol, production projection and fallback gates remain open.
See the [response probe](reference-notes/reports/2026-10-11-collabtext-wave-core-response.md), [answered handoff](handoff/collabtext-integration-feedback.md), [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md), and [two-client dogfood report](reference-notes/reports/2026-10-11-dogfood.md).
T-906 added client conversation creation and T-907 reports local authority and WebSocket connection state; the last full suite passed 13/13 CTest targets.

## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) keeps production cutover behind stage-4 compatibility gates.

The last recorded Wave run was 13/13 CTest targets; rerun relevant tests and drive the real window for the current task.
