# T-401 — CollabText-backed `Document`

**Status:** complete 2026-10-11. **Depends on:** T-406, T-407, T-408.
**Blocks:** production delta admission in T-403.

## Objective

Implement T-406's engine-neutral Stage-4 text update surface under the accepted
`Document` seam, then add an opt-in `CollabTextDocument` backed by the pinned
installed package. Keep one scoped text engine per block, keep structural order
and threading in the manifest projection, and leave the default Wave build
independent of CollabText.

## Route

1. Extend `Document` with Wave-only local-edit and accepted-update outcomes per
   ADR 0013; baseline whole-body implementation reports unsupported.
2. Implement the adapter's opaque `wdlt1` wrapper, per-instance
   scope/epoch-bound engines, UTF-16 edit mapping and accepted operation apply.
   Whole-block and unknown-token anchor results remain typed; persistent inline
   marker placement and resolution belong to T-404.
3. Inject the adapter into EventStore, cache, local host trial projections and
   playback. Replay old insert/replace prefixes through the retained
   deterministic translator without changing their bytes or history hashes.
4. Verify local edits, accepted update outcomes, malformed wrappers and the
   pinned package's old-history reader through the `Document` interface.
5. Run the full opt-in and default-off build/test gates. T-403 owns mixed
   canonical prefixes once `block.apply_delta` enters the Wave event model.

## Verification

- Applied, duplicate, deferred, rejected, unsupported and missing-block update
  outcomes plus UTF-16 boundary behavior are tested through `Document`.
- Reopened old EventStore histories replay to the same visible bodies and keep
  event ids/history hashes; EventStore recovery, client cache and historical
  cuts use separately constructed adapters.
- A non-CollabText build configures without a package prefix, builds, and passes
  its full suite.
- Existing Stage-2 socket and optimistic gates remain green.
- Opt-in build passes 16/16 CTest targets; default-off build passes 13/13 and
  configures with an empty package prefix. The release preset builds, and the
  opt-in application exits cleanly after the real offscreen `--self-test`.

## Limits

This task does not enable delta writes or implement authenticated producer
claims, atomic first-reply structure, typed formatting, or post-delta fallback.
Those remain T-403/T-404/T-409/T-410.
