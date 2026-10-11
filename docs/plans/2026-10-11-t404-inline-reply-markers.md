# T-404 — inline reply marker identities

**Status:** In progress · **Date:** 2026-10-11
**Governing decisions:** ADR 0009, 0010, 0014; protocol §4.9; evolution spec §2.

## Objective

Make the first within-block reply one atomic canonical event that inserts a
typed zero-width marker, stores its `wpos2` identity as the derived thread
position, and creates the reply block. Preserve that identity through movement,
detachment, restart and playback; adjacent character deletion must not delete it.

## Implementation order

1. Extend the neutral `Document` seam with local marker creation and accepted
   compound-update application, returning only Wave byte/token/status types.
2. Implement marker insertion, resolution and paired removal/restoration through
   the installed public `CrdtEngine` API; retain exact operation history for
   disposable writer replay and marker resolution.
3. Add the strict `reply` forms to `ApplyDelta` canonical serialization,
   validation and wire round-trip.
4. Trial-apply marker update and reply structural changes together. Require the
   marker absent before create, resolved after; require the inverse transition
   from resolved to detached. Commit the position and reply block atomically.
5. Derive durable pin projection from accepted history; preserve thread position
   after marker removal and block tombstoning.
6. Test adjacent deletion, range deletion, insertion before marker, wrong block,
   restart, undo compensation, playback and concurrent first-position requests.

## Scope

Use only the public CollabText API and the existing `Document` seam. Do not add
a ninth operation: reply creation and deletion are forms of `block.apply_delta`.
Collection and epoch retirement remain disabled. ADR 0014 removes only
cross-version Wave-client and pre-adoption alpha migration requirements; the
adopted CTBO/CTPT readers remain binding.

## Progress checkpoint

The `Document` seam creates marker updates and retains accepted thread positions.
The CollabText adapter emits exact marker bytes, scoped `wpos2` tokens, resolves
retained markers and rejects offsets inside surrogate pairs. `ApplyDelta` has a
typed reply union; canonical and wire round-trips, ACL-first host trial,
projection folding, durable pin registration/rebuild, cache/source playback and
restart position tests are implemented. The integrated first-reply path passes.
The adapter now retains the scoped marker writer for session-local undo, so
removal compensation restores the original identity. Wave serializes Core's
public local-history fields into a checked, versioned envelope, stores it in
`local.db` per document stream, restores it after accepted-prefix replay, and
saves it after accepted updates. Focused tests cover local-store restart,
adjacent deletion, insertion before the marker, wrong-block scope, explicit
detachment, and playback cuts on either side of a reply deletion. The T-404
Done when checks pass; the full Stage-4 gate remains open under T-403/T-405.
