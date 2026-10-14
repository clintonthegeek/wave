# T-1010 — Paragraph edit-session reliability

**Status:** In progress · **Date:** 2026-10-14
**Governing:** user evidence in [T-1009](2026-10-14-t1009-stage9-user-gate.md)
and Stage 9 in [ROADMAP](../../ROADMAP.md).

## Objective

An accepted live edit must not interrupt the author's typing. A paragraph editor
that is rebuilt after a canonical view refresh keeps its text, insertion caret and
keyboard focus. Starting an edit must leave the paragraph intact if the user
types immediately. Save status and paragraph actions stay readable and reachable
on narrow windows, with pointer and keyboard interaction.

## Evidence and diagnosis

The user observed a caret/focus loss whenever autosave propagated and that Enter
opens the whole paragraph selected. `ConversationPane::renderBody` deliberately
rebuilds the body and restores the active edit draft. `ConversationBody::startEditing`
selects all text, then the pane restores its previous text/cursor. Separately,
`renderThreads` queues paragraph-row focus restoration based on the editor's
stable block id; that queued row focus overrides the editor focus restored by
`startEditing`. This accounts for the caret leaving the editor after an accepted
refresh. The repair suppresses that competing row focus while preserving row
focus restoration for non-editor controls.

## Implementation and verification

1. Preserve whether focus belonged to the active editor before `renderThreads`
   deletes it. On restoration, focus the editor and its saved caret; do not queue
   a competing focus request to the paragraph row.
2. Open a new edit with a collapsed caret at a predictable insertion point rather
   than selecting the entire paragraph. Update tests that relied on implicit
   select-all to select their test text explicitly.
3. Size the row with the helper label's wrapped height so the edit status remains
   below the editor at narrow pane widths.
4. Keep the action row revealed while the pointer crosses the small gap below a
   paragraph. Focus indication must make a keyboard-focused paragraph visible.
5. Add Qt regressions for accepted source refresh with a focused editor, preserved
   cursor/text, initial selection, and action-row pointer traversal. Assert settled
   row geometry and inspect [the 1080×1920 capture](../images/t1010/t1010-portrait-edit.png),
   [narrow action capture](../images/t1010/t1010-actions-narrow.png), and
   [narrow edit capture](../images/t1010/t1010-narrow-edit.png). The captures use
   Qt's offscreen plugin; they verify geometry but do not replace the user's
   native pointer/keyboard retest.

Dev build and full loopback-enabled CTest pass (26/26); release configure/build
pass. The user still needs to type through multiple autosaves and use the controls
on the native 1080×1920 display before T-1010 or T-1009 closes.

Do not solve this by changing thread structure, dropping a local draft or
redesigning the conversation canvas. The user explicitly reserved the larger
canvas rethink for later product planning.

## User retest

T-1009 stays open until the user can type through multiple autosaves without
refocusing, an initial character does not replace the entire paragraph, the
status no longer covers the editor, and the paragraph controls remain clickable
when approached by mouse.
