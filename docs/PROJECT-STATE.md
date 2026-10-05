# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**Stage 1. T-101–T-107 and T-111 are done and pushed** — post, edit in place, reply
anchored to a block id, delete softly, rename. **Next: T-108** participants, then T-109
(playback slider), then T-110 (read-state semantics), then the stage-1 gate: run it alone
and offline and write up what felt wrong.

**All 9/9 ctest targets pass.** shell 98, store-source 31, event-log 40, foundation 31,
seams 13, mainwindow 6 — none skipped. Dev and release both build.

## Decisions in force

- ADR 0001 one conversation/participant set. ADR 0002 XMPP routing, no MUC model.
- ADR 0005/0006 CRDT not OT; manifest owns order; `Document` owns content and within-block
  positions; retries retain final results; deltas need replay gates.
- ADR 0007 the GUI reads through `ConversationSource`, never storage; `unread` and
  `markRead` live behind that interface.

## Carry forward

- **Drive the real window; the suite will not tell you.** Three defects in a row were found
  only against a real `wave.db`. Widget traps and the ones they cost us are collected in
  [ONBOARDING.md](ONBOARDING.md) § Traps — read that section before touching a layout.
- `WAVE_ACTOR` supplies the local identity; the program exits without it (T-201 removes it).
- `waveshell` must not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` goes into `LocalStore::isUnreadIn` — what an actor may see is an ACL fact,
  not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own substitution: pass arguments into it, never chain `QString::arg`.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Every assertion needs a diagnosis. Counts measure coverage, not unbuilt features.
