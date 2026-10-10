# Stage 3: live typing through the existing seams

**Status:** stage-3 gate passed 2026-10-10. **Gate:** two real clients can watch
one another edit a shared paragraph, and a pause or blur leaves one durable edit.
This plan implements [ROADMAP stage 3](../../ROADMAP.md#stage-3--the-illusion-of-live-typing)
under [protocol §9.4](../specs/0001-wave-0.1-protocol.md#94-draft-preview),
[ADR 0007](../adr/0007-gui-reads-through-a-conversation-source.md) and
[ADR 0009](../adr/0009-anchor-identity-detaches-onto-the-block.md).
`TASKLIST.md` owns status. No CRDT or new operation belongs in this stage.

## Starting facts before T-303 (historical)

- T-302 already added `WaveTransport::publishDraft` / `withdrawDraft` and the
  `draftPreviewed` / `draftWithdrawn` signals. The host authenticates the author,
  enforces read ACLs, throttles within 100 ms and withdraws on session exit.
  Read `src/core/include/wave/WaveTransport.h`, the wire implementation and
  `src/tests/tst_socket.cpp` before changing the transport.
- At plan creation, the shell called none of those methods or signals. Its
  `QPlainTextEdit` is made in `ConversationBody::startEditing`; `ConversationPane`
  knows the conversation, base revision, writer and head/playback state.
  `ConversationPane::commitEdit` is the current Enter path.
- `ConversationWriter` owns the transport and submits `ReplaceBody`; the shell
  links Core and Widgets, never Store or wire. Add a small transport-neutral
  draft interface at this boundary if needed. Do not inject a WebSocket class
  into a widget or make `ConversationSource` mutable.
- `ConversationPane::renderBody` rebuilt rows and restored an open editor's
  text, but lost its caret then. T-303 added caret restoration before live
  preview and pause commits increased refreshes.

## T-303: publish and paint provisional edits

1. On a local block editor's text or caret change, send its conversation id,
   block id, base revision, full current text and caret through the neutral
   boundary. Call the transport on each meaningful change:
   `WebSocketTransport` already coalesces subsequent states in its 100 ms
   window. Do not add a second UI timer to the same draft burst. Keep the UI
   responsive if the link is unavailable.
   Do not publish restoration of an unchanged editor as a new user edit.
2. Withdraw promptly when the editor closes, commits, cancels, switches block
   or conversation, enters playback, or loses its right to edit. A final unsent
   state must not arrive after withdraw. A normal network disconnect invokes
   the host's withdrawal too; clear received previews locally on disconnect.
3. The receiving side keeps an **ephemeral presentation map** keyed by
   `(conversation, block, author)`. Update it from the transport signals, never
   from the event reducer. Show the committed paragraph and a visibly
   provisional editor name, text and caret near that paragraph; simultaneous
   editors of one block get separate presentations. A draft does not replace
   canonical `BlockSummary::body` and cannot affect unread, playback, activity,
   history hash or a local edit in progress.
4. Paint only previews for the visible conversation at the live head, for an
   existing readable live block with the matching base revision. Drop a preview
   on withdraw, a committed revision advance, block deletion, conversation
   switch, playback, disconnect or loss of access. Unknown block previews may
   be ignored: §9.4 intentionally does not require the host to know the block.
   Clamp any out-of-range caret to displayed text. The wire `cursor` is a
   display offset, **never** an ADR 0009 anchor or stored position. Define its
   Qt string unit consistently on both ends and document it by the API.

**Done when:** a focused widget test sends real preview/withdraw signals and
checks the painted text, name, caret and cleanup; a socket test preserves the
authenticated author and relay behavior; a real two-window run shows typing
before any edit event exists. Capture and inspect the actual window. A test
that checks only a map, object name or signal count is insufficient.

## T-304: turn a pause into one normal edit

1. Keep `ReplaceBody` as the sole durable body operation for this stage. Pick
   and document a short idle interval (about 750 ms is a starting point);
   restart it on text changes. A pause or editor blur submits the latest body
   once against the revision it was based on. Enter keeps its existing explicit
   commit behavior. Escape discards only text that has **not** already been
   accepted; it cannot undo an autosaved event. Explain that distinction in
   the editor behavior, and update the existing `editCancelled` comment.
2. Preserve focus, caret and unsubmitted keystrokes while a pause submission
   waits for the host. Limit a block to one in-flight `ReplaceBody`; coalesce
   further typing into the next submission against the acknowledged revision.
   If content has not changed since the last accepted body, send nothing.
   Withdraw the preview when a submission supersedes it, then resume preview
   if the user keeps typing. Do not turn a document refresh into a second edit.
3. On stale revision, keep the person's text available and identify the
   conflict using the existing T-205 path; never silently overwrite the host
   body or spin on the old revision. On disconnection, keep the local text and
   report that it has not been saved. A synchronous `LocalTransport` answer and
   asynchronous socket answer must lead to the same visible result.
4. Give the final accepted body the ordinary event sequence, revision, replay,
   undo and unread semantics. The provisional states still have none of those.

**Done when:** focused tests cover pause burst, blur, explicit Enter, Escape
before/after autosave, further typing during an in-flight write, stale revision,
disconnect and a refresh that preserves caret. Use condition-based Qt waits,
not fixed sleeps. Rebuild with `cmake --build --preset dev -j 10` and run
`QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`.

## Stage-3 gate and handoff

Run a real host and two separate GUI clients with distinct accounts against a
shared conversation. Type in A and verify B visibly shows A's name, provisional
text and moving caret **before** a durable event. Pause or blur; verify one
accepted `block.replace_body` event for that burst, both clients converge on
the same committed body, the preview disappears, and a fresh client sees only
the durable body. Repeat with the roles reversed; inspect window grabs and
the event log. Check that a non-member sees neither draft nor body. Record the
command, screenshot/log evidence and any limitation in this plan's completion
footer; only then mark the stage gate passed and proceed to T-305. If a task
cannot meet its check, leave it open and record the failing case.

## T-303 completion, 2026-10-10

`ConversationWriter` forwards the existing transport's ephemeral draft methods
and signals; the shell does not link wire or Store. `ConversationBody` paints
separate preview labels beside committed rows, preserving the local editor and
caret through refresh. The pane drops previews on withdraw, stale revision,
navigation, playback and disconnect. Its publisher withdraws on editor close
and before a draft exceeds the 64 Ki character limit.

`CCACHE_DIR=/tmp/wave-ccache cmake --build --preset dev -j 10` passed.
`QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`
passed 13/13 targets. A real-host, two-client `tst_optimistic` case showed
Clinton's provisional text and caret in Sam's window, then Sam's in Clinton's;
the host event count stayed fixed until a durable edit. The captures at
`/tmp/wave-t303-sam.png` and `/tmp/wave-t303-clinton.png` were inspected. The
first paint was too faint; palette text and an accent border corrected it.
At that handoff, pause/blur commit and the full stage-3 gate remained T-304.

## T-304 and stage-3 gate completion, 2026-10-10

The block editor now submits an ordinary `ReplaceBody` after 750 ms of idle
typing or on blur. A dedicated body-edit answer at `ConversationWriter` keeps
an autosave from consuming an unrelated operation's result. The editor remains
open while one edit is in flight; further text waits for the host's revision
before the next submission. Enter finishes after any outstanding edit, Escape
discards only unaccepted text, and a stale or offline result retains the text
with an explicit explanation. The preview is withdrawn when a durable edit is
submitted.

Focused shell tests covered pause, blur, Enter before and after autosave,
Escape before and after, later typing during a flight, stale rejection and
caret preservation. The real-host `tst_optimistic` path used two independent
GUI clients and caches. Each client showed the other's named preview before
the host log advanced; each pause added exactly one event, both clients
converged, and a fresh cache replayed only the final committed paragraph.
A third authenticated non-member received no preview and no history. A
disconnected editor retained its unsaved words and reported their state.
`/tmp/wave-t304-fresh.png` was captured and inspected beside the two earlier
preview captures. The full offscreen suite passed 13/13 targets after the
final change. `cmake --preset release` configured and
`CCACHE_DIR=/tmp/wave-ccache cmake --build --preset release -j 10` passed.
