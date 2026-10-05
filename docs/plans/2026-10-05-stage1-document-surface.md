# Stage 1 document surface

**Date:** 2026-10-05. **Binds:** ADR 0008. **Status:** in force.

The how for T-112 through T-117. The operation set, the log, the four seams, and the CRDT gate do not change. Read ADR 0008 before this. Read `docs/ONBOARDING.md` § Traps before touching a layout.

## Gate

Alone, offline, one window:

1. New wave.
2. Three paragraphs in the flow, the second inserted between the first and the third.
3. A reply under the middle paragraph, indented, collapsible, still there after the anchor is soft-deleted.
4. The first paragraph edited in place.
5. A participant added from the face strip. Removing the last owner is offered and refused.
6. Done. The wave leaves the Inbox and stays in All. Unread on the digest clears.
7. Scrub to an earlier sequence. The same document shows the earlier text. Editing is unavailable until the head.

Until that script passes, stage 2 does not start.

## What a later task must not redo

- Do not nest reply widgets inside the anchor's widget. Flat siblings, depth as a number. T-103's tree walk stays meaningful.
- Do not assemble operations in a widget. The pane calls `ConversationWriter`.
- Do not put `SortKey`, SQL, or store types in the shell.
- Do not mark read on open. Do not treat "dropped out of this filter" as "the wave is gone." `stillExists` stays.
- `i18n()` does its own substitution. Pass arguments in. Never chain `QString::arg`.
- A widget constructed with a visible parent starts hidden. `addWidget` does not show it.
- Measure wrapped text after the event loop has run, at the width the layout granted.
- An assertion without a diagnosis is a bug. A new test must fail against the code it claims to fix.

## T-112 — Writer: create, and insert at an intent

`ConversationWriter` only appends and anchors today. The document surface needs two calls.

- `createConversation(host, title) → optional<ConversationId>`. The id is 32 lowercase hex, `@`, then `host.domain` (§1.1). Payload is §4.1 with `anchor` null. The actor becomes owner inside the host, not by a second operation the writer invents. Empty title is legal. A null host or a null actor refuses locally, the same way the other methods do.
- `insertInThread(conversation, thread, intent, body) → optional<BlockId>`. Sets `parent_thread_id` and `position` (§4.5.2). Does not set `anchor_block_id`. `InsertIntent::end()` is legal here; `appendToRoot` keeps sending **no** intent, for the staleness reason already written on that method. `appendReply` stays the way a new thread is born.
- The id is generated before submit, so an optimistic row can carry the id the log will hold. `Refused` returns empty. `InFlight` returns the id.

Done when a store-source test creates a wave through the writer and reads it back, and a second test inserts after the first of two seeded blocks and reads the new body in the middle. A missing neighbour is a refusal, not a crash.

## T-113 — Document surface

Replace the chat skin in `ConversationPane` / `ConversationBody`. `ConversationComposer` leaves the open page.

Rendering:

- Root paragraphs in manifest order. The author gutter shows when the author changes or a reply thread intervenes; otherwise the gutter is the same width and empty. Gutter color comes from the shell color of the address (T-115 owns the one function; T-113 may call a local helper that T-115 then shares).
- A reply thread renders after its anchor, indented one step further than the anchor, still as sibling rows. A thread header line shows the reply count and toggles collapsed. Collapse state is view-local and dies with the widget. Default is expanded.
- Tombstones stay in the flow, struck through, not editable. Their thread still renders.
- Hover (and keyboard focus) reveals three controls, hidden otherwise: Reply, Insert below, and Delete or Restore. They are real buttons the tests can click after revealing the row, not coordinate guesses. Tooltips say what the operation does in product language. The §-numbers stay in comments.

Gestures:

- Click a live paragraph: edit in place. Enter commits `replaceBody` with the revision the pane was shown. Escape abandons. One editor at a time.
- Reply: editor in that paragraph's thread, committed with `appendReply`. No position argument on that call.
- Insert below: editor committed with `insertInThread(root, after(this), body)`.
- The quiet line at the end of the root thread commits with `appendToRoot`.
- Optimistic insert still renders before the host answers and withdraws on refusal. The refusal text stays in the pane, not invented by the row.

Re-render:

- A `conversationChanged` that is the answer to the editor currently open closes that editor.
- A change to some other block must not throw away a different open editor's text. Today's `setConversation` cancels every editor first. Narrow that.
- Full rebuild of untouched rows is acceptable in T-113. T-117 is what makes it unacceptable, and T-113 should not paint itself into a corner: rows stay keyed by block id.

Tests that look up `blockReplyButton` / `blockDeleteButton` as always-visible controls move with the hover rule. The structural test that walks the widget tree and proves replies are not children stays, and it must still pass.

Done when the gate's steps 2–4 are true against a real `wave.db` through the real window, and the suite is green. Offscreen is not enough on its own. Drive the window.

## T-114 — Face strip

`ParticipantBar` stops being a column of address rows with a Remove on each and a permanent add field.

- One horizontal row of chips. Label is the local part. Tooltip is the full address. Color is the same function as the gutter.
- Add opens a small editor, submits `addParticipant`, and reports a refusal in the pane.
- A chip's menu offers Remove only for addresses in the capability list the window passed in. The last owner is still offered. The host refuses. The pane reports it.
- The bar still takes `QStringList`s. No roles.

Done when an address added from the real window is `conversation.add_participant` in the log, and a Remove of the last owner is a reported refusal with the participant still present.

## T-115 — Digest

`ConversationSummary` gains the latest change the actor may see: an excerpt and the actor who caused it. Computed in `StoreConversationSource`, not in the list model. A rename, a membership change, and a body change each produce a digest. Empty title stays empty. The model does not invent "Untitled."

The middle pane gets a delegate. `uniformItemSizes` is turned off. A row shows color chips for participants, the title (bold when unread), one line of digest in the author's color, and the unread flag as weight rather than as a second column. Search still narrows the rows the source already returned. It does not become T-802.

Done when an edit of an old paragraph changes the digest line and, for a second actor who has not caught up, paints it unread. The list is not a column of bare titles.

## T-116 — Done, archive, unread paint

Replaces T-110.

`local.db` `read_state` gains `archived INTEGER NOT NULL DEFAULT 0`. `LocalStore::open` currently stamps `PRAGMA user_version = 1` on every open and comments that read state needs no migration. That comment becomes false here. Bump the version, add the column for an existing file, and do not recreate the table out from under a device that already has cursors.

- `ConversationSource::markDone(id)` sets archived and advances `last_seen_seq` to the visible high-water mark. Monotonicity of the cursor is unchanged.
- `markRead` remains on the interface for tests and for a later "I have seen this" that is not archive. The shell does not call it on open.
- Inbox filter: participating and not archived. Unread is independent. `CreatedByMe` stays defined and hidden until the summary can answer it.
- The open wave's header grows Done. After Done the wave is gone from Inbox, present in All, and its digest is not unread.
- Opening from Inbox leaves the row in place. `stillExists` is not the mechanism that saves it anymore, and it still handles a real removal.

The existing test `anEditAfterReadingMakesItUnreadAgain` stays true of the cursor. Add: open does not archive and does not advance the cursor; Done does both; a later edit by someone else sets unread again on an archived wave without putting it back in the inbox.

Done when that is true for two actors against one log, and the real window's Done button is what did it.

## T-117 — Playback through the source

Replaces T-109.

`ConversationSource::conversation(id, upTo)` returns the view folded from events the actor may see with `seq <= upTo`. Absent means the same thing `conversation(id)` already means: not visible. Implementing it by handing the shell a store pointer is the bug ADR 0007 exists to prevent. The cut happens in `wavestore`.

The open wave's header has play, pause, and a scrubber from 0 to the head. The same `ConversationBody` renders the result. Off the head, editors and the face strip's writes are disabled. Returning to the head re-enables them. Play walks the sequence on a timer and stops at the head. Nothing about playback is written to the log.

Done when scrubbing to the sequence before an edit shows the previous body, scrubbing back to the head shows the edited body, and a write attempted off the head does not appear in the log.

## After T-117

Run the gate script by hand. Write what felt wrong into the decisions archive. Then the stage-1 gate can pass. Not before.
