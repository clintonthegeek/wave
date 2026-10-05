# Handoff — 2026-10-05, end of stage-1 block/reply/delete/rename work

**Branch `main` is clean and pushed through `6cb5ff1`.** No uncommitted work exists, so
you can start from a fresh clone or this tree and neither will surprise you.

## Where stage 1 stands

Seven of its tasks are done: T-101 through T-107, plus T-111. Open: **T-108**
(participants), T-109 (playback slider), T-110 (read-state semantics), and then the
**stage-1 gate** — run it alone and offline and write up what felt wrong.

All 9/9 ctest targets pass. shell 98, store-source 31, event-log 40, foundation 31, seams
13, mainwindow 6, none skipped. Dev and release both build.

## What you can do in the running application today

```bash
cmake --build --preset dev -j 10
WAVE_ACTOR=clinton@waves.local ./build-dev/bin/wave
```

Post a contribution, click any block to edit it in place, click Reply to answer it,
Delete to tombstone it (Restore replaces Delete on the tombstone), click the title to
rename the wave. All of it goes through the event log; nothing writes state outside it.

## Do this first: read the Traps section

[`../ONBOARDING.md`](../ONBOARDING.md) § Traps is the most valuable page in this repo and
it exists because of the last three tasks. The short version:

**Drive the real application against a real `wave.db` before calling anything done.** Three
defects in a row passed a fully green suite and were caught only by synthesising the real
gesture on the real window and reading back both what came out and what was drawn. In order:

1. **T-106** — the Reply button was *invisible*. `QPushButton` on a visible parent starts
   hidden, `addWidget` does not show it, and `QLabel`'s accident of showing itself when
   text is set had been masking this for every other widget. The button was laid out,
   measured, tooltipped, and answered to correctly by every test that asked for it by name.
   A look-up by identity cannot see a visibility bug.
2. **T-107** — `StoreConversationSource` dropped any thread with no live blocks, which
   deleted an anchor that reply threads still named. Every test passed because
   `ScriptedSource` is handed a view directly and never reduces a thread to nothing —
   including `aDeletedAnchorStillShowsItsReply`, which asserted a state the reader could
   not previously produce at all. A fixture is a statement about what you already believe,
   so it agrees with every assertion made against it. Fixed by narrowing the rule: a thread
   survives if it has a live block **or** if a reply anchors to one of its blocks.
3. **T-111** — `beginRename` removed the title label from the layout and nothing put it
   back, so it painted on top of the participants line while `renderedTitle()` stayed
   correct. Fixed with `QLayout::replaceWidget`, because a swap you cannot undo wrongly is
   better than a put-back you can forget.

The generalisable form, now written down in AGENTS-adjacent prose: **a widget's value can
be right while its geometry is nonsense, and only the first is reachable by asserting on
it.** Offscreen grab with `window.grab().save(<path>)`.

## The harness that found all three

A throwaway `.cpp` that constructs `EventStore`, `LocalStore`, `LocalTransport`,
`StoreConversationSource`, `ConversationWriter` and `MainWindow` directly, then synthesises
the gesture with `QMouseEvent` / `QKeyEvent` and prints what the log came to hold. Two
build details that cost time:

- link with `-Wl,--start-group -lwavecore -lwavestore -lwaveshell -Wl,--end-group`;
  a plain `-l` order drops `applyConversationFilter` and fails at link time.
- `waveshell`'s public header is `src/shell/include/wave/shell/ShellWindow.h`, so the
  include path is that directory *plus* its parent.

Keep it out of the repo. These harnesses are scaffolding, not tests.

## T-108 — participants

The next task, and the one to start. §4.3 and §4.4 already exist in the spec and the
validator already refuses the interesting cases (a non-admin, removing the last owner,
removing somebody who is not a member). What is missing is the writer methods, the pane
affordance and the tests. Two things to get right from the start:

- **Roles are not membership.** `ConversationView` carries participants and the header
  already prints them; adding a role display is new information and should come from the
  read side, not be inferred in the widget.
- **§3.1's last-owner rule is a refusal, not a rejection**, because a rejection discloses
  that the conversation exists. The validator already does this correctly — do not
  "simplify" it into a rejection.

Then T-109 (playback to sequence N via a throwaway projection) and T-110 (read-state
semantics: an edit or a participant change must bump a conversation unread for somebody
else — the storage half landed with T-102, the semantics are what is missing).

## Then the gate

Run it alone and offline and **write up what felt wrong**. That write-up is the deliverable;
the gate is not a test count. Stage 2 is only worth starting once stage 1 is genuinely
convincing.
