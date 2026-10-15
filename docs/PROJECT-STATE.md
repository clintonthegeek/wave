# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–9 passed; the user accepted the visible private-reply parent relationship gap for T-1301 and passed T-1009. T-1100–T-1105 measurement work is complete by user acceptance: the bounded validator cache improved matched seed time 60.9→9.7 s, while the selected WSS workload stopped at 566 conversations/579,852 events on a non-Applied contribution. The user considers that evidence sufficient for continued v1 development and declined a full rerun; it is not a support envelope. T-1106's installed-service procedure, pass/stop checklist and report template are prepared and syntax-checked. Its real fresh-operator deployment, restore, and envelope-acceptance gate awaits the user's scheduled shakedown and host/operator details.


## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) records the consumer contract, and the stage-4 production cutover gates are complete.
