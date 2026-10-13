# ADR 0002 — Federation substrate: XMPP, not Matrix, not MUC

**Status:** accepted; `XmppTransport` consequence superseded in part by [ADR 0019](0019-provider-authority-and-xmpp-data-boundary.md) · **Date:** 2026-10-04 · **Affects:** stage 7 (and the `FederationAdapter` boundary from stage 0)

## Context

Wave federation ran over XMPP server-to-server, but Wave defined its own
operations and replication semantics above it — XMPP was the pipe, not the
model. Two candidates exist in 2026 for carrying provider-to-provider traffic,
plus one non-option that keeps getting proposed.

The load-bearing requirement is stated in `wave-impetus.md`: the
**`FederationAdapter` boundary is worth its weight in gold**, because it keeps
the application model from committing to any transport. So this ADR chooses a
*direction*, not a dependency.

## Decision

**XMPP supplies identity, discovery, presence, invitations and domain routing.
Our own layer supplies wave identity, ACLs, operation batches, CRDT documents,
conversation semantics, snapshots and replication rules.**

```text
XMPP                     our wave layer
├── identity / JIDs      ├── conversation ids
├── authentication       ├── participant ACLs
├── presence             ├── operation batches
├── discovery            ├── CRDT documents
├── provider routing     ├── conversation/thread semantics
└── change notification  ├── snapshots
    (invalidation)       └── replication rules
```

Three sub-decisions:

1. **First distributed release sends XMPP messages purely as invalidation
   notices.** The payload is a hint — conversation id and version — and the
   receiver then asks the actual wave service for events after the version it
   has. We do **not** attempt to squeeze our persistence and concurrency
   protocol into XMPP stanzas on the first attempt.
2. **XEP-0060 PubSub is the preferred low-level primitive** past the prototype:
   named nodes, publishers, subscribers, event broadcasts. Structurally far
   closer to "subscribe to changes in a hosted object" than ordinary messaging.
   XEP-0313 MAM covers archived history; XEP-0198 Stream Management covers
   stanza ack and resumption.
3. **No wave is an XMPP MUC, not even internally.** MUC is a room containing a
   message transcript; we are building a mutable shared document graph with
   conversation semantics. The impedance mismatch is concrete: "edit someone's
   sentence", "insert a branch halfway through an existing document", "rewind to
   10:37", and "grant Alice this branch but not that one" all become exceptions
   bolted onto a chat-room abstraction. MUC may be borrowed for a throwaway
   prototype's membership handling. MUC ids, stanza history and message ordering
   must never become our canonical data model.

## Consequences

- `WaveTransport` gets `LocalTransport` and `WebSocketTransport`. Stage-7
  provider history and submission use the provider service defined by ADR 0019;
  XMPP remains the identity, discovery, invitation and invalidation substrate.
  Conversation code does not know which transport is underneath.
- We accept writing a provider. It is real work, and it is deferred to stage 7 —
  but it is *our* protocol, which is the point.
- **The `FederationAdapter` interface must exist from stage 0**, even if the only
  implementation is local. Retrofitting the boundary after the transport has
  leaked into the model is the failure mode this ADR exists to prevent.

## Matrix: seriously considered, deferred

Matrix would save an enormous amount of federation engineering. A Matrix room is
already a replicated event graph with membership, homeservers and federation,
and arbitrary custom event types are permitted — so `com.example.wave.crdt_delta`
and friends are entirely plausible.

It loses on one decisive point: **Matrix's room-state resolution is not a
collaborative-document conflict resolver.** It resolves competing state events
by Matrix's rules. It will not merge two people concurrently editing characters
71–83 of the same blip — that still needs OT or CRDT. So Matrix would move the
federation problem without moving the concurrency problem.

Correct layering under Matrix would be:

```text
Wave UX → conversation model → CRDT documents → custom Matrix events → Matrix C/S
```

which is defensible. The deciding factor is project philosophy: if the goal
becomes *the shortest path to a federated deployment*, revisit this ADR and
reconsider Matrix seriously. If the goal is a comprehensible protocol that
resembles Internet architecture rather than adopting an enormous pre-existing
distributed application platform, XMPP plus a small wave layer is the better
fit — and for desktop software architecture it is the better fit.

## Alternatives rejected

- **Matrix as the platform.** As above. Not rejected forever — see above.
- **MUC as the object model.** Rejected outright; see sub-decision 3.
- **Custom UDP/QUIC transport.** No ecosystem for identity, presence or
  discovery. We would rebuild XMPP badly.
- **Federation first, UX later.** The failure mode `wave-impetus.md` is written
  against.
