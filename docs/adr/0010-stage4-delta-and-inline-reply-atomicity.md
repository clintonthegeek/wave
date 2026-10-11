# ADR 0010: Stage-4 deltas and atomic inline reply creation

**Status:** Accepted · **Date:** 2026-10-11 · **Task:** T-406  
**Supersedes:** none · **Amends:** ADRs 0006, 0008 and 0009 where noted  
**Protocol fallback requirement superseded by:** [ADR 0014](0014-no-pre-adoption-protocol-compatibility.md)
**Spec:** [`../specs/0001-wave-0.1-protocol.md`](../specs/0001-wave-0.1-protocol.md) §4.9, §5.2, §10

## Context

The Stage-4 engine can represent a zero-width identity, but Wave still needs to
keep authorization, event sequencing, structure, and history in charge. A first
inline reply changes the anchor block's text sequence and creates a reply block
and thread position. Those facts must become visible together in the canonical
log. The existing `block.insert` event cannot carry the marker operation.

## Decision

Add the ninth protocol operation, `block.apply_delta`, as the only durable
operation that carries a shared document update. Its `reply.action = create`
variant may
atomically create the first reply block and the derived thread while the same
event applies the zero-width marker update to the anchor block. The accepted
event carries the opaque position token that identifies that marker. A token
must be valid and unresolved before trial-apply, then resolve after it; this proves that this
event, rather than an earlier event, creates the address. The marker update and
reply structure are committed or rejected together.

The event payload uses Wave-owned `wdlt1:` and `wpos2:` wrappers around
unpadded base64url bytes. The bytes remain opaque above the `Document` adapter.
The wrapper version identifies the Wave adapter contract; it does not expose a
CRDT type in the conversation model. `Document` validates scope, epoch, causal
dependencies and typed apply outcome. Operation producer identity is separate
from the authenticated Wave actor and is bound to its registered device by the
host.

Every accepted body-changing event advances the monotonic block revision.
`block.apply_delta` has no revision precondition, so independent concurrent
edits can both be admitted when their causal prerequisites are present. A
`block.replace_body` keeps its compare-and-swap revision precondition. The host
converts an accepted replacement into one checked document update, stores that
update in the accepted event, and relays the same bytes; replicas do not mint a
second interpretation. An old-format replacement in retained history, which
has no update bytes, uses the versioned deterministic legacy translator from
the beginning of the canonical prefix. Wave retains that translator and its
fixtures. The server's replacement allocator is durable and separate from the
disposable replay `ProjectionAllocator`.

`block.apply_delta` is invertible by compensation, not by deleting or rewriting
an accepted event. A compensation is another ordinary `block.apply_delta`
event. It may be refused as stale when its required identities have been
retired; initial adoption disables collection and epoch retirement. Persistent
local undo grouping is consumer-owned metadata, restored after shared replay,
and never grants identity-reuse authority.

Inline formatting remains part of the Stage-4 deliverable. It is carried as
typed document state through this same opaque delta boundary, without a tenth
protocol operation, HTML or character-offset span ranges. T-409 must bind the
span identity, overlap, insertion/deletion, replay and compensation rules before
implementing the formatter; this ADR does not pre-judge those semantics.

## Consequences

- Event history is sufficient to reconstruct both document content and reply
  structure. `thread.anchor_position` is a derived projection of the first
  inline reply event; it is nullable for whole-block and legacy replies.
- The pure manifest fold remains deterministic. A document adapter applies
  accepted deltas to a staged document view; a deferred or rejected engine
  result cannot enter the canonical log. A failed projection after log commit
  is recovered by replay, per the existing event-log rule.
- Delta payloads are limited to 1 MiB decoded bytes and canonical payloads to
  2 MiB. Position wrappers are limited to 65,536 decoded bytes.
- Clients negotiate operation and adapter versions before subscribing. A
  client that cannot read `wdlt1` or CTPT marker positions is not sent a
  post-delta history stream; it must use the specified compatibility reader or
  receive a typed incompatibility result. T-410 must test the selected fallback
  path before any delta is enabled for writing. The current server advertises
  protocol 1 only and rejects v2-only offers; it must not advertise v2 until its
  event reader handles the entire v2 stream.
- The exact installed Core pin and generated-byte behavior are not protocol
  guarantees. Wave owns adapter versioning, durable device/system allocators,
  and literal reader fixtures. The adoption candidate starts the retained-reader
  contract; pre-adoption alpha stores and package versions have no migration
  guarantee. Each later candidate must replay the adopted fixtures before Wave
  moves its pin.

## Alternatives rejected

- **A separate marker event:** violates event-level atomicity and can leave a
  thread without its marker or a marker without its thread.
- **An ordinary text scalar or adjacent character attachment:** violates ADR
  0009 and makes the identity visible or dependent on neighboring text.
- **A caret boundary as the reply identity:** has no identity to follow and
  cannot distinguish deletion from movement.
- **Engine types in `Operation` or the conversation model:** couples Wave's
  canonical protocol to one CRDT implementation and breaks the `Document` seam.
- **Recomputing accepted replacements independently on each replica:** makes
  allocator or edit-shape differences a history divergence. The host records
  the accepted document update once.
- **Using event IDs as CRDT actors or a projection allocator for live writes:**
  event-per-actor exceeds the engine's actor bound; disposable replay identity
  is not durable writer authority.
