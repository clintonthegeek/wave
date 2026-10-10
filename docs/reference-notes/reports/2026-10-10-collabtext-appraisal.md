# collabtext at the Wave stage-4 boundary

**Date:** 2026-10-10. **Subject:** clean `feat/fuguemax-placement` revision
`f266e7fb8c57636d4323dc85cfca6a255a52bfe2`, not the older `master` or
`roadmap/reliability-v2` tips. **Verdict:** credible preferred candidate for
Wave's *text* engine; no authorization yet to write canonical Wave deltas.
This supersedes the capability observations, not the historical measurements,
in [the October 4 appraisal](2026-10-04-collabtext-engine-appraisal.md).

## Evidence run here

- `verify-consumer-package.sh --mode release --gate live --components core`
  from this exact revision: relocated installed Core, no source/build-tree
  include leakage, 16/16 strict Wave-shaped cases and 4/4 independent Markdown
  cases passed. The first attempt failed because `ccache` tried to write inside
  the read-only source worktree; rerunning with `CCACHE_DIR` under `/tmp` passed.
- Fresh Debug configuration/build under `/tmp`: `tst_anchor_retention`,
  `tst_crdtengine_op_api`, `tst_sequence_semantics`, `tst_session_recovery`,
  `tst_membership` — 5/5 CTest targets passed. These are focused tests, not a
  new full-suite or physical durability certification.
- The branch reports S03 ordering, S04 durable positions, S05 external pins,
  S06 bounded sequence/undo histories, L08 recovery and A02 public API complete
  in `TASKS.json`. G01 is a specification; G02 is in progress; G06 physical
  reclamation, G08 bounds and A06 final package/release certification remain
  open. The tree's `ALPHA_CAPABILITIES.md` is version 10, alpha. Its older
  capability table still says pins are not implemented despite the S05 report
  and public `AnchorPinRegistry`; treat this as documentation drift, not proof
  that either statement alone is the whole result.

## What changed since October 4

| Wave need | Present evidence | Wave verdict |
|---|---|---|
| Concurrent text | FugueMax placement, independent sequence fixtures and the installed consumer's repaired-passage probe | Suitable for a Wave integration proof; Wave still needs two real clients and host admission. |
| Stable positions | Scoped `TextBoundary`/`TextAttachment`, explicit loss, supported `CTPT/1` reader, fresh-process and durable replay tests | The old silent-anchor failure is fixed on the new path. Use the scoped API, never legacy `Crdt::Anchor`. |
| External references | Public `AnchorPinRegistry` with checked scope, idempotent contiguous replay, terminal release and frontier reporting | Useful projection mechanism. Wave must derive its inputs from *Wave* events and recover to the Wave frontier. It does not enable GC. |
| Durable editing | `DocumentSession`, file transport, restart/arrival matrices, persistent bounded local undo | Valuable reference and tests. A one-stream file session is not Wave's server log or multi-block transaction. |
| Public C++ boundary | Relocated `CollabText::Core` build, Qt-free; `CrdtEngine::apply_remote`/`apply_ops` return typed outcomes | Wave can keep engine headers inside an adapter target. The text facade no longer collapses deferred and rejected. |
| Serialized data | `CTPT/1` supported for persistence; `CTBO/0002` checked and versioned | Position bytes have a reader obligation. Operation bytes remain alpha interchange without one, so Wave cannot yet commit them indefinitely without its own retained reader contract. |
| Formatting | Explicitly outside the engine | Wave owns typed spans and their concurrent semantics. |
| Collection | G01 certificate design, S05 pin registry; G06/G08 open | Keep collection disabled. A pin registry is not a collector or proof of bounded storage. |

## Wave-specific blockers that collabtext's passing suite cannot close

1. **Our `Document` seam is not on the production path.** Wave's live
   `ConversationProjection::fold` stores `QString` bodies directly; only seam
   tests instantiate `WholeDocumentDocument`. A CRDT adapter alone would be
   unused by the UI, server, cache and playback. This is T-407 in the plan.
2. **ADR 0009 specifies a void marker identity.** `CrdtEngine::attachment_at`
   selects an existing text referent and returns a token; it does not insert a
   typed marker. Deleting that text item detaches the attachment by design,
   whereas backspace beside a Wave reply node must leave the node. A marker
   representation needs a consumer probe, and possibly a library capability.
3. **The first reply's position has no canonical home yet.** Current
   `InsertBlock` records an anchor block but no within-block position or marker
   edit. `ThreadProjection` and its table store `anchor_block_id` only. ADR 0009
   requires the marker and thread placement to be one accepted event. T-406 must
   specify that payload and its projection/migration before T-404 can code it.
4. **Operation format durability differs from token durability.** A Wave
   `wpos1:` wrapper around `CTPT/1` is workable; a wrapper around `CTBO/0002`
   cannot supply the missing future reader. Pinning a SHA protects one build,
   not upgrades. T-408 needs a retained reader or an upstream supported-format
   promise before the first accepted delta.
5. **Legacy replacement and replay are not solved by `op_for_seed`.** The
   content-derived seed is useful for one initial string. Wave has histories of
   `block.insert` and multiple `block.replace_body` events, plus a host-owned
   revision and hash chain that must remain byte-identical. Conversion must be
   specified at each accepted event, produce the same engine state on independent
   replicas, and define conflicts with concurrent deltas.
6. **Wave identity and authorization remain separate.** collabtext's producer
   actor is a durable device identity; a Wave actor is an authenticated user.
   The host must bind and check them, and counters must survive restart. Neither
   a syntactically valid operation nor a CRDT receipt permits a non-member to
   read or write.
7. **Pins need Wave event semantics.** The current reply thread survives block
   tombstoning and has no thread-deletion operation. A first non-null reply
   position can register one durable pin; it cannot be released merely because
   its block is tombstoned or its author leaves. A future release needs a
   specified canonical lifecycle. `AnchorPinRegistry`'s callback must not
   create an independent second log of conversation state.

## Decision for the next step

Continue stage 3. Use this revision as the benchmark for T-305, and rerun the
Wave-specific marker, old-log, replacement and codec-reader probes on a clean
pinned candidate before ADR 0005 names an engine. The right immediate work in
Wave is a protocol/compatibility specification and a production `Document`
read/write path, not a direct `Buffer` include in the current projection.
The task order and gates are in
[the integration plan](../../plans/2026-10-10-t406-collabtext-integration.md).
