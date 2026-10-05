# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**2026-10-05 — T-102 replaced the empty source with `StoreConversationSource`:**
`main.cpp` opens real `wave.db`/`local.db`, the wave list reads projections, and read
state lives in `local.db` as a monotonic `last_seen_event_seq` per protocol §6.
**9/9 ctest targets pass; store-source 26, shell 30, mainwindow 6, seams 13,
event-log 40 and foundation 31 QtTest results pass with none skipped; dev/release
builds pass.** No block is rendered yet — **next is T-103**.

## Decisions in force

- ADR 0001: one conversation/participant set until private sub-conversations.
- ADR 0002: XMPP routing; no MUC model; federation remains stage 7.
- ADR 0005: CRDT, not OT; test a pinned delivered engine before choosing it.
- ADR 0006: manifest owns order; Document owns content/within-block positions;
  retries retain final results; CRDT deltas need explicit replay/fallback gates.
- ADR 0007: the GUI reads through `ConversationSource`, never through storage;
  `unread` and `markRead` both live behind that interface.

## Carry forward

- `WAVE_ACTOR` supplies the local identity; the program exits without it. T-201
  brings accounts and should remove the environment variable.
- `waveshell` still does not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` is passed into `LocalStore::isUnreadIn` — what an actor may see is
  an ACL fact, not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own placeholder substitution: pass arguments into it, never chain
  `QString::arg`. Chaining renders `[[IT8N_ARGUMENT_MISSING]]`, and no test caught it.
- Model rebuilds emit `selectionInvalidated` *after* `endResetModel`, and the pane
  re-checks membership by conversation id. Both orderings are load-bearing.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Test counts measure covered scenarios, not unbuilt features; check fixtures,
  specs and implementation together. Every assertion needs a diagnosis.
