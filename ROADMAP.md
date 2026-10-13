# ROADMAP

Stages 0–8. Each one produces a **coherent, demonstrable program** — never
infrastructure waiting for a UI that might never arrive. Each stage ends with a
gate: a thing you can open and use.

The ordering is close to the reverse of how a "distributed protocol project"
tempts to be approached, and deliberately so. See `wave-impetus.md` for the
argument; `docs/reference-notes/why-not-ot.md` for the decision this ordering
protects.

**Stage 0 establishes contracts and executable foundations before the UI.**
Its protocol, schema, seams and local event log constrain every later stage.

---

## The rule the whole sequence serves

> Almost every hard subsystem replaces an intentionally stupid subsystem behind
> the same interface.

At stage boundaries, mechanisms are replaced behind engine-neutral interfaces.
Missing capabilities require a spec/ADR amendment before integration; opacity is
not a substitute for migration and replay tests (ADR 0006). Preserve the product
model and canonical history while upgrading adapters and disposable caches.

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

> **Gate passed 2026-10-04; repaired and reviewed by T-008 on 2026-10-05.**
> Eight operations, thirteen tables across two databases, replay/inversion and
> retained atomic batch results. The original 40 event-log results are supplemented
> by restart, conversation-isolation, migration and failure-injection regressions.
> ADR 0006 resolves ordering ownership and states later compatibility obligations;
> stage-0 tests do not certify unbuilt network or CRDT features.

**Must survive:** the choice of CRDT engine (stage 4) and of federation
transport (stage 7) are both *substitutions behind interfaces*. Say so explicitly
in the spec, and say which parts of the schema are provisional.

## Stage 1 — The fake Wave (local, single user)

**Deliverable:** a three-pane Qt application. Navigation/search left, wave list
and inbox middle, open wave right. The open wave is a document (ADR 0008).

Everything is local SQLite. No networking at all. A block is a paragraph in a
flow: click it to edit it where it sits, insert another between its neighbours,
reply under one. Replies anchor to **block ids**, never character offsets.
Participants are a face strip. The middle pane is a digest of what changed.
Inbox membership is Done, and unread is paint. The event log is real from the
first commit. Playback scrubs that same document to sequence N through
`ConversationSource`.

T-101 through T-111 built the seams and a chat-form shell on top of them. The
form does not pass the gate. T-112 through T-117 replace the form. The plan is
`docs/plans/2026-10-05-stage1-document-surface.md`.

**Gate:** alone and offline, one window, this script:

1. Create a wave.
2. Write three paragraphs, the second inserted between the other two.
3. Reply under the middle one. Soft-delete the anchor. The reply is still there.
4. Edit the first paragraph in place.
5. Add a participant. Removing the last owner is offered and refused.
6. Press Done. The wave leaves the Inbox, stays in All, and is not unread.
7. Scrub to before the edit. The document shows the earlier text, and writing
   is refused until the head.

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

"The same UI" means the document from the stage-1 gate, not the chat form
T-101 through T-111 produced.

**Gate:** two windows, one shared conversation, edits visible both ways.

## Stage 3 — The illusion of live typing

**Deliverable:** an ephemeral `draft-preview` broadcast every 50–150 ms carrying
the editor's current text or a patch. Other clients paint the provisional text
and cursor with the editor's name beside it. On commit or pause, an ordinary
durable edit event is produced instead.

**Nothing here is persisted.** This is a rendering effect, not a consistency
problem — the famous demo effect without an OT implementation.

**The anchor decision belongs here and is made.** ADR 0009: a within-block
address is an identity in the block. A shift that keeps that identity stays
resolved. Losing the identity rehomes the reply onto the block and keeps the
thread. ADR 0005's engine measurements still stand; they constrain T-305, and
they are not this policy.

**Gate:** you can watch someone type in someone else's document.

## Stage 4 — Real collaborative editing

**Deliverable:** block bodies become shared text behind `Document`; structural
order remains in the manifest projection (ADR 0006). `ReplaceBody` survives as a
compatibility operation with explicit concurrent-edit semantics. Within-block
anchors gain an identity inside the block under ADR 0009.

**Gate:** two people edit the same paragraph simultaneously and both edits survive.

**Order of work:** stage 3 passed on 2026-10-10. T-305 retained the pinned
collabtext adoption snapshot as the preferred gated candidate after a Wave
installed-consumer probe; it did not authorize durable delta writes. T-406 is
complete: the protocol and compatibility decision precede implementation of a
ninth operation or delta reader. Pre-adoption alpha stores have no migration
contract; the pinned candidate starts the retained-reader baseline. T-407 is
complete: production append, ingest, rebuild and playback now apply bodies
through the existing `Document` seam. T-408
proves the installed Core dependency, persistent operation reader, old-log
conversion and device identity. T-401 backs production projections with CRDT
text behind the neutral seam; T-403 admits updates through the host log and
transport. T-404 adds ADR 0009's
within-block void marker, position projection, pin lifecycle and actor-local
undo persistence. T-409 owns
typed formatting. T-410 completed the coordinated v2 consumer cutover; T-405
completed the real-client convergence gate on 2026-10-11. ADR 0014 removes mixed-version client
and pre-adoption alpha-store migration obligations because Wave has no install
base. The dependencies and
objective checks are in `TASKLIST.md`; the detailed route is
[`docs/plans/2026-10-10-t406-collabtext-integration.md`](docs/plans/2026-10-10-t406-collabtext-integration.md).

The [consumer adoption review](docs/plans/2026-10-11-collabtext-consumer-adoption.md)
records the initial snapshot; the [Wave response probe](docs/reference-notes/reports/2026-10-11-collabtext-wave-core-response.md)
tests the answered candidate `ffe9875ee35a525f422eff3c1aaee2841f55d962`.
Adoption tests can run before an upstream master merge; the production switch
still requires Wave's gates. Core exposes bounded text-history snapshot and
restore, while Wave remains responsible for persisting that metadata and its
allocation authority.

**Cutover rule:** start accepting durable deltas only after every consumer can
read the complete v2 event set. CTBO/0002 and CTPT/1
have retained reader obligations beginning with the current adoption candidate;
marker edits use CTBO/0003 and CTPT/2. These reader obligations do not promise
ABI stability or deterministic generated bytes across versions, and do not
include Wave's earlier experimental alpha stores. The
first reply at a within-block point must atomically create its marker and its
thread placement in one accepted event. The server still owns authorization,
sequence assignment and the canonical log. Engine types stay out of the
conversation model; block order stays out of `IdList`.

**Gate evidence:** ✅ passed 2026-10-11. Two real online clients edit one block simultaneously in
both delivery orders; both edits survive restart and playback. Adopted
CollabText reader fixtures remain stable, reply anchors resolve or detach
according to ADR 0009, and a rejected delta leaves no committed projection.
Stage 4 does not claim an offline outgoing queue or physical CRDT
reclamation.

## Stage 5 — Local-first and offline

**Deliverable:** complete wave snapshots plus unapplied operations cached
locally. Opening a wave never touches the network. Local edits enter an outgoing
operation queue. On reconnection the shared documents merge and missing
operations upload.

The server stays responsible for membership and authorisation even though the
CRDT resolves document concurrency — those are different problems and the CRDT
does not touch the second one.

Stage 4 already reserves durable producer identities and renders accepted edits
optimistically. Stage 5 persists the general outgoing queue and makes offline
editing, restart and reconnect safe across process death. collabtext's
one-stream `DocumentSession` is reference evidence, not a replacement for the
server-owned Wave log or the multi-block queue. Physical reclamation remains a
separate later decision after anchor pins, history, undo and device epochs can
be certified together.

**Gate:** kill the network, keep editing, reconnect, watch it merge.

The queue/snapshot contract and interruption proof are ordered in the
[stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md#stage-5-local-first-after-an-online-crdt-gate).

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
participant in the parent only, cannot see that the child exists — and the
server never sends its id or content to her. Alice, authorized for both objects,
can follow the anchor. Bob, who is a child member but not a parent member,
cannot fetch parent content through the anchor. Revocation stops future delivery
without claiming to erase bytes already cached on an authorized device.

The parent/object boundary and wire-level privacy checks are in the
[stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md#stage-6-private-sub-conversations-as-separate-objects).

## Stage 7 — Federation

**Deliverable:** conversations get ids shaped `uuid@example.net`, naming a home
provider. The creating provider is authoritative for membership and durable
history. When `alice@example.net` invites `bob@example.org`, Bob's provider
learns it needs a replica; Bob's provider submits operations to the home
provider, which validates, incorporates and distributes.

XMPP supplies identity, discovery, presence, invitations and provider-to-provider
routing. The provider service carries submissions and history over authenticated
service connections; XMPP carries targeted invitation notices and lossy
**invalidation notices** — conversation id and version — after which the receiver
asks the wave service for events past its verified frontier. See ADRs 0002 and
0019 and the binding [provider federation spec](docs/specs/0004-provider-federation.md).

**Gate:** two independently-run providers, one user on each, one shared
conversation.

The authority and catch-up contract precedes implementation; see the
[stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md#stage-7-provider-federation-around-one-home-authority).

## Stage 8 — The extravagant things

Deliverable, in rough value order:

- Attachments as typed document nodes rather than blobs.
- Search indexing reconstructed conversation state plus event history.
- Robots as participants authorised to submit operations.
- Gadgets as typed embedded documents, not blobs of HTML.
- **Semantic playback** — "next edit", "next contribution", "next participant
  change" — instead of merely incrementing an event sequence number.

**Gate:** the demo that makes someone say "oh, *that's* what Wave was."

Each extension gets its own typed contract and gate in the
[stages 5–8 plan](docs/plans/2026-10-10-stages5-8-sequencing.md#stage-8-typed-extensions-one-at-a-time).
T-800 binds the selected order, payload boundaries, authorization, replay,
inversion and version boundary in [spec 0005](docs/specs/0005-stage8-typed-extensions.md);
the implementation tasks add their executable end-to-end gates one at a time.
Stage 8 closes only after T-806 releases the complete reader set together on
protocol 3 and passes its shared-conversation consumer demo; individual feature
tests alone do not pass this gate.

---

## Sequencing rules

1. **Stages are ordered, but tasks within a stage are not strictly serial.** Two
   agents can work different tasks in the same stage concurrently as long as they
   touch disjoint files and neither changes a published interface.
2. **Published interfaces change only through an ADR and compatibility plan.**
   Correct missing capabilities before consumers depend on them; never expose
   engine or substrate types to work around a seam.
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
