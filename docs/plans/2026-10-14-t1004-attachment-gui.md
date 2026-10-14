# T-1004 — Complete attachment upload and download in the GUI

**Status:** Complete · **Date:** 2026-10-14  
**Governing:** ADR 0021, spec 0005 §3, T-801 transfer implementation, Stage-9
execution plan.

## Objective

Let a user attach a local file as a standalone root contribution and let an
authorized reader save the exact referenced bytes. Keep file paths and bytes
outside canonical events, use the existing bounded transfer capability, and
make cancellation, transfer errors and save failures visible.

## Existing behavior and boundary

- `AttachmentTransfer` in `src/core/include/wave/AttachmentTransfer.h` is the
  asynchronous, bounded, actor-authenticated seam. `WebSocketTransport`
  implements it; protocol-3 sessions and server/provider ACL checks already
  enforce transfer authority.
- `ConversationBody::appendBlock` renders attachment metadata as a passive
  `QLabel`. It has no user action and no transfer dependency.
- `ConversationWriter::appendToRoot` always creates `text/plain`. T-1004 must
  add a typed append path through this writer so the GUI never constructs an
  operation or bypasses the canonical event log.
- The application composition root already owns the concrete socket transport
  separately from `QueuedWaveTransport`; inject the optional `AttachmentTransfer`
  capability explicitly. Local-only mode has no configured blob store/transfer
  and must present attachment creation as unavailable with a reason.
- Canonical body is built with the existing `BlockBody`/`TypedNode` codec. Keep
  the attachment as its own root block so attaching cannot replace nearby text
  or structured nodes.

## Implementation path

1. Add a writer method for appending a supplied typed body and `BodyFormat` to
   the root thread. Reuse the existing `InsertBlock` operation and submission
   accounting; do not add a protocol operation. Add pane support for optimistic
   rendering and rejection recovery consistent with `submitContribution`.
2. Add an “Attach file…” action to the conversation contribution area. On file
   selection, validate the selected regular file and exact byte size against
   `AttachmentReference::MaxSizeBytes` before reading. Derive a lowercase,
   parameter-free media type (fall back to `application/octet-stream`), read no
   more than the limit, then call the injected transfer seam. Show an explicit
   in-progress state. A cancelled picker creates no transfer and reports
   cancellation; oversize, unreadable, offline/unavailable and transfer failure
   create no referencing event and leave an actionable status/error.
3. Only after upload returns a validated reference, encode one typed attachment
   node with `BlockBody::fromNodes(BodyFormat::waveBlocksJson(), …)` and submit
   the standalone block through the writer. If the host refuses the reference,
   report that the staged bytes may expire as an orphan and do not leave an
   accepted-looking block.
4. Render each live attachment with a “Save…” action. On click, request bytes
   through `AttachmentTransfer`; after successful verification by the transport,
   ask for a destination with `QFileDialog`, never overwrite without the native
   save-dialog confirmation, and write with `QSaveFile` so failure cannot leave
   a partial destination. Do not use the display name as a path. If the save
   picker is cancelled, show that no file was saved.
5. Keep transfer capability out of `WaveTransport`, `ConversationSource`,
   storage headers and canonical events. No direct store mutation from widgets.

## Acceptance evidence

- Focused shell tests cover oversize rejection before transfer, unavailable and
  failed transfers, and no referencing operation on failure. The picker and save
  dialogs report cancellation directly and create/write nothing on the empty
  result path.
- A real two-provider/two-client workflow uses native file dialogs or equivalent
  actual widget gestures: Alice selects a file and commits it, Bob observes the
  attachment, saves it, and the saved SHA-256 equals the source. Assert the
  canonical event contains only typed metadata/reference, no path or bytes.
- Restart/replay and revoked-membership download denial remain covered at the
  existing end-to-end attachment transport boundary; the provider suite passed.
- The native virtual-display capture is 1100×700, inspected with the Save action
  and saved status visible. Dev and release builds pass; shell tests pass 194/194;
  full socket-enabled CTest passes 25/25; the focused two-provider gesture test
  passes 3/3; `git diff --check` passes.

## Contract limits and escalation

Use the specified 25 MiB bound and existing one-transfer-per-socket behavior.
Do not add streaming, resumable transfer, a larger limit, a new event, or
path-bearing operation data. The seam has no in-flight cancellation or progress
callback; the user can cancel the native chooser before transfer starts. If
the implementation requires cancellable network transfer, resumability, or
different staging/orphan semantics, stop before changing the interface and ask
for deeper planning against ADR 0021/spec 0005 §3.
