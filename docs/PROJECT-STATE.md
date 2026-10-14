# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md), traps in
[`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–9 passed; the user accepted the visible private-reply parent relationship gap for T-1301 and passed T-1009. T-1100 is complete; T-1101 now has a TLS `serve` path, remote-plaintext refusal, install/service files and a pinned CollabText helper, but its separate-client WSS/restart proof is still open. Real pilot host/domain/audience/retention choices remain mandatory before any real service; stage-10 restore/operator proofs remain for T-1102–T-1106.


## Boundaries that govern the next work

- The server's `EventStore` is canonical; client `wave.db` is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft` and never enter history, unread state, playback or cursors; the host stamps the authenticated author.
- ADR 0009 requires a void identity for within-block replies; the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md) records the consumer contract, and the stage-4 production cutover gates are complete.
