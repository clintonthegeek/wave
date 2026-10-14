# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–9 passed; the user accepted the visible private-reply parent relationship gap for T-1301 and passed T-1009. T-1100–T-1104's local sandbox gates pass, including retained upgrades and safe diagnostics; Dev/Release builds and full CTest pass 27/27. T-1105 has a selected target (25 users, 1,000 conversations × 1,000 events, 1,000 × 10 MiB attachments), but this host lacks the estimated scratch space, the WSS probe cannot model 25 authenticated clients, and latency/restore limits remain undecided; no support envelope is claimed.


## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) records the consumer contract, and the stage-4 production cutover gates are complete.
