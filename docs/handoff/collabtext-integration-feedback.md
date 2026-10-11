# Wave integration feedback for collabtext maintainers

**Prepared:** 2026-10-11. **Candidate under test:**
`collabtext-adoption-2026-10-11`,
`0d21670896d02dda3dc44d18d37f9657935333ed` (`0.2.0-alpha.2`, capability
manifest v14). This is a ready-to-send technical handoff; it has not been sent.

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

We strengthened the old-body experiment by having two independent translators
generate the operation for the same initial-body event, then replay that prefix
and independently generate the same whole-body replacement. With a fixed
deterministic producer identity per event, the candidate produced identical
operation bytes, and two additional fresh consumers replayed the result. This
suggests Wave can reconstruct legacy `block.insert` and `block.replace_body`
projection transitions from canonical event IDs without rewriting those event
rows or storing collabtext operations inside old Wave events. The probe used
synthetic event identities and did not yet exercise Wave's actual canonical
event codec or ID-to-actor derivation.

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

Would you consider a public typed inline-item capability with these properties?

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
`b`; backspace and forward-delete beside it while it remains resolved; insert
text before it on a peer and observe the same marker at its shifted offset;
delete the marker's identity and observe `detached`; persist the original token,
reopen by replaying operations, and resolve or detach according to the replayed
prefix. Include two delivery orders and Unicode text around the marker.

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

Can collabtext either commit to reading CTBO/0002 indefinitely (including
goldens and an installed old-format reader test), or expose a versioned reader
registry/migration interface that lets a consumer retain old readers while
writing a newer format? We do not need operation payload access. We need a
supported way to decode a recorded operation into the opaque public operation
value accepted by `apply_remote`/`apply_ops` after the producer library changes.

The consumer acceptance trace is: record literal CTBO/0002 bytes and expected
visible text; install a newer package; decode/apply the old bytes into a fresh
engine; verify exact visible output and unchanged Wave event IDs/history hashes.
Unknown versions must fail with a typed unsupported-version result while
preserving the original bytes for diagnosis/recovery.

If this promise stays consumer-owned, we will retain and test a Wave compatibility
reader per written operation version before enabling durable deltas. Pinning a
library SHA alone is not a long-term archive reader.

The synthetic legacy-conversion result may keep old Wave events readable without
requiring them to contain CTBO bytes. It does not cover new `block.apply_delta`
events: those carry opaque engine operations and still need a reader promise or
a Wave-retained compatibility reader.

### 3. Is deterministic projection identity a supported Core composition?

Our strengthened probe generated each legacy body transition independently on
two engines. Each translator used the same deterministic synthetic producer
identity for that Wave event, replayed the prior event operations, and produced
the same CTBO bytes for the replacement. This suggests a migration path where
Wave derives a projection-only producer identity from each canonical event ID
and applies the generated transition in the disposable document projection.
Existing `block.insert`/`block.replace_body` event rows would remain byte-for-byte
unchanged, and those historical events would not need to embed collabtext bytes.
The production event-ID derivation, collision/domain separation, concurrency
rules, and cross-version position stability are not tested yet.

Does this composition fit Core's identity and allocator model? In particular,
are deterministic per-event producer identities suitable for operations that
are generated independently during replay and never published as new authored
operations? If so, what invariants should a consumer preserve around stream
scope, counter ranges and identity collision handling? If not, what public API
should a consumer use to deterministically translate an accepted whole-body
replacement?

### 4. Is there a supported Core API for persistent local undo history?

The Core `CrdtEngine` exposes checked undo/redo operations, but its operation
stream alone does not restore local undo grouping/cursor after reopen, and the
installed text facade has no public history snapshot/restore API. `DocumentSession`
has recovery and persistent undo, but it also owns a file-backed stream; using it
as Wave's second canonical log would violate Wave's ownership model. Wave can
persist its own local metadata if the engine gives it a stable public contract.

Would you consider a versioned Core history snapshot/restore surface (or another
public way to persist and restore the bounded local undo state) that remains
separate from shared operation replay? The desired test is local edit, save
consumer-owned state, close, reconstruct shared history in a fresh engine,
restore undo state, undo/redo, publish each resulting operation once, then
reopen again and verify no operation identity is reused. If the intended route is
different, guidance on composing Core with consumer-owned persistence would be
helpful.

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
