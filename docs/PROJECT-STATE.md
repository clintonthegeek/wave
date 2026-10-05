# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**Stage 1, held.** ADR 0008 makes the open wave a document; the gate is the script
in `ROADMAP.md`. T-114 is done: the participant header is a face strip, Add is a
popover, Remove is a chip menu still offered on the last owner. **Next: T-115**, the
digest list. Plan: `docs/plans/2026-10-05-stage1-document-surface.md`.

**All 9/9 ctest targets pass.** shell 139, store-source 35, event-log 40, foundation 31,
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
- **A participant list has an order: join order.** `StoreConversationSource` sorts on
  `joined_seq`, from the log. It used to iterate a `QHash`, whose `qHash` seed Qt randomises per
  process, so the face strip reshuffled every launch. T-115's digest colours need the same.

## Carry forward

- **Run it twice and diff.** T-114's real defect was found by running the harness against one
  `wave.db` twice: the strip came back `clinton, sam` and then `sam, clinton`. No suite performs
  that check on itself. A collection becomes order-bearing the moment a reader uses position to
  address it, and nothing fails when it stops being ordered.
- **Counting widgets by object name is vacuous once one is renamed.** A T-108 test counted
  `participantRemoveButton` children and found zero — which is also what it finds when the
  affordance is gone. Assert through the widget's own answer.
- **Drive the real window; the suite will not tell you.** Four defects in a row were found only
  against a real `wave.db`. Traps are in [ONBOARDING.md](ONBOARDING.md) § Traps — read that
  section before touching a layout.
- `WAVE_ACTOR` supplies the local identity; the program exits without it (T-201 removes it).
- `waveshell` must not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` goes into `LocalStore::isUnreadIn` — what an actor may see is an ACL fact,
  not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own substitution: pass arguments into it, never chain `QString::arg`.
- **Reproduce a defect before reporting it, and check that a new test fails without the
  fix.** A test that passes against the broken code is decoration. T-114's mutation pass found
  three: a dead Escape handler Qt was doing anyway, and two mutations masked by a second code
  path. A `sed` that does not match is also a mutation that proves nothing — assert it applied.
- `ConversationBody` measures rows on a queued pass after a render, and an unshown window puts
  every child at (0, 0). Anything that measures a widget must show it and give the event loop a
  turn first, or it reads a transient.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Every assertion needs a diagnosis. Counts measure coverage, not unbuilt features.
