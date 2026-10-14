# T-1005 — Create and edit checklists in the conversation

**Status:** Complete · **Date:** 2026-10-14  
**Governing:** [spec 0005 §6](../specs/0005-stage8-typed-extensions.md#6-t-804--gadgets),
[ADR 0020](../adr/0020-stage8-typed-extension-boundaries.md), and the completed
[T-804 implementation](2026-10-13-t804-gadgets.md).

## Objective

Let a user create a checklist from the conversation window, then add, rename and
remove items and change its label. Preserve item ids when renaming, preserve
unrelated typed nodes in the same block, and make stale revision failures
recoverable. Keep the existing closed `checklist/v1` schema and whole-body
revision-checked replacement semantics.

## Existing behavior and seams

- `BlockBody` parses and serializes typed nodes; T-804 already validates the
  registered checklist schema and its Unicode/size/id constraints.
- `ConversationWriter::appendTypedToRoot` appends a typed block through the
  existing `InsertBlock` operation. `replaceTypedBody` uses the existing
  revision-checked `ReplaceBody` operation.
- `ConversationPane::toggleChecklistItem` demonstrates reconstruction of the
  full `BlockBody` and submission at the displayed revision. Ordinary text edit
  conflict handling (`commitEdit`, `presentStaleEdit`, `presentRefusedEdit`)
  retains user text; checklist authoring should follow its recovery intent
  without mutating rendered canonical content optimistically.
- `ConversationBody::appendBlock` renders checklist rows as native checkboxes;
  it currently exposes toggle only. The pane already wires body actions and
  owns writer/source state. Keep all schema mutation and submission there.
- `tst_gadgets` has two authenticated clients, host, canonical store, replay and
  fixture coverage. Extend this actual-window harness for create/edit gestures;
  retain its restart/history and non-member checks.

## Implementation path

1. Add an explicit “New checklist…” action for writable head views. Provide a
   small native editor for a label and one or more item texts; validate through
   `BlockBody::fromNodes` before appending. Generate stable ids once at item
   creation. Use the typed writer path so creation is canonical and replayable.
2. Add label/item editing controls to rendered checklist blocks. Support add,
   rename and remove; renaming changes text only and retains the selected item
   id. Keep display order as array order and do not add reorder semantics.
3. For every mutation, parse the displayed canonical body, change only the
   checklist node, preserve all other recognized nodes and submit the complete
   body with the displayed `Revision`. Keep the view authoritative until host
   acceptance. On stale/refused response, explain the conflict and retain the
   attempted label/item input so the user can reapply it against current state.
4. Preserve current checkbox toggle behavior, but route it through the same
   body-mutation/submission helper if that reduces duplicated conflict logic.
   Do not add a protocol operation, local state write, per-item merge, due date,
   assignment or silent retry.
5. Extend `tst_gadgets` with Alice creating a checklist and Bob seeing it;
   Bob renames an item without changing its id, adds/removes an item, and toggles
   a checkbox. Force a stale expected revision and assert no canonical overwrite
   plus retained recoverable input. Include another typed node in the fixture
   and assert each checklist operation preserves it.
6. Drive the native windows backed by the real provider, then close/reopen and
   scrub playback to verify the exact final checklist. Capture a readable native
   checklist with creation/edit controls discoverable.

## Acceptance and escalation

Done when the two-client gestures, stale-conflict recovery, replay/restart and
unrelated-node preservation all pass through the real window; the focused
`tst_gadgets`, dev/release builds and full CTest pass; `git diff --check` passes;
and task/state/archive evidence is recorded.

Stop for deeper planning if a usable editor would require changing the typed
schema, operation set, ordering semantics, per-item concurrent merge, or the
whole-body expected-revision contract. Those are decisions outside this UI task.

## Evidence

- `tst_gadgets::twoClientsReplayRenderAndReplaceTheSameChecklist` uses the real
  checklist dialog and conversation panes backed by two authenticated clients
  and a canonical provider. It creates a second checklist, renames an item,
  removes and adds items, toggles from Alice and checks Bob's received view.
- Item identity survives rename; an adjacent typed text node survives checklist
  editing. Bob's stale whole-body replacement is refused, leaves the host state
  untouched and reopens with his attempted label and item data. Restart and
  playback reconstruct both checklists for Alice and Bob.
- Native virtual-display capture at 900×700: `docs/images/t1005-checklist-editor.png`.
  Dev and release builds pass; full socket-enabled CTest passes 25/25, including
  the shell suite and the expanded gadget suite; `git diff --check` passes.
