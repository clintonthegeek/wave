# ROADMAP

Eight stages. Each one produces a **coherent, demonstrable program** — never
infrastructure waiting for a UI that might never arrive. Each stage ends with a
gate: a thing you can open and use.

The ordering is close to the reverse of how a "distributed protocol project"
tempts to be approached, and deliberately so. See `wave-impetus.md` for the
argument; `docs/reference-notes/why-not-ot.md` for the decision this ordering
protects.

**Stage 0 is not code.** It is the protocol and schema that every later stage
must not invalidate. That is the first task in `TASKLIST.md`.

---

## The rule the whole sequence serves

> Almost every hard subsystem replaces an intentionally stupid subsystem behind
> the same interface.

At every stage boundary, a later mechanism is swapped in underneath an unchanged
interface. The prototype is never thrown away. If you find yourself rewriting
the conversation model, the interface boundary is in the wrong place — stop and
fix the boundary instead.

---

## Stage 0 — Wave 0.1: the protocol and the schema

**Deliverable:** `docs/specs/0001-wave-0.1-protocol.md` and
`docs/specs/0002-wave-0.1-sqlite-schema.md`.

Design 6–8 operation types and the SQLite schema that stores them. The document
must also answer, for each operation: is it invertible, and what does it mean for
replay. It must show how this primitive version evolves — without a data-model
break — into CRDT documents and XMPP federation.

Also settled here: the `WaveTransport` interface, the `Document` interface, and
the `FederationAdapter` boundary. All three exist as pure interfaces at stage 0
with one trivial local implementation each, specifically so the transport never
leaks upward.

**Gate:** the spec exists, is internally consistent, and a reader can implement
a client and a server from it without asking a question it does not answer.

> **✅ Gate passed 2026-10-04.** 8 operations, 13 tables across two databases, a
> closed batch rule, invertibility stated for all eight operations, and an evolution
> path. The event log implements them: **40 conformance tests, none skipped** —
> rebuild byte-identical for conversations of 0/1/2/7/40/120 events, §7.1 validation
> and atomicity and idempotency enforced, all seven inversions restoring prior state,
> and §9.1 verification catching both a well-formed divergence and an undecodable
> payload. Specs are `docs/specs/0001`–`0003`; the gate review is in
> `docs/decisions-archive.md`.

**Must survive:** the choice of CRDT engine (stage 4) and of federation
transport (stage 7) are both *substitutions behind interfaces*. Say so explicitly
in the spec, and say which parts of the schema are provisional.

## Stage 1 — The fake Wave (local, single user)

**Deliverable:** a three-pane Qt application. Navigation/search left, wave list
and inbox middle, open wave right.

Everything is local SQLite. No networking at all. A conversation has
participants, contributions and replies. Click any existing block and edit it.
Insert replies *between* pieces of conversation. Replies anchor to **block ids**,
never character offsets. The event log is real from the first commit. A crude
playback slider replays events to sequence N.

**Gate:** it feels uncannily like Wave, alone, offline.

This is the highest-value stage per unit of effort in the entire project. Do not
shortchange it.

## Stage 2 — Actual chat, same UI

**Deliverable:** the same model behind a small server, with a WebSocket between
client and server. The server assigns monotonically increasing revisions. Two
logged-in users share a conversation, add contributions, edit old ones, and
create inline replies. Local changes are applied optimistically and sent
immediately.

An edit is `ReplaceBody(expected_revision, body)`. If two people edit the same
block simultaneously, reject and reload, or show the conflict. Crude — and
entirely acceptable, because **the rest of Wave already works.**

**Gate:** two browsers or two windows, one shared conversation, edits visible
both ways.

## Stage 3 — The illusion of live typing

**Deliverable:** an ephemeral `draft-preview` broadcast every 50–150 ms carrying
the editor's current text or a patch. Other clients paint the provisional text
and cursor with the editor's name beside it. On commit or pause, an ordinary
durable edit event is produced instead.

**Nothing here is persisted.** This is a rendering effect, not a consistency
problem — the famous demo effect without an OT implementation.

**One decision belongs here rather than at stage 4.** ADR 0005 established that no
off-the-shelf 2026 CRDT exposes a position token that is both affinity-aware and
fails loudly when unresolvable — measured, not assumed, across four engines. So
*whether to adopt a documented relocation policy with a visible "reply detached"
marker* (close to what Wave did), or *degrade anchors to whole-block targets*, has
to be decided while the consequences are still theoretical. It is T-301.

**Gate:** you can watch someone type in someone else's document.

## Stage 4 — Real collaborative editing

**Deliverable:** `Blip.body` changes internally from "a rich-text value" to "a
shared document". Block order becomes an `IdList`, block text becomes a
`Buffer`. `ReplaceBody` survives as a compatibility operation. Block-id anchors
upgrade to CRDT-relative positions, which resolve locally with no server
round-trip — better than Wave's offset-plus-version anchoring, which needed one.

**Gate:** two people edit the same paragraph simultaneously and both edits
survive.

**Decision point — and the answer is now known.** ADR 0005 records the evaluation of
four engines, all by building and running them. None is chosen. The stage-4 plan may
assume either a working CRDT or the whole-block `ReplaceBody` fallback, and both are
supported without a rewrite; T-301 has already decided the anchor policy. What
remains open is only *which* engine, and only if the collabtext maintainers ship
W1–W6.

## Stage 5 — Local-first and offline

**Deliverable:** complete wave snapshots plus unapplied operations cached
locally. Opening a wave never touches the network. Local edits enter an outgoing
operation queue. On reconnection the shared documents merge and missing
operations upload.

The server stays responsible for membership and authorisation even though the
CRDT resolves document concurrency — those are different problems and the CRDT
does not touch the second one.

**Gate:** kill the network, keep editing, reconnect, watch it merge.

At this point the application is considerably nicer than original Wave for
intermittent connectivity.

## Stage 6 — Real sub-conversations

**Deliverable:** the wavelet idea arrives, on purpose. A private reply is not a
hidden block — it is another shared object with its own participant set, anchored
into the parent conversation.

The security property is inherited from Wave unchanged: **the server must never
send unauthorised content merely because the client promises not to show it.**
The object boundary enforces it; a client-side flag cannot.

**Gate:** Alice invites Bob privately inside a conversation. Carol, also a
participant, cannot see that it exists — and the server never sent it to her.

## Stage 7 — Federation

**Deliverable:** conversations get ids shaped `uuid@example.net`, naming a home
provider. The creating provider is authoritative for membership and durable
history. When `alice@example.net` invites `bob@example.org`, Bob's provider
learns it needs a replica; Bob's provider submits operations to the home
provider, which validates, incorporates and distributes.

XMPP supplies identity, discovery, presence, invitations and provider-to-provider
routing. The first distributed release uses XMPP messages only as **invalidation
notices** — conversation id and version — after which the receiver asks the wave
service for events past the version it holds. See `docs/adr/0002-federation-substrate-xmpp.md`.

**Gate:** two independently-run providers, one user on each, one shared
conversation.

## Stage 8 — The extravagant things

Deliverable, in rough value order:

- Attachments as typed document nodes rather than blobs.
- Search indexing reconstructed conversation state plus event history.
- Robots as participants authorised to submit operations.
- Gadgets as typed embedded documents, not blobs of HTML.
- **Semantic playback** — "next edit", "next contribution", "next participant
  change" — instead of merely incrementing an event sequence number.

**Gate:** the demo that makes someone say "oh, *that's* what Wave was."

---

## Sequencing rules

1. **Stages are ordered, but tasks within a stage are not strictly serial.** Two
   agents can work different tasks in the same stage concurrently as long as they
   touch disjoint files and neither changes a published interface.
2. **A published interface is frozen once tasks outside its own stage depend on
   it.** Changing one is an ADR, not a drive-by fix.
3. **No stage may start before the previous stage's gate passes**, with one
   exception: stage 8's search work may be prototyped early against the event log
   if it does not constrain anything.
4. **Nothing from a later stage may leak backward as a dependency.** If stage 3
   needs a CRDT to work, that is a bug in stage 3.

## Explicitly not planned

- A wave-level grouping object above conversations (see ADR 0001).
- Speaking the original Wave Federation Protocol on the wire.
- Forking or linking the AGPL Apache Wave source.
- Any web or mobile client. Desktop only.
- Wave's data types, schemas, or indexed-document model.