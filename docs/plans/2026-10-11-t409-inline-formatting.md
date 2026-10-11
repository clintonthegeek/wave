# T-409 — typed formatting over shared text

**Status:** Design accepted; implementation starting · **Date:** 2026-10-11
**Governing decisions:** ADRs 0009, 0010, 0015; protocol §4.9.

## Objective

Represent bold, italic and link spans as typed document state whose endpoints
are scoped text identities. Concurrent text and format events must replay to
the same typed nodes; undo toggles a stable span id, and playback uses the same
event fold. No integer span offsets, HTML or tenth operation.

## Implementation order

1. Add typed format mutation and normalized run values at the Core boundary.
2. Add strict canonical `format` create/set_deleted forms to the existing
   `block.apply_delta`; permit format-only events with a null `delta` and no
   reply mutation.
3. Implement endpoint minting, scope validation, span storage, overlap
   normalization and identity-preserving replay in `CollabTextDocument`.
4. Trial-apply before append, fold the same mutation into live/cache/replay
   documents, and ensure producer claims apply only to events carrying CTBO.
5. Expose typed runs through `ConversationSource`, render them without markup
   parsing, and verify the read path at head and historical cuts.
6. Test simultaneous text and format events in both orderings, edge/interior
   insertion inheritance, deletion collapse, overlap arbitration, toggle
   compensation, restart and playback.

## Scope

Only bold, italic and links are Stage-4 inline marks. Block-level attrs remain
separate. Link activation is an explicit user action. Collection and physical
span retirement stay disabled. No offset table participates in the formatting state.

## Progress checkpoint

ADR 0015 and protocol §4.9 define the canonical shape and semantics. Core
mutation types and strict canonical create/tombstone serialization now round
trip through the wire test; the full dev build succeeds. Document storage,
host admission, projection/replay, typed runs, UI rendering and consumer tests
remain, so format events are not yet usable end to end.
