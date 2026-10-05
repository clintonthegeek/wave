# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**Stage 1, held.** ADR 0008 makes the open wave a document; the gate is the script
in `ROADMAP.md`. T-112 is done: the writer can create a wave and insert a paragraph
between two others. **Next: T-113**, the document surface itself. Plan:
`docs/plans/2026-10-05-stage1-document-surface.md`.

**All 9/9 ctest targets pass.** shell 119, store-source 34, event-log 40, foundation 31,
seams 13, mainwindow 6 — none skipped. Dev and release both build.

## Decisions in force

- ADR 0001 one conversation/participant set. ADR 0002 XMPP routing, no MUC model.
- ADR 0005/0006 CRDT not OT; manifest owns order; `Document` owns content and within-block
  positions; retries retain final results; deltas need replay gates.
- ADR 0007 the GUI reads through `ConversationSource`, never storage; `unread` and
  `markRead` live behind that interface.
- ADR 0008 the open wave is a document. Inbox is archive. Playback is a source read.
- **`participants` is membership, not roles.** `ParticipantBar` is handed addresses and a
  client-side capability list, never a role. So it offers Remove on the last owner on purpose,
  §3.1 refuses, and the pane reports it — a widget that knows who is an owner would start
  deciding what to offer, and that is a client's opinion about authorisation.

## Carry forward

- **Drive the real window; the suite will not tell you.** Three defects in a row were found
  only against a real `wave.db`. Widget traps and the ones they cost us are collected in
  [ONBOARDING.md](ONBOARDING.md) § Traps — read that section before touching a layout.
- `WAVE_ACTOR` supplies the local identity; the program exits without it (T-201 removes it).
- `waveshell` must not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` goes into `LocalStore::isUnreadIn` — what an actor may see is an ACL fact,
  not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own substitution: pass arguments into it, never chain `QString::arg`.
- **Reproduce a defect before reporting it, and check that a new test fails without the
  fix.** Stash the change and run the suite: a test that passes against the broken code is
  decoration. One false alarm here — a "clipped tombstone" that was the queued layout pass
  not having run yet — nearly became a committed "fix" for a non-bug.
- `ConversationBody` measures rows on a queued pass after a render. Anything that measures a
  widget must give the event loop a turn first, or it reads a transient.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Every assertion needs a diagnosis. Counts measure coverage, not unbuilt features.
