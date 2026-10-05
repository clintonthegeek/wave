# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**Stage 1, held.** ADR 0008 makes the open wave a document; the gate is the script
in `ROADMAP.md`. T-115 is done: the middle pane is a digest of the newest change
each actor may see. **Next: T-116**, Done archives and unread is paint. Plan:
`docs/plans/2026-10-05-stage1-document-surface.md`.

**All 9/9 ctest targets pass.** shell 153, store-source 45, event-log 40, foundation 31,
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
- **A participant list has an order: join order**, from the log's `joined_seq`. It used to be
  hash order, whose seed Qt randomises per process, so the face strip reshuffled every launch.
- **A digest is the newest event the actor may see**, with the per-conversation ceiling bound in
  `StoreConversationSource`. `visible_seq` is per conversation, not per actor.

## Carry forward

- **Drive the real window; the suite will not tell you.** Five defects in a row were found only
  against a real `wave.db`, and one only by *running it twice and diffing* — the face strip came
  back `clinton, sam` and then `sam, clinton`, because the read side iterated a hash map whose
  seed Qt randomises per process. No suite checks that on itself. Traps are in
  [ONBOARDING.md](ONBOARDING.md) § Traps — read that section before touching a layout.
- **A value being right is not the same as it being drawn.** A test asserting a row *knows* the
  actor's colour cannot see a delegate that paints the base text colour. Likewise an unshown
  window puts every child at (0, 0), so measuring before the event loop has run compares zeroes.
  When the claim is about the screen, paint into an image and scan the pixels.
- **Reproduce a defect before reporting it, and check a new test fails without the fix** —
  asserting the mutation *applied* first, because twice a `sed` that matched nothing reported
  itself as a test that could not detect the defect. It also found two pieces of dead code whose
  comments claimed they were load-bearing.
- **`QString()` is null and `QString("")` is empty; Qt binds the first as SQL NULL.** Two
  `TEXT NOT NULL DEFAULT ''` columns dropped their writes for eight tasks, *after* the log had
  accepted the event, so the caller was told it had committed. Use `Bind.h::bindText`.
- **A test that counts widgets by object name is vacuous once one is renamed.** A T-108 test
  counted `participantRemoveButton` children and found zero — also what it finds when the
  affordance is gone. Assert through the widget's own answer.
- `WAVE_ACTOR` supplies the local identity; the program exits without it (T-201 removes it).
- `waveshell` must not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` goes into `LocalStore::isUnreadIn` — what an actor may see is an ACL fact,
  not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own substitution: pass arguments into it, never chain `QString::arg`.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Every assertion needs a diagnosis. Counts measure coverage, not unbuilt features.
