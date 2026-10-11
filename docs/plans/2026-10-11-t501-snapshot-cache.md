# T-501: accepted conversation snapshot cache

**Status:** complete · **Task:** T-501 · **Governing:** ADR 0016, protocol
§7.5 and storage schema §11.

## Scope

Cache the complete rendered `ConversationView` at an accepted frontier in
`local.db`, keyed by `(actor, conversation)`. It includes all visible threads,
ordered blocks and bodies, formatting runs, anchor tokens/resolution, title,
participants and archive state. It is a rendering cache only; no widget reads it
directly and it does not authorize membership. The normal source verifies
current membership and the cached frontier before returning a snapshot.

The CollabText engine does not currently expose a Wave-owned portable checkpoint
through `Document`; its actor-local undo snapshot is not a shared-document
checkpoint. Do not persist CollabText object layout or present the undo snapshot
as one. This task caches the complete user-facing projection. Accepted events
remain available in the local `EventStore` for document-engine reconstruction
and fallback; engine checkpoint support is outside T-501.

## Record and validation

Store one versioned Wave envelope containing actor, conversation id, accepted
sequence, exact 21-byte `history_hash`, payload length, payload and SHA-256
checksum. Payload fields use `QDataStream` with a pinned Qt stream version and
explicit enum tags/count bounds. The SQL row is replaced transactionally. The
cache is usable only when the requesting actor remains a current member, the
snapshot frontier equals that actor's visible local accepted head, the local
EventStore returns the same history hash, and the envelope/codec/checksum fully
decode. Any mismatch is a cache miss: rebuild through the ordinary projection
path and replace the snapshot only after successful reconstruction. Never
truncate, partially decode, or silently default unknown fields.

The local snapshot is updated after a successful source read at the current
head. A historical playback cut must not replace the head snapshot. Queue state
is not included. Local queue quotas and snapshot size limits are independent;
oversized/failed snapshot writes are nonfatal and leave accepted events usable.

## Implementation path

1. Replace the unused alpha `local_snapshot` shape with actor-scoped snapshot
   metadata and atomic read/write APIs in `LocalStore`; no alpha migration is
   required.
2. Add a versioned, bounded codec for `ConversationView` (including nested
   anchor/format values) and round-trip tests for Unicode, detached/stale anchor
   tokens, formatting and ordering.
3. Integrate snapshot lookup/store into `StoreConversationSource` without
   crossing the `ConversationSource` seam or bypassing current membership.
4. Test valid cold cache reads offline, stale frontier, and corrupt bytes. Each
   fallback must equal accepted replay; snapshot failure must not change the
   canonical log.

## Gate

Run the targeted store-source tests and full required dev CTest suite. The gate
is a cold client using an existing valid local cache while transport is
unavailable, plus stale/corrupt cases that recover the same `ConversationView`
from accepted events. T-504 separately drives the real window offline; this
task does not claim that UI gate.

**Completion evidence (2026-10-11):** `conversationSnapshotIsActorScopedAndRebuiltWhenCorruptOrStale`
opens a verified cache with no transport or live `LogCache`, confirms a different
actor cannot read that cache row, injects malformed bytes and verifies replay
restores the same view, then advances accepted history and verifies the stale
snapshot is bypassed. The run also exposed and fixed lazy `LogCache` projection
double-folding of events already covered by a replayed frontier. Dev CTest passed
16/16 with loopback enabled; release configure/build passed.

## Completion footer

Implemented the actor-scoped Wave `ConversationView` cache and replay fallback.
The installed document engine has no public durable shared-state checkpoint
through the `Document` seam, so this task does not persist engine-owned content
or undo bytes as a checkpoint. Lazy projection initialization after delivery
was also corrected to skip already-folded accepted events.
