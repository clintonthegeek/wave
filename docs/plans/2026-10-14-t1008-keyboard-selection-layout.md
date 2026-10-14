# T-1008 — Keyboard, selection and layout access

**Status:** Complete · **Date:** 2026-10-14
**Governing:** T-1008 and Stage 9 in [ROADMAP](../../ROADMAP.md),
[T-909 gesture behavior](2026-10-13-t909-document-gestures.md), and the
[product-completion gate](2026-10-13-product-completion.md).

## Objective

Make the Stage-9 workflows usable without hover-only controls, preserve a clear
text-selection/copy gesture, and keep document content/actions readable at
narrow and wide window sizes and on scaled displays. Keep conversation blocks
as flat sibling rows and preserve stable thread and anchor identity.

## Inspection path

1. Inspect `ConversationBody` row construction, hover/action visibility, editor
   key handling and text selection; inspect `ConversationPane` scrolling,
   composer, and tab order; inspect `ShellWindow` menus and window layout.
2. Reproduce the current focus order and copy/select gestures in a visible
   application window at narrow and wide sizes. Capture screenshots and record
   OS, Qt platform plugin, display dimensions and scale.
3. Inventory paragraph, reply, insert, delete/restore, checklist, attachment,
   private-reply, composer and account actions. Identify which can currently be
   reached only by hover and give each a keyboard path with a meaningful spoken
   name. Preserve mouse behavior from T-909.
4. Correct layout constraints at the smallest responsible widget/layout seam.
   Do not nest reply widgets into canonical/rendered block content or change
   thread identity. Keep text selection usable and ensure link/checklist controls
   retain their own gestures.
5. Add regressions that drive focus, key events, clipboard selection and window
   resizing through real widgets. Re-run existing click, hover and remote-delete
   tests, then inspect native narrow/wide captures rather than relying on widget
   geometry assertions alone.

## Completion evidence

- A live paragraph is a tab stop with an accessible name and instructions.
  Enter opens its in-place editor. Tab reaches its always-present private-reply
  control, then the paragraph action buttons. The action buttons have explicit
  accessible names and remain ordered Delete/Restore, Reply, Insert below.
- A remote `conversationChanged` rebuild restores keyboard focus to the same
  paragraph by its stable block id. `paragraphActionsAreKeyboardReachableAndRestoreFocusByIdentity`
  exercises focus, Tab, Enter, rerender and identity restoration. The existing
  formatted-text drag-selection/link-activation regression and T-909 plain-text
  click, hover-width and live remote-deletion checks remain green.
- Paragraph actions remain a separate sibling row. Its grid uses three columns
  when all labels fit, two columns at ordinary narrow widths, and one column at
  very narrow widths. The native capture regression asserts the action row stays
  below the full wrapped text at narrow and wide sizes.
- Native XCB evidence used Qt 6.11.2 on Manjaro under Xvfb, with virtual screens
  1800×1200×24 at `QT_SCALE_FACTOR=1` and 2400×1600×24 at `1.5`. The application
  windows were 760×700 and 1440×900 logical pixels. Captures are
  [`narrow`](../images/t1008-narrow.png),
  [`wide`](../images/t1008-wide.png), and the 1.5×
  [`narrow`](../images/t1008-scale15/t1008-narrow.png) /
  [`wide`](../images/t1008-scale15/t1008-wide.png) captures. Their PNG sizes are
  760×700, 1440×900, 1140×1050 and 2160×1350 physical pixels respectively.
  All four were visually inspected. The scale-factor captures test Qt scaling;
  they do not claim measurement on a physical high-DPI monitor.
- Dev and release configure/build passed. The focused shell CTest passed, and
  `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`
  passed 26/26 with loopback networking enabled for integration fixtures. The
  ordinary sandboxed invocation cannot bind those fixtures' local TCP ports.
- Native capture command:
  `WAVE_T1008_CAPTURE_DIR=docs/images QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=1 xvfb-run -a -s '-screen 0 1800x1200x24' build-dev/bin/tst_shell paragraphActionsAreKeyboardReachableAndRestoreFocusByIdentity`
  (the scale-1.5 run used the same command with `QT_SCALE_FACTOR=1.5`, a
  2400×1600 virtual screen, and `docs/images/t1008-scale15`).

This is evidence for named controls, keyboard flow, focus restoration, selection
regression, and inspected layout. It is not a claim of a full accessibility audit.

## Escalation boundary

If a working selection gesture conflicts with click-to-edit or link activation,
keep both concrete prototypes and ask the user to choose during the Stage-9
session. Otherwise follow the existing T-909 and product-completion contracts.
