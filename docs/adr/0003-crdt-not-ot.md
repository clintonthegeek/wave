# ADR 0003 — CRDT at stage 4, not operational transformation

**Status:** superseded by [ADR 0004](0004-crdt-engine-gated-not-chosen.md) · **Date:** 2026-10-04 · **Affects:** stage 4, `Document` interface

> The "CRDT, not OT" decision is **retained** by ADR 0004. The engine choice in
> § Decision is **superseded**: collabtext is now a gated candidate, not a
> commitment, because anchors — the feature our reply model cannot work without —
> are defective. Read ADR 0004 for the current position; this file is kept for the
> reasoning that produced it.

## Context

Wave used a client/server OT with a single authoritative host. Full reasoning
and evidence: [`docs/reference-notes/why-not-ot.md`](../reference-notes/why-not-ot.md).
The short version: OT requires every participant to run *functionally equivalent*
transform and composition algorithms before convergence is guaranteed at all,
and Wave's abstraction stack put the conversation layer eight layers up.

## Decision

At stage 4, `Blip.body` changes internally from "a rich-text value" to "a shared
document", backed by a CRDT. Nothing above the `Document` interface changes.

**Engine: `~/dev/collabtext`**, not Yjs.

| | collabtext | Yjs |
|---|---|---|
| Language | C++20, Qt | JavaScript/TypeScript |
| Primitives | `Buffer` (text), `IdList` (ordered blocks), `OpStream` (transport boundary), identity/signing | `Y.Text`, `Y.Array`, `Y.Doc`, providers, awareness |
| Integration | Drop-in as a Qt library; already used by Markoff/Corbomite | Requires a JS runtime or a server-side bridge |
| Provenance | Ours, on this machine, actively developed | The default in the wider ecosystem |

We want the CRDT to sit *underneath* a C++ `Document` abstraction, not to be the
abstraction. `OpStream` in particular is already a transport-agnostic operation
boundary, which is what lets the same engine serve `LocalTransport`,
`WebSocketTransport` and a future `XmppTransport`.

`ReplaceBlipBody` remains a first-class operation forever, as a **compatibility
operation**: it is what old clients send, and new clients keep accepting it by
applying it as a whole-document replacement through the CRDT.

## Consequences

- **Anchor quality improves for free.** Wave anchored inline replies by integer
  offset plus version, and needed a server round-trip to re-anchor as the
  document changed. With CRDT-relative positions an anchor resolves locally and
  survives concurrent edits around it. Stage 1's block-id anchors become
  relative positions at stage 4 with no schema break.
- The document layer gains real convergence; the wave layer never had to know
  how.
- We inherit a dependency we also maintain. Mitigation: the `Document`
  interface is the only surface `wave` code is allowed to touch, so replacing
  collabtext with Yjs-behind-a-bridge, or with anything else, stays a
  single-library change.
- **Yjs remains the named fallback** if collabtext's `Buffer`/`IdList` cannot
  carry the block model we need. Evaluate that at stage 3, not stage 4 — the
  decision is cheap to make early and expensive to discover late.

## What we keep from OT regardless

Optimistic UI. Local actions apply and render immediately, never blocked on a
server round-trip. With a CRDT this is free rather than engineered, which is
precisely why the CRDT is the better buy.

## Alternatives rejected

- **Hand-rolled OT.** A year of infrastructure before a demonstrable outcome, and
  a permanent cross-implementation compatibility obligation. See
  `why-not-ot.md`.
- **Yjs as primary.** Puts a JS runtime in the middle of a Qt desktop
  application, or splits the document across a process boundary. Revisit only if
  the collabtext evaluation fails.
- **Server-authoritative last-writer-wins forever.** This is the accepted
  fallback if CRDT integration fails; it is a degradation in ambition, not a
  rewrite.