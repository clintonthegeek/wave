# ADR 0005 — CRDT alternatives rejected; the gate itself needs revisiting

**Status:** accepted · **Date:** 2026-10-04 · **Supersedes:**
[ADR 0004](0004-crdt-engine-gated-not-chosen.md) · **Affects:** stage 4, T-304,
T-401, T-902

> **Amended by [ADR 0006](0006-foundation-contracts.md), 2026-10-05:** order stays
> in the manifest, compatibility requires explicit tests and a delta-aware fallback
> reader after deployment. Historical engine findings below remain evidence for
> the measured revisions. reliability-v2 is actively delivering all asks; its
> delivered revision must be evaluated independently.
>
> **Decided by [ADR 0009](0009-anchor-identity-detaches-onto-the-block.md),
> 2026-10-06:** the relocation choice left open below. The reply rehomes onto
> the block when its address is lost. The address is an identity in the block,
> not a caret token, and an ordinary shift is not a relocation.
>
> **Re-evaluated by T-305, 2026-10-11:** retain collabtext's adoption snapshot
> `0d21670896d02dda3dc44d18d37f9657935333ed` as the preferred candidate for
> Wave's shared text engine. A Wave-owned relocated installed consumer replayed
> a synthetic initial-body plus replacement stream into two fresh replicas;
> scoped tokens survived replay, Unicode units matched the handoff, and strict
> attachment loss was explicit. This is not authorization to persist Wave delta
> events. The void marker, archival reader, real Wave old-log conversion and
> durable writer identity remain integration gates. Evidence:
> [`2026-10-11 consumer probe`](../reference-notes/reports/2026-10-11-collabtext-consumer-probe.md).

Evidence: [`../reference-notes/reports/2026-10-04-crdt-alternatives-automerge-yrs-loro.md`](../reference-notes/reports/2026-10-04-crdt-alternatives-automerge-yrs-loro.md)
and [`../reference-notes/reports/2026-10-04-collabtext-engine-appraisal.md`](../reference-notes/reports/2026-10-04-collabtext-engine-appraisal.md)

## What ADR 0004 got right, and the one thing it got wrong

ADR 0004's decision — **CRDT, not OT** — is retained unchanged and is not reopened
here. Its integration rules are retained unchanged:

- Write the `Document` interface against **our** spec, not against any engine's type.
- Expose `anchor_at`/`resolve_anchor` returning *our* opaque `Position`.
- Treat any engine's position type as unstable; encode it ourselves, versioned by us.
- Never call `collect_garbage()`/`compact()`.
- Assume a decoder is not a validator.

**ADR 0004 got one thing wrong.** It said "Revisit only if collabtext declines the
S04/S05 asks or abandons them", and listed Yjs as the alternative. Two corrections:

1. **Yjs was never available to us.** It has no C/C++/FFI path at all. ADR 0004's
   "we are not switching to Yjs" was closer to *we cannot* than to a judgement on
   quality. Any Yjs-lineage design is only reachable through a binding, and that
   binding cost is a first-class part of the decision.
2. **The fallback was never Yjs.** With Yjs unreachable, the escape hatch from
   ADR 0004's gating decision has always been stage 2's mechanism — whole-block
   `ReplaceBody` with revision checks — kept permanently. That is a degradation in
   ambition, not an architecture change.

## Context

The six requirements R1–R6 came out of ADR 0004's own use-case analysis. Four
engines have now been evaluated against them: collabtext (gated), Automerge,
yrs, and Loro. All four were probed by **building and running them**, not by
reading their documentation — documentation is where these projects are most
optimistic, and in Loro's case it is actively wrong about affinity.

## Decision

**Adopt none of Automerge, yrs or Loro. Keep collabtext gated per ADR 0004.**

Individually:

- **Automerge — rejected.** No affinity concept at all. Deleted referent relocates
  silently. And a cursor resolved against the wrong object **aborts the process**
  (`assert!` plus `-C panic=abort` in `automerge-c`). Integration is the worst of
  the four: unpublished crate, nightly Rust, build writes into its own source
  tree, manual `AMresult` lifetime management, error typing collapsed to three
  values.
- **yrs — rejected.** Affinity correct and tested; formatting excellent; undo is
  properly append-only. But a deleted referent **silently relocated in 400/400
  trials**, and `skip_gc: true` — which we need because GC breaks snapshots —
  converts the typed failure into silent relocation. Yjs's own README says the
  relative-position API "is not stable yet"; there are two encodings with no
  version byte, and `decode_v1` of v2 bytes returns garbage rather than erroring.
- **Loro — rejected, and this was the closest call.** The best-engineered of the
  four, and the only one that would have removed the formatting layer (~85% of
  stage-4 work). But `Side` is never read on the resolve path; a deleted referent
  relocates silently in 1000/1000 trials; a wrong-container resolve **aborts at
  exit 134 and poisons the document's mutex permanently**, with `catch_unwind`
  unable to help; and **no C bindings exist** — uniffi has no C backend, and the
  repository contains zero headers and zero CMake files.

## The finding that matters more than any single verdict

**R2 and R3 are a four-deep pattern. No off-the-shelf CRDT in 2026 exposes a
position token that is both affinity-aware and fails loudly when unresolvable.**

They all fail for the same reason, which is not carelessness: they are built for
**editor carets**, where "stick to the nearest surviving thing" is the right UX
and a hard error would be a bug. **We are building addresses.** Those are
different requirements and no engine has heard of ours.

Two vendors have since documented, in writing, what unowned position encoding
costs. Loro, five days before this decision: *"There is no version marker in the
data"* — followed by an admission that old documents' edits can now apply
elsewhere and styles can cover other text. Yjs: *"This API is not stable yet."*

## Consequences

**The gate must be revisited before stage 4, not during it.** R2+R3 as written
may be unsatisfiable. Two acceptable answers, both better than continuing to
pretend character precision is available:

1. **A documented, logged relocation policy, with a visible "reply detached"
   marker.** When the engine reports the anchor moved, surface it. Loro hands over
   the hook (`PosQueryResult::update`), so this is implementable today. It is also
   close to what Wave actually did, which is a point in its favour.
2. **Anchors degrade to whole-block targets with an offset hint**, and the docs
   stop claiming otherwise.

Option 1 is the better product. **This is a decision for stage 3, recorded here so
it is not made by accident under stage-4 pressure.**

**Stage 4 may arrive with no CRDT at all.** That is acceptable and is the point of
the stage ordering: six of the seven indispensable UX properties are achievable
without one. The fallback needs no rewrite.

**Send the S04/S05 asks to yrs as well as collabtext.** Identical defect class,
healthy project, real C API — the fix would land somewhere. And send both
maintainers the framing that this is **industry-wide**. *"No off-the-shelf CRDT
exposes an affinity-aware position token that fails loudly when unresolvable"* is
a stronger argument for a design change than one consumer's complaint, and it is
new information for both projects.

**The formatting layer is ours.** ADR 0004 said so; this pass confirms the cost.
It is the largest single piece of stage-4 work and should be estimated as such,
not as a detail.

**Hold any future engine to Loro's move semantics** even under the `ReplaceBody`
fallback. `LoroMovableList` converges correctly under concurrent moves with
nothing duplicated; both prior engines express move as remove+insert and duplicate
blocks. A future engine that cannot do this is worse than one that can.

## Alternatives rejected

- **Adopt Loro and patch the `unreachable!()`.** Tempting — a five-line fix in a
  6k-star project with a `panic_test.rs` that shows they want these fixed, and a PR
  would likely land. But it fixes neither R2 nor R3(a); those need a design change,
  not a patch. And the C-binding situation is unfixable from outside.
- **Run two engines in parallel to compare anchors.** Two FFI shims to own forever,
  and yrs issue #669 (a yrs-vs-Yjs divergence in position-after-undo, still open)
  means neither is a correctness oracle for the other.
- **Relax R2/R3 silently and adopt yrs or Loro anyway.** This is the failure mode
  this ADR exists to prevent: it would look like progress and would ship silent
  anchor corruption into a document whose whole premise is stable references.
- **Reconsider OT.** No. `why-not-ot.md` stands.
