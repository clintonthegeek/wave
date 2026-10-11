# T-409 — typed formatting over shared text

**Status:** Complete · **Date:** 2026-10-11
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
mutation types and strict canonical create/tombstone serialization round trip
through the wire test. `CollabTextDocument` now mints scoped CTPT/1 endpoints,
stores format events in replay state and emits normalized typed runs; host
admission, source reads and structured Qt rendering are wired. Adapter,
host/restart/source and UI tests cover overlap, affinity, Unicode boundaries,
lost referents, toggles and replay. Inverter restores a span using its same id.
Independent client/cache projections agree on the canonical typed runs. T-403's
real-window gate, T-410's coordinated version cutover and T-405's Stage-4 gate
remain separate roadmap tasks.
