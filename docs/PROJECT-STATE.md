# PROJECT-STATE

Read this first. Task status lives in [`../TASKLIST.md`](../TASKLIST.md); earned
implementation traps live in [`ONBOARDING.md`](ONBOARDING.md#traps), and reasoning
lives in [`decisions-archive.md`](decisions-archive.md).

## Current focus

Stages 0–3 passed; T-305 retained collabtext candidate
`0d21670896d02dda3dc44d18d37f9657935333ed` after an installed Wave consumer
probe. **T-406 is in progress**: settle operation, marker, reader and undo contracts
before stage-4 production code; the [probe report](reference-notes/reports/2026-10-11-collabtext-consumer-probe.md)
records the evidence and remaining gates. An opt-in Wave-linked EventStore
fixture verifies legacy IDs and hashes across reopen, then proves deterministic
event-ID-derived translation. A [maintainer handoff](handoff/collabtext-integration-feedback.md)
records the remaining engine capability questions.

## Boundaries that govern the next work

- The server's `EventStore` is the canonical append-only log; client `wave.db`
  is a cache, `local.db` is per-device state, and `server.db` holds credentials.
- `ConversationSource` is the GUI read seam; `ConversationWriter` assembles
  operations; `WaveTransport` carries them. `waveshell` never links `Wave::Store`.
- Drafts use `publishDraft`/`withdrawDraft`; no draft is an event, unread change,
  playback step or stored cursor. The host stamps the authenticated author.
- ADR 0009 keeps reply structure separate from block content: the future
  within-block address is a void identity, not an integer offset.
- The [consumer probe](reference-notes/reports/2026-10-11-collabtext-consumer-probe.md)
  covers installed Core replay, Unicode positions and strict attachment loss;
  the [adoption review](plans/2026-10-11-collabtext-consumer-adoption.md)
  keeps production cutover behind stage-4 compatibility gates.

The last recorded Wave run was 13/13 ctest targets; rerun relevant tests and
drive the real window for the current task.
