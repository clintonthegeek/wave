# T-1000 — formatted paragraph activation

**Status:** complete · **Task:** T-1000 · **Governing:** T-909 event routing,
T-409 typed formatting and protocol §4.9. No model/protocol changes planned.

## Reproduced defect and repair

The shell regression used an actual shown `MainWindow` with a formatted
`QTextBrowser`; the test failed before the fix because clicking did not enter
edit mode. Pointer events arrive on `QTextBrowser::viewport()`, which did not
have the event filter installed. The browser also carried `blockId`, so the old
ancestor search stopped before the `blockRow` and could not resolve activation.
Both paths are fixed: the viewport receives the filter, and row resolution walks
to the actual row. Click handling now records text presses, lets Qt perform
normal selection, activates only on a short release, and leaves link clicks out
of editing. No link navigation behavior or protocol semantics changed.

## Steps

1. Inspect `ConversationBody::buildRow`, `eventFilter`, `ConversationPane` edit
   connection and T-909's fixed plain-text mouse-gesture test. Check current
   build dependencies and any existing dirty user state; use a fresh temporary
   data directory for a real host/client test.
2. Add a focused shown-widget test for both a plain `QLabel` block and a
   formatted `QTextBrowser` block. The shell test verifies activation, text
   selection, link-click exclusion, Escape, and no write while opening/canceling.
3. Add the provider integration case to `tst_optimistic`: Alice appends a block
   and creates a format mutation from her cached CollabText document, submits it
   through the authenticated `ConversationWriter`, and waits for accepted runs
   in Alice/Bob/Carol's projections before clicking the real rendered browser.
   The pre-fix shell regression fails with `editingBlock()` absent. Fix the
   viewport filter and resolve the enclosing `blockRow` without taking child
   button or link behavior.
4. Ensure the text interaction contract is deliberate. Current links are
   rendered inert (`setOpenLinks(false)`, `setOpenExternalLinks(false)`) and
   the registered formatting plan says link activation must be explicit. This
   task only fixes paragraph activation; do not introduce implicit navigation
   or ambiguous click semantics. Test link click and selection independently.
5. Add the real gesture regression beside `clickingABlockOpensAnEditorOnIt` in
   `src/tests/tst_shell.cpp`. Confirm editor text preserves the visual plain
   content and formatting nodes are not rewritten merely by opening/canceling.
   If the established writer path cannot edit a formatted run without losing its
   marks, report that separately for T-1002; do not broaden this task.
6. Run focused shell tests. Show a native window/virtual display if available;
   inspect a capture of the formatted row, editor, link and action placement.
   Then run the shared required dev suite/build/release checks in the execution
   plan. Existing tests are additive evidence and may now exceed 25 targets.
7. Record the reproduced failure, exact gestures, inspected native capture and
   test/build output.

## Acceptance

- A click on actual formatted text opens the same in-place editor as plain text.
- Buttons and link interaction are not consumed by paragraph activation; text
  can be selected/copied under the documented gesture.
- Open/cancel preserves canonical typed runs and accepted event history.
- Real gesture regression passes; no unsupported link action or format mutation
  was introduced. Native capture inspected, required checks pass, task evidence
  is committed and pushed.

If selection and editing cannot both be reached with an unambiguous gesture,
prepare two working options and request the user's UX choice per the shared plan.

## Completion evidence — 2026-10-13

- Before the fix, `QT_QPA_PLATFORM=offscreen ./build-dev/bin/tst_shell
  clickingAFormattedBlockOpensAnEditorOnIt` failed at the assertion that the
  click opened the editor.
- After the fix: shell suite 188 passed, 0 failed; actual authenticated
  two-provider/three-client `demoTextClicksHoverAndRemoteReplyDeletion` passed
  with Alice's append and format mutation accepted and visible to all three
  clients before click; native XCB and offscreen click/selection/link regressions
  passed. Native 1100x700 image is `docs/images/formatted-paragraph-edit.png`.
- Full required `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev
  --output-on-failure` passed 25/25 in 95.17 seconds. The test processes used
  the temporary `/tmp/wave-test-port.so` shim with
  `WAVE_TEST_S2S_PORT=45269` because the user's independent demo already held
  `::1:5269`; no running user service was stopped or changed. Loopback tests ran
  through the normal approval path.
- Full dev and release builds pass; `git diff --check` passes. The normal ccache
  location was read-only, so builds used `/tmp/wave-t1000-ccache`.
- The shell gesture fixture checks that opening and canceling submits no event
  and leaves typed runs intact. The authenticated integration case establishes
  that the rendered run originated in a host-accepted format event.
