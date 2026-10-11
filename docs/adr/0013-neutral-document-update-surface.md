# ADR 0013: Engine-neutral document update surface

**Status:** Accepted · **Date:** 2026-10-11 · **Task:** T-401  
**Supersedes:** none · **Amends:** ADR 0004 and ADR 0010  
**Spec:** [`../specs/0003-wave-0.1-evolution-path.md`](../specs/0003-wave-0.1-evolution-path.md) §2.2

## Context

The Stage-4 contract already requires local text edits to produce opaque
`wdlt1` updates, accepted updates to apply to a document projection, and typed
outcomes for duplicate, deferred, rejected and resource-limited input. The
existing `Document` C++ seam only represents whole-body state and anchor
resolution. Implementing the candidate behind a private concrete class would
leave T-403 unable to create or apply updates without violating the seam.

## Decision

Extend `Wave::Document` with engine-neutral text-update capabilities before
building the CollabText implementation:

- A local edit takes a block id, UTF-16 start and removal length, and inserted
  Unicode text. It applies optimistically to that document and returns the
  versioned opaque Wave update for publication.
- Applying an accepted update takes the opaque Wave wrapper and returns a
  closed Wave status: `Applied`, `Duplicate`, `Deferred`, `Rejected`,
  `ResourceLimited`, `Unsupported`, or `BlockMissing`. No engine error or type
  escapes. `Applied` updates the body and revision and emits the existing
  `bodyChanged` signal; other outcomes leave visible state unchanged, while a
  deferred operation remains retryable by the caller.
- Implementations own the `wdlt1` wrapper, scope and epoch checks, and mapping
  to/from engine bytes. The caller treats update bytes as opaque and stores the
  exact returned bytes in the canonical event.

Whole-body `setBody` remains the Wave 0.1 compatibility path. Its accepted
history still replays deterministically through the versioned legacy translator;
host conversion of a new replacement into a durable update remains the
admission path's responsibility. This ADR does not make the baseline
`WholeDocumentDocument` a CRDT implementation; it reports `Unsupported` for
Stage-4 update operations. Playback and host trial application continue to use
independent `Document` instances rebuilt from accepted prefixes.

Positions remain Wave `Position` values and update results remain Wave enums
and byte containers. No CollabText type enters `Wave::Core`, `Wave::Store`, the
event model or UI. Stream ordering, authorization and canonical append remain
outside `Document`.

## Consequences

- T-401 can implement the adapter and exercise it through the same interface
  used by projections; T-403 can use the public seam for optimistic creation,
  host trial and accepted replay.
- Baseline builds stay independent of CollabText. Stage-4 capability is present
  in the interface but only the opt-in adapter supports it until cutover gates
  pass.
- A typed no-op/unsupported outcome is observable, so callers cannot mistake a
  whole-body fallback for accepted concurrent editing.

## Alternatives rejected

- **Add CollabText types to `Document`:** couples all consumers and makes
  replacing the engine impossible.
- **Keep update methods private to the adapter:** T-403 would need to cast or
  bypass the seam for production writes and trial apply.
- **Silently emulate deltas as whole-body replacement:** loses concurrent
  edits and would acknowledge an operation with different semantics.
