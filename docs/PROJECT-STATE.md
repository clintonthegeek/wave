# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–9 passed; the user accepted the visible private-reply parent relationship gap for T-1301 and passed T-1009. T-1100–T-1104 gates pass, including retained upgrades and safe diagnostics; Dev/Release builds and full CTest pass 27/27. T-1105's bounded validator cache improved the matched 25-user/1,000-event seed from 60.9 to 9.7 s. The selected WSS test reached 566 conversations and 579,852 events before a non-Applied contribution; the user has declined another full run, so analyze this as substantial but incomplete scale evidence, not a support envelope.


## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) records the consumer contract, and the stage-4 production cutover gates are complete.
