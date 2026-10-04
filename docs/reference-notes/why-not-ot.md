# Why we are not building Wave's OT

This is the decision most likely to be re-litigated by a well-meaning agent, so
it is written down with its evidence. Source:
`reference/wave-specs/operational-transform.rst`, `wavespec.rst`,
`reference/wave-specs/model-code-walk.html`.

## The temptation

Wave's concurrency story is elegant: the host provider transforms concurrent
operations so that every replica converges, and local edits apply immediately
without waiting for the network. That lock-free property *is* the reason Wave
felt instant, and it is genuinely good computer science.

## Why we still are not doing it first

**1. It requires global agreement before anything works at all.** From
`wavespec.rst`:

> "The use of operational transformation (OT) guarantees all copies of the
> wavelet will eventually converge to the same state. In order for the guarantees
> made by OT to hold, all communication participants must use the same
> operational transformation and composition algorithms (i.e. all OT
> implementations must be functionally equivalent)."

That is a wire-compatibility obligation across independently deployed clients
and providers, from day one, before a single conversation is possible. It is the
opposite of the property we want while the model is still moving.

**2. The abstraction stack is deep and the payoff is at the bottom.** The Apache
code walkthrough enumerates it: generic operations → document operations and
transforms → indexed documents → schemas → wave data types → wavelet operations
→ undo → *then* the conversation layer. Every one of those layers must be right
before a user can have a satisfying conversation. That is roughly a year of
infrastructure before the first demonstrable outcome.

**3. It is obsolete on its own terms.** OT assumes a central host to order
operations. That assumption is exactly what a CRDT removes. In 2026 the
correct primitive is a CRDT library, not a hand-rolled TP1/TP2 implementation
with its transform-composition test matrix.

**4. We do not need it for the Wave experience.** `wave-impetus.md` argues that
six of the seven indispensable UX properties are achievable before genuine
concurrent text editing. That is the whole basis of the stage ordering. If this
document is ever used to justify starting with OT, it has been misread.

## What we do instead

| Stage | Concurrency mechanism | Why it is enough there |
|---|---|---|
| 1 | None. `ReplaceBlipBody(expected_revision, body)`; a stale revision is rejected | Single user. Conflict is a non-issue |
| 2 | Whole-body optimistic replacement with revision check | Simultaneous edits to the *same* blip are rare; rejecting is acceptable |
| 3 | None. Ephemeral `draft-preview` at 50–150 ms, never persisted | Live typing is a *rendering* effect, not a consistency problem |
| 4 | **CRDT** — `~/dev/collabtext`'s `Buffer` (text) + `IdList` (block order) | Real convergence, no central ordering authority, no cross-implementation transform-compat obligation |

Stage 4 is the only stage where concurrency matters, and by then the
conversation model, ACL model and event log are already proven in production
shape. `ReplaceBlipBody` survives as a compatibility operation that new clients
keep accepting — see `docs/adr/0003-crdt-not-ot.md`.

## The escape hatch, if we are wrong

The stage boundaries are designed so that this decision is reversible. If CRDT
integration at stage 4 turns out to be unworkable, the fallback is a central
authoritative host with last-writer-wins on whole bodies — i.e. stage 2's
mechanism, kept permanently, plus optional real-time transform. That is a
degradation in ambition, not a rewrite. Nothing above the `Document` interface
depends on which mechanism is underneath. See `docs/adr/0003-crdt-not-ot.md`.

## One thing we did copy

Wave's OT whitepaper names the property we do want, and we should keep it even
with a CRDT: **optimistic UI**. Local actions apply and render immediately,
never waiting on a server round-trip. With a CRDT this is free rather than
engineered, which is the whole point of choosing a CRDT.