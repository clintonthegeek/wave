# T-1002 — Typed content through ordinary editing

**Status:** Complete · **Date:** 2026-10-14  
**Governing contracts:** protocol §§4.5.3, 4.6 and 4.9; spec 0005; ADRs 0013 and 0015; `BlockBody`; stage-4 formatting plan.

## Objective

Make a plain-text editor preserve all represented formatting when it can issue
a shared text delta. When the block contains structured nodes that the editor
cannot safely modify as a delta, refuse the destructive fallback before it
reaches the host, keep the user's draft in the editor, explain the limitation,
and leave the exact typed body readable and unchanged.

## Existing paths and risk

- `ConversationPane::beginEditing` / `commitEdit` in
  `src/shell/src/ConversationPane.cpp` opens a text editor using the flattened
  `BlockSummary::body` and passes its text to `ConversationWriter::replaceBody`.
- `ConversationWriter::replaceBody` first calls its injected text-update
  factory. `Applied` submits the `wdlt1` delta, but every `Unsupported` result
  currently falls through to `block.replace_body` in `text/plain`.
- `CollabTextDocument::createTextUpdate` reports `Unsupported` for a typed
  `BlockBody` (attachments/checklists/unknown nodes), so the fallback can erase
  that body. It also reports `Unsupported` when a local CRDT writer identity is
  unavailable; that case is a text-only body and whole-body replacement remains
  the compatibility path.
- Formatted runs are separate identity-bounded CRDT format state. Ordinary
  text updates should continue through the `Applied` delta path and preserve
  those marks through other edits, replay and restart.
- Unsupported nodes render their original canonical body; that exact source
  must remain visible after a refused edit. The first end-to-end run also found
  that `ConversationSnapshotCodec` v1 omitted attachment/checklist fields, so a
  verified head read could lose those fields after local snapshot restoration.

## Steps and evidence

1. Reproduce the typed-body fallback using an isolated, shown MainWindow backed
   by a real event store, accepted `application/wave-blocks+json` content and
   the CollabText adapter. Exercise a click, edit, and Enter; inspect the
   accepted history and exact body bytes. Use temporary paths and an isolated
   native X server. Record the before-fix result.
2. Bind the local update result's whole-body fallback permission explicitly so
   only a text-only unsupported path can use `ReplaceBody`. Keep the wire
   operation set, body formats, CollabText encoding and formatting semantics
   unchanged. Add a regression proving typed content is refused at the writer
   boundary while a text-only no-writer fallback still works.
3. Preserve the exact submitted draft on synchronous local refusal: reopen the
   same block's editor, restore the user's text and show the refusal reason.
   Ensure Escape still cancels only the local draft and no operation is
   appended on this refusal.
4. Extend `ConversationSnapshotCodec` and its store-source regression to preserve
   attachment references, checklist data, unsupported/canonical body text and
   private-child links. Advance only the disposable snapshot codec version so
   incomplete older snapshots rebuild from accepted history.
5. Extend the real-window integration case with text adjacent to emphasis/link
   marks and attachment/checklist nodes. Verify accepted text delta/restart/
   playback keeps unrelated marks and nodes exactly, and rejected structured
   edits retain readable original bytes plus the draft. Use real click/keyboard
   gestures through the rendered block and editor.
6. Confirm existing two-window concurrent same-block tests prove both arrival
   orders converge with formatted runs; add evidence only if a gap remains.
7. Capture and inspect a native virtual-display window if Xvfb and input tools
   are available. Run focused tests, dev/release builds, and full CTest as the
   Stage-9 plan requires. Record native dimensions and any unavailable gate.
8. Update task evidence, top project-state entry and decisions archive. Commit
   with T-1002 and push; leave `[~]` if any done-when evidence is missing.

## Boundaries

Do not create a new body format, change CollabText bytes, choose a new
formatting-concurrency rule, flatten canonical nodes, or add a protocol
operation. If a safe solution requires one of those choices, stop at a concrete
proposal and ask the user to plan that decision before changing the contract.

## Acceptance checklist

- [x] A real edit of text beside existing identity-bounded emphasis/link marks
      is accepted and unrelated marks remain after another-client convergence,
      restart and playback.
- [x] Editing a body containing attachment/checklist/unsupported nodes cannot
      submit a destructive plain-text replacement; the source draft remains in
      the open editor with a useful explanation.
- [x] Canonical typed body bytes remain exact and readable after refusal.
- [x] Real gestures and inspected native capture recorded (`docs/images/typed-content-edit-guard.png`, 1100×700).
- [x] Required dev/release builds and socket-enabled test suite pass (25/25 CTest targets; no skips).

## Completion evidence

The regression first demonstrated the defect: a click/type/Enter against an
accepted typed body appended `ReplaceBody text/plain` and erased its structured
nodes. After ADR 0028, the same native gesture appends no event, keeps the exact
accepted typed insert bytes, restores the user's draft and refusal reason, and
continues rendering the attachment and checklist. Snapshot cold reopen retains
both typed fields. Concurrent edits preserve bold/link marks in both host arrival
orders, fresh replay, historical cut and reopened event store. The native capture
was inspected. `cmake --preset dev`, `cmake --build --preset dev -j 10`, full
socket-enabled `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev
--output-on-failure` (25/25), `cmake --preset release`, and
`CCACHE_DISABLE=1 cmake --build --preset release -j 10` pass.
