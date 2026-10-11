# Wave integration feedback for collabtext maintainers

> **Answered and superseded for adoption candidate `collabtext-wave-core-2026-10-11`**
> (SHA `ffe9875ee35a525f422eff3c1aaee2841f55d962`, 0.2.0-alpha.3, manifest
> v15). The response is in the upstream
> [`wave-core-response.md`](../../../collabtext/.worktrees/reliability-v2/docs/handoff/wave-core-response.md),
> with its binding consumer contract in
> [`wave-core-adoption.md`](../../../collabtext/.worktrees/reliability-v2/docs/specs/wave-core-adoption.md).
> The questions below are retained as a dated record of the alpha.2 review; do
> not use their candidate claims or event-per-actor probe as current guidance.
>
> Answers: (1) **Supported:** public `TextMarker` insertion/removal/resolution
> and CTPT/2, with zero visible width, text range deletion preserving markers,
> and explicit identity removal detaching them. Duplicate insertion does not
> revive a removed marker; undoing removal restores the identity. (2)
> **Supported:** CTBO/0002 reader remains, with marker edits in CTBO/0003;
> CTPT/1 remains and CTPT/2 adds markers. These are format-reader promises,
> not ABI or cross-version generated-byte guarantees. The reader obligation
> starts at this adoption cut, not earlier experimental alpha stores. (3)
> **Supported:** compensation is published once as an ordinary operation;
> text facade exposes local history snapshot/restore and grouping APIs. Wave
> owns persisted local metadata and restores it after shared replay with
> allocation authority that cannot reuse identities. (4) **Supported:** use
> `ProjectionAllocator::create(scope, "wave/legacy-body", 1)` for a stable,
> versioned actor per conversation/block stream/epoch/adapter. Replay the full
> canonical prefix in order with the same edit shape and allocator starting at
> counter 1; observe incoming identities and check namespace collisions. Event
> IDs order/identify Wave transitions; they are not projection actors.
>
> Wave re-ran its relocated standalone consumer and EventStore probes against
> this exact tag. Both pass. The standalone trace covers marker codec, replay,
> zero-width preservation under whole-body text removal, detachment and
> compensating restoration. The EventStore fixture still does not drive the
> production document projector. Open Wave work remains: atomically project a
> first reply's marker and thread position; amend and fixture `block.apply_delta`
> admission/invertibility/replay; prove the durable CTBO/0002 reader with Wave's
> retained literal fixture; route production server/cache/rebuild/playback via
> `Document`; define host `ReplaceBody` conversion/conflicts, negotiation,
> formatting scope and fallback; and run the real-client stage-4 gate. The
> response and candidate alone do not authorize durable delta writes.

**Prepared:** 2026-10-11. **Candidate under test:**
`collabtext-adoption-2026-10-11`,
`0d21670896d02dda3dc44d18d37f9657935333ed` (`0.2.0-alpha.2`, capability
manifest v14). This is a ready-to-send technical handoff; it has not been sent.

## Decisions requested

Please answer each item as **supported by this candidate**, **planned** (with an
issue/branch and target candidate), or **not supported**. For a supported or
planned API, please name the installed public entry point and the test or
compatibility promise consumers may rely on. A short “not supported; use this
consumer-owned route” is useful too.

The reply-marker and archival-reader decisions block Wave's T-406 protocol
approval and stage-4 cutover. The identity question is part of the protocol
decision. Persistent undo-stack recovery is a separate consumer capability; it
should not be conflated with operation invertibility or block the initial
stage-4 switch if Wave can own that metadata.

## Consumer context

Wave is a Qt/C++ shared conversation with an append-only canonical event log.
The server authorizes and appends events; client caches and playback rebuild
disposable projections from those same events. A block is a paragraph. Thread
structure lives in a separate manifest, and one reply thread can be attached to
a position inside its anchor block. We are deliberately putting a neutral
`Document` seam on the production path before adding an engine adapter.

We tested the candidate through a relocated installed `CollabText::Core`
package, with no source/build-tree includes. The Wave-owned probe is
`tests/collabtext-adoption/`; its run and limits are in
`docs/reference-notes/reports/2026-10-11-collabtext-consumer-probe.md`.
It confirmed two fresh engines replay the same host-produced initial operation
and whole-body replacement to identical text; `A😀é` uses UTF-16 edit length 4
and UTF-8 scoped position offset 5 after the emoji; a CTPT boundary token
resolves after replay; and deleting a strict attachment's selected character
returns `detached`. The probe does not claim an EventStore migration, a durable
operation reader, or an invisible marker.

We then added a Wave-linked fixture that appends `block.insert` and
`block.replace_body` events to EventStore, closes and reopens it, and confirms
the event IDs and history hashes are unchanged. The test uses each stored
128-bit event ID as a deterministic projection actor, and two independent
translators generate each operation. The resulting bytes match; two fresh
engines replay them to the same body. This suggests Wave can reconstruct legacy
body projection transitions from canonical event IDs without rewriting old
event rows or storing collabtext operations inside them.

The test does not exercise the production projection. It directly reuses the
raw event ID as a Core operation actor, which is a probe technique, not a
proposed identity contract: it leaves the actor namespace, counter reservation,
and cross-version behavior unsettled. Wave's intended shape is a deterministic,
versioned, domain-separated projection identity derived from the conversation
and canonical event ID, mapped into Core's public actor identity and checked
for collisions. These operations would exist only in disposable replayable
projections; they would never be published as user-authored Wave operations.

Can the public Core API support independently generating identical projection
operations from this kind of derived identity without a durable device allocator?
If so, what actor/counter and stream-scope invariants must Wave preserve? If not,
what public API or supported conversion should Wave use to replay accepted
whole-body replacements deterministically? Must Wave version and retain this
legacy projection adapter per engine format, or can Core state a cross-version
determinism/reader contract for these derived operations?

## Reproduction in the Wave checkout

Use an installation built from the exact candidate SHA above, relocated away
from its build tree so no source or build tree can satisfy includes or links.
Set `CT_PREFIX` to that relocated installation:

```sh
CT_PREFIX=/path/to/relocated/collabtext-prefix
cmake -S tests/collabtext-adoption -B /tmp/wave-ct-probe \
  -DCMAKE_PREFIX_PATH="$CT_PREFIX" -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wave-ct-probe -j 10
ctest --test-dir /tmp/wave-ct-probe --output-on-failure

cmake -S . -B /tmp/wave-t406-probe -DWAVE_DEV_BUILD=ON -DBUILD_TESTING=ON \
  -DWAVE_ENABLE_COLLABTEXT_ADOPTION_PROBES=ON \
  -DCMAKE_PREFIX_PATH="$CT_PREFIX" -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wave-t406-probe --target tst_collabtext_adoption -j 10
ctest --test-dir /tmp/wave-t406-probe -R '^tst_collabtext_adoption$' --output-on-failure
```

The Wave-linked test is
`CollabTextAdoptionTest::canonicalEventIdsDriveDeterministicLegacyProjection`;
it verifies reopened EventStore IDs/hashes and independent deterministic legacy
translation. It does not cover the production projection, marker semantics, or
cross-version CTBO reading. The exact prefix and prior results are in the
consumer probe report linked above.

## Questions and requests

### 1. Can Core represent a persistent zero-width item in the text sequence?

Wave's reply address is a typed void identity inside a block. The thread remains
in the manifest. Editing beside the identity must preserve it; a range deletion
of that identity makes the reply `Detached`, while an insertion before it moves
the resolved location. It must not be an ordinary Unicode scalar, be exposed to
caret/selection offsets, or be confused with a strict attachment to the
preceding/following character.

The installed public API currently exposes text insert/remove/replace and
`TextBoundary`/`TextAttachment` position queries. `attachment_at()` selects an
existing character, and the consumer probe confirmed removing that character
detaches the token. We found no public typed-item insertion/removal operation in
the v14 installed headers.

Does this candidate support the required semantics through any public API? If
not, would you accept an additive typed inline-item capability with these
properties as a consumer requirement for a future candidate?

- A local operation inserts a marker at a text boundary and returns both the
  opaque marker identity and the operation to publish. The marker is part of the
  same ordered sequence as text, but contributes zero to UTF-16 and UTF-8 text
  offsets and cannot be edited as a character.
- A matching operation removes that marker identity. Marker removal replicates
  and replays like text edits; deleting nearby text does not remove the marker.
- A scoped typed position can be stored as CTPT and resolves to its current text
  boundary after concurrent edits/reopen. If the marker itself was removed,
  resolution reports `detached` without a fallback offset; reinserting/replaying
  the original operation can restore the original identity.
- Operations use the normal checked codec, identity allocator, causal apply
  outcomes and convergence rules. Consumers never inspect operation payloads or
  tree layout.

The Wave acceptance trace is: insert text `ab`; insert a marker between `a` and
`b`; remove the adjacent text ranges on either side while the marker remains
resolved; insert text before it on a peer and observe the same marker at its
shifted offset; delete the marker's identity and observe `detached`; persist the
original token, reopen by replaying operations, and resolve or detach according
to the replayed prefix. Include two delivery orders and Unicode text around the
marker. The adjacent-range checks specify Core sequence semantics; Wave's editor
maps Backspace and forward-delete to those operations.

This is the largest integration blocker because ADR 0009 requires the marker and
the first reply's manifest thread placement to become visible atomically in one
accepted Wave event. Wave can package the marker operation and thread creation
in one event only if Core exposes a replayable marker operation that participates
in the ordinary operation stream.

### 2. What reader promise can Wave rely on for CTBO/0002?

The handoff says CTPT/1 has a supported-reader obligation, while CTBO/0002 is
checked alpha interchange without the same storage promise. Wave's canonical
events must remain readable after library upgrades, and old event bytes and
history hashes cannot be rewritten.

The handoff says there is no such promise today, so Wave will not assume one.
Can collabtext commit to reading CTBO/0002 for as long as consumers may retain
those durable bytes, with retained goldens and an installed old-format reader
test? If not, can it expose a versioned reader/migration interface that lets a
consumer retain old readers while writing a newer format, with a deprecation
window long enough to migrate? We do not need operation payload access. We need
a supported way to decode a recorded operation into the opaque public operation
value accepted by `apply_remote`/`apply_ops` after the producer library changes.

The consumer acceptance trace is: record literal CTBO/0002 bytes and expected
visible text; install a newer package; decode/apply the old bytes into a fresh
engine; verify exact visible output and unchanged Wave event IDs/history hashes.
Unknown versions must fail with a typed unsupported-version result while
preserving the original bytes for diagnosis/recovery.

If this remains consumer-owned, Wave will retain and test a compatibility reader
for every operation version before enabling durable deltas. Please confirm
whether the public API supports that route across a package upgrade; pinning a
library SHA alone is not a long-term archive reader.

The synthetic legacy-conversion result may keep old Wave events readable without
requiring them to contain CTBO bytes. It does not cover new `block.apply_delta`
events: those carry opaque engine operations and still need a reader promise or
a Wave-retained compatibility reader.

### 3. What is the supported composition for undo?

The Core `CrdtEngine` exposes checked undo/redo operations, but its operation
stream alone does not restore local undo grouping/cursor after reopen, and the
installed text facade has no public history snapshot/restore API. `DocumentSession`
has recovery and persistent undo, but it also owns a file-backed stream; using it
as Wave's second canonical log would violate Wave's ownership model. Wave can
persist its own local metadata if the engine gives it a stable public contract.

For stage 4, Wave needs accepted text operations to have a specified
invertibility/compensation behavior and needs to publish each undo/redo result
once as an ordinary new operation. Wave can own the local undo grouping and its
durable metadata; it does not require Core to own a second persistent history
log. Is that composition supported using the current public API? Please identify
the APIs and invariants for producing and applying compensating operations, or
the missing primitive if it is not possible.

Separately, the installed text facade has no public undo-history snapshot API.
Would a future Core snapshot/restore API be useful and supportable, or should
consumers always persist bounded undo metadata themselves? This affects
cross-restart local undo recovery, not the shared operation replay contract; Wave
will keep that recovery separate from stage-4 acceptance unless Core semantics
make consumer-owned metadata impossible.

The acceptance trace for the shared contract is: make a local edit, publish its
operation once, produce and publish its compensating operation once, then replay
both operations on fresh replicas to the same visible result. If a consumer-owned
undo record is restored across restart, repeating undo/redo must not reuse an
operation identity.

## Integration boundaries Wave will keep

- Wave owns authorization, canonical conversation sequencing, log transactions,
  producer persistence, retry envelopes, reply/thread atomicity and pin events.
- Core remains behind Wave's adapter. No private `Buffer`/tree/layout includes;
  no `DocumentSession` file log as a second conversation authority.
- Core text mutations take UTF-16 code-unit offsets. Scoped position queries use
  UTF-8 byte offsets at Unicode scalar boundaries. Wave will centralize checked
  conversions and will not normalize text implicitly.
- A deferred or rejected remote operation will not be acknowledged as an
  accepted Wave event. Wave will select either returned local operations or the
  local-op callback as the sole publication source.
- Physical collection, log pruning and epoch retirement stay disabled during
  initial adoption.

These questions are about capabilities the consumer needs to integrate safely;
they are not requests for a broad performance rewrite. We can share exact
reproductions and run any proposed additive API against the Wave-owned consumer
probe before changing the adoption pin.

For a proposed API change, please include the candidate commit/package and the
smallest public-header test Wave should add. Wave will then rerun the existing
installed consumer and EventStore probes against that exact candidate; it will
not move the current adoption tag or treat an upstream-shaped fixture as
consumer acceptance.
