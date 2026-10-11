# Stage 4 — integrate shared text without changing what a wave is

**Date:** 2026-10-10; revised 2026-10-11. **Status:** T-406 through T-408 complete;
no durable delta writes are enabled. **Current consumer candidate:**
`collabtext-wave-core-2026-10-11`, SHA
`ffe9875ee35a525f422eff3c1aaee2841f55d962` (0.2.0-alpha.3, manifest v15).
**Binds:** ADRs 0005–0012; Wave protocol §§4–10; evolution path §2; Wave storage
v3 and local storage v3 target. The original T-305 snapshot
`0d21670896d02dda3dc44d18d37f9657935333ed` remains historical evidence.

## Current contract

ADR 0010 and protocol §4.9 add exactly the ninth operation,
`block.apply_delta`. It carries a Wave-owned opaque `wdlt1` update and explicit
document epoch. Position tokens use a Wave-owned `wpos2` wrapper. These wrappers
keep the conversation model independent of engine types; a pinned adapter
interprets their bytes behind `Document`.

The first inline reply is one `block.apply_delta` event with `reply.action =
create`. Its update inserts the marker while the same accepted event creates
the reply block and sets the derived thread's `anchor_position`. The paired
`reply.action = set_deleted` form compensates reply creation/restoration and
marker removal/restoration atomically. Whole-block and historical replies keep
a null thread position. Position loss retains the token and resolves as
`Detached`; collection remains disabled.

Every accepted text change advances the monotonic block revision. Deltas have no
revision compare-and-swap, so independent causally-ready updates can both land.
`block.replace_body` retains its revision precondition. The host converts an
accepted replacement once, stores the opaque update in its canonical event and
replicas apply those bytes. Old `block.insert` and `block.replace_body` events
without updates are reconstructed by a versioned `wave/legacy-body` translator
from the complete canonical prefix using one `ProjectionAllocator` per stream.
The system replacement writer uses separate durable allocation authority.

The current candidate's retained CTBO/0002–0003 and CTPT/1–2 readers begin with
this adoption cut, not earlier experimental stores. Wave now has public-API
marker, literal CTBO/0002 and EventStore replay probes; see
[`../reference-notes/reports/2026-10-11-collabtext-wave-core-response.md`](../reference-notes/reports/2026-10-11-collabtext-wave-core-response.md).
Those probes are not production `Document`, host reply-transaction, durable pin,
or real-client evidence. The user confirmed there is no userbase or install base
to preserve; pre-adoption alpha stores and packages are outside the compatibility
contract. The adopted candidate's emitted formats remain covered by literal
fixtures, and each replacement candidate must replay those fixtures before its
pin moves.

## Production boundary

At the start of T-407, production `ConversationProjection::fold` wrote block
bodies as `QString`s and `StoreConversationSource` read them;
`WholeDocumentDocument` appeared only in tests. T-407 now gives each live or
throwaway `ConversationProjection` an owned neutral `Document`. Accepted insert
and replacement events update it alongside the still-pure fold; rebuild clears
and replays it, and historical reads use a private disposable instance. The
conversation source reads structure from the manifest projection and body text
from `Document`. SQL body fields remain derived compatibility cache data until
the engine-adoption task removes that transitional duplication.

```text
local editor -> neutral Document edit -> optimistic overlay -> WaveTransport
                                                    |
server ACL + document trial -> EventStore canonical event -> committed seq
                                                    |
client LogCache -> structural + document projections -> ConversationSource
                                                    |
                         same read path at head and at playback cut
```

The server checks membership before inspecting content, then checks producer
binding, block/epoch scope, resource bounds and typed document apply outcome.
It trial-applies the ordered batch to an isolated document view. Deferred,
duplicate, rejected and resource-limited operations never enter the event log.
After commit, a projection failure invalidates the cache and recovers from the
canonical log. The shell remains linked to `Wave::Core`, never `Wave::Store` or
collabtext.

## T-406 decision and evidence

The protocol and ADR now bind payload shape and limits, authorization order,
revision effects, first-reply atomicity, marker pin derivation, compensation,
replacement conversion, legacy identity, reader versions and version
negotiation. A Python standard-library verifier now independently checks CE-1
canonical bytes and hashes for a legacy replacement and a delta event envelope
(`tests/protocol-v2-vectors/`). It checks that the old replacement vector omits
the event-only update field. The installed consumer reads the corresponding
static `block.apply_delta` event after a frozen two-event v1 conversation and
block-insert prefix, verifies all event IDs and history hashes, decodes the
opaque update through the public Core API and replays it on two fresh scoped
engines. A second event combines a CTBO/0003 marker update and
`reply.action=create`; two consumers replay the full prefix and resolve the
stored CTPT/2 marker at its expected boundary. Literal CTBO/0003 and CTPT/2
goldens are checked. The old replacement hash is fixed in both implementations.
The wire now sends an explicit v1 offer on both `hello` and `auth`; the server
selects v1, reports only v1 in a typed incompatibility response for a v2-only
offer, and permits a v1 retry before creating a session. The WebSocket client
records the selected version and refuses to come online if a server claims an
unsupported adapter. `tst_wire` and the loopback `tst_socket` exercise these
paths. The server intentionally does not advertise v2 until it can read all v2
events. ADR 0011 and protocol §4.9.3 now specify per-device, per-stream
producers, durable counters, host claims and collision handling. ADR 0012
aligns counter exhaustion with the pinned Core allocator. The local storage v3
target defines the producer row; T-408's Wave-owned allocator and replay tests
pass. Host admission, `ReplaceBody` conflict,
malformed/deferred outcomes and reply projection/pins are production gates in
T-401/T-403/T-404.

Pre-adoption alpha stores and packages need no migration or reader compatibility.
The installed consumer's literal reader fixtures define the adoption baseline;
every later candidate must replay those same bytes before Wave moves its pin.

The full protocol and decisions are in
[`../specs/0001-wave-0.1-protocol.md`](../specs/0001-wave-0.1-protocol.md) and
[`../adr/0010-stage4-delta-and-inline-reply-atomicity.md`](../adr/0010-stage4-delta-and-inline-reply-atomicity.md),
[`../adr/0011-scoped-document-producers.md`](../adr/0011-scoped-document-producers.md).
The counter sentinel correction is recorded in
[`../adr/0012-producer-counter-exhaustion-sentinel.md`](../adr/0012-producer-counter-exhaustion-sentinel.md).
The binding definitions and canonical event/reader fixtures agree. T-407
routes the neutral `Document` through production before T-401/T-403 add delta
admission and live editing.

## Work order and release gates

1. **T-406:** complete. Protocol amendment, ADRs and independent fixtures pass.
2. **T-407:** complete. Production append, ingest, rebuild and playback route
   whole-body content through `Document`; old-log, two-cut history and two-client
   gates pass.
3. **T-408 (complete):** pin installed Core behind an adapter, prove literal readers,
   operation versions, old-log conversion, producer scope/counters and two
   independent consumers.
4. **T-401/T-403:** implement the production adapter and neutral edit path, including
   optimistic UI, host trial-apply, authorization, event append, relay, cache
   replay and typed outcomes.
5. **T-404:** persist `wpos2` thread positions and pin projection; test adjacent
   deletion, marker detachment, undo/redo, playback and reopen.
6. **T-409:** define and implement typed formatting in `Document`, with relative
   identity endpoints, overlap, insertion inheritance, serialization and
   replay. `block_span` offsets do not count as support.
7. **T-410/T-405:** prove delta-aware fallback before enabling writes, then run
   two real clients in both delivery orders, restart, playback, old/mixed logs,
   refusals, crashes, ACL and reply cases.

The event/version handshake must precede history access. A v1 client may read a
v1-representable stream only; after a v2 event it must receive either the tested
v2 fallback projection or a typed incompatibility result. `ReplaceBody` remains
available to compatible clients and conflicts when its expected revision is
stale. Stage 4 does not claim an offline outgoing queue or physical collection;
Stage 5 owns general crash-safe offline work. Wave never uses
`DocumentSession` as a second canonical log.
