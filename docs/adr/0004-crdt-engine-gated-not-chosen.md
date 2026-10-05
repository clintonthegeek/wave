# ADR 0004 — CRDT engine is gated, not chosen; collabtext pending named fixes

**Status:** superseded by [ADR 0005](0005-crdt-alternatives-rejected.md) · **Date:** 2026-10-04 · **Supersedes:**
[ADR 0003](0003-crdt-not-ot.md) · **Affects:** stage 4, T-304, T-401

> Its **integration rules and the CRDT-not-OT decision are retained** by ADR 0005.
> What changed: Automerge, yrs and Loro were evaluated and rejected, and one claim
> here was wrong — **Yjs was never available to us at all** (no C/C++/FFI path), so
> the fallback has always been stage 2's `ReplaceBody`, not a different engine.

## What ADR 0003 got right and what it got wrong

ADR 0003 made two decisions:

1. **CRDT at stage 4, not operational transformation.** *Correct, and retained
   here unchanged.* The forcing constraint is Wave's own spec — convergence
   requires all participants to run functionally equivalent transform and
   composition algorithms from the first release. See
   [`../reference-notes/why-not-ot.md`](../reference-notes/why-not-ot.md).
2. **Engine: `~/dev/collabtext`, not Yjs.** *Wrong, or at least premature.* It
   named an engine for a stage four tasks away, on the basis of a capability
   summary rather than an evaluation.

This ADR keeps (1), replaces (2), and records why.

## Context

T-004 moved the evaluation earlier, and T-304 then ran it against our actual
requirements. Findings:
[`../reference-notes/reports/2026-10-04-collabtext-engine-appraisal.md`](../reference-notes/reports/2026-10-04-collabtext-engine-appraisal.md).

The block model fits collabtext well — an `IdList` of block ids plus one `Buffer`
per block is exactly the composition collabtext's own `CRDT_IDLIST_SPEC.md` tells
consumers to build, structure stays separate from content by construction, and
its undo is *already* a distributed append-only compensating operation, which is
our invariant.

**But anchors are broken, and anchors are the feature we cannot work without.**
Wave's entire reason for rejecting offset-plus-version anchoring is that a reply
must re-anchor *locally*, with no server round-trip. collabtext has the right
primitive (`Anchor` — a Lamport position, the same idea as Yjs
`RelativePosition`) and three defects:

1. `Bias` is written by `anchor_at` and **never read** by `resolve_anchor`, so
   left- and right-affinity anchors behave identically under insertion. Zero test
   coverage for `Bias::Right`.
2. Unresolved anchors **silently resolve to end-of-document**. For inline replies
   that is silent data corruption.
3. `Anchor` is declared **evolution-reserved**, and is not reachable from the
   public `CrdtEngine` at all. We cannot put it in a canonical event log.

Additionally: **there is no formatting layer** (not a gap, a missing feature);
**durability is not started** (the L-series; close-and-reopen is table stakes for
a conversation log); **packaging is Milestone-3 work** (A-series); and
`CollabDocument` and `Signing` are stubs.

An independent evaluation inside collabtext itself, dated one day before this
decision at the exact HEAD we would consume, reached the same conclusion:

> "I would not yet entrust irreplaceable documents to its advertised
> guarantees." — `collabtext/docs/2026-10-03-library-evaluation.md`

## Decision

**The CRDT-vs-OT decision is unchanged: CRDT, at stage 4.**

**The engine is not yet decided.** collabtext remains the *preferred candidate*
and we are **not** switching to Yjs. Stage 4 is gated on collabtext either
satisfying the asks below, or on us deciding it never will and degrading
gracefully.

### Asks, addressed to collabtext maintainers

Sent as a handoff:
[`../handoff/2026-10-04-collabtext-devs-our-asks.md`](../handoff/2026-10-04-collabtext-devs-our-asks.md)

The two that are genuinely critical path, both of which are **already tasks on
collabtext's `roadmap/reliability-v2` branch** and unstarted:

- **S04 — stable boundary anchors.** Specifically: affinity must be honoured and
  tested; an anchor at end-of-input must yield a real token; stability under
  concurrent inserts at the anchor point must hold on every replica.
- **S05 — retained anchors and historical delta validity.** Specifically: GC must
  not silently relocate an anchor, or failure must be a typed result an adapter
  can render.

The request that is genuinely *new information* for collabtext: **an external
consumer who persists position tokens in a canonical event log, indefinitely.**
That is not the shape S04/S05 were written against, and it is worth them knowing.

### Integration rules we adopt now, regardless of outcome

- **Write the `Document` interface against our spec, not against `Buffer`.**
  Expose `anchor_at` / `resolve_anchor` returning *our* opaque position type, and
  adapt `Crdt::Anchor` behind that seam. The defect above then becomes a bug in
  an adapter **we own**, not corruption in our event log. This is ADR 0002's
  lesson applied one layer down, and it is the reason the `Document` seam must
  be honest.
- **Never call `collect_garbage()` or `compact()`.** Per F1/F2/F3 there is no safe
  reclamation policy today, and `lowest_peer_acked_lamport()` is not one. Tombstone
  growth is the lesser evil and is fixable later.
- **Treat `Anchor`, `Locator` and `Global` as unstable.** Anything we persist must
  be our own encoding, versioned by us.
- **Assume `decode_operation` is not a validator.** F10: it accepts `{"t":"e"}`
  with no required fields and accepts trailing garbage. Our server is
  authoritative for authorisation, so "decoded" must never be read as "valid".

## Consequences

- **T-304's outcome is now a gate, not a formality.** Its deliverable is a dated
  verdict in this ADR's file, not a checkbox.
- **Stage 4 must have a documented fallback** that requires no rewrite:
  whole-block `ReplaceBody` with revision checks — i.e. stage 2's mechanism kept
  permanently. This is a degradation in ambition, not an architecture change.
  Nothing above `Document` depends on which engine is underneath.
- **We may reach stage 4 with no working CRDT.** That is acceptable and is the
  point of the stage ordering: six of the seven indispensable UX properties are
  achievable without one.
- **The formatting layer is likely ours to build** either way. Budget for it as
  the largest single piece of stage-4 work. Keeping `Document` honest is what
  makes that affordable.
- We will be a demanding external consumer with a real anchor use case. That is
  useful to collabtext, and it means our integration reports will be blunt.

## Alternatives rejected

- **Yjs.** Solves formatting and anchor semantics today, but brings FFI, a
  JS/Rust toolchain, and a second event-log-shaped model to bridge. It does not
  fix our actual hard problems — event-log canonicality, ACLs, playback. Per the
  collabtext evaluator's own §9, that is a real cost. **Revisit only if collabtext
  declines the S04/S05 asks or abandons them.**
- **Hand-rolled OT.** A year of infrastructure before a demonstrable outcome, plus
  a permanent cross-implementation compatibility obligation. Unchanged.
- **Defer the whole question and write stage 4 against `Buffer` directly.** This
  is the failure this ADR exists to prevent: it binds our canonical event log to
  a type its owner declares unstable, and it makes every later engine change a
  data migration.
- **Fork collabtext.** No. If we needed a fork that would be evidence we chose
  the wrong engine.