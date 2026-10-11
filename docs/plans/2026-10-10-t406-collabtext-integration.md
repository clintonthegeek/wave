# Stage 4 — integrate shared text without changing what a wave is

**Date:** 2026-10-10; adoption reviews 2026-10-11. **Status:** T-406 in progress; this plan does not itself accept durable deltas.
**Current consumer candidate:** `collabtext-wave-core-2026-10-11`, resolved to
`ffe9875ee35a525f422eff3c1aaee2841f55d962` (package 0.2.0-alpha.3, manifest
v15). The `collabtext-adoption-2026-10-11` pin remains historical T-305
evidence. **Binds:** ADRs 0005,
0006, 0008 and 0009; Wave 0.1 protocol §4, §5, §7, §9 and §10; evolution path §2.
The [dated appraisal](../reference-notes/reports/2026-10-10-collabtext-appraisal.md)
holds the evidence. This plan is the how; T-406 must amend the binding protocol
and record any new model decision in an ADR before code depends on it.

## Position in the project

Stages 0–3 passed their gates. Begin consumer adoption now with T-305's
isolated installed-package harness, then carry the candidate through the actual
Wave projection and editor paths. The production switch remains stage 4, after
T-406's model/spec decisions and the reader, migration and real-client gates.
The draft channel stays ephemeral after stage 4; durable edits alone change
history, unread and playback. The [adoption review](2026-10-11-collabtext-consumer-adoption.md)
records the delivered baseline, consumer obligations and upstream merge boundary.

During the transition, a legacy editor may still send previews followed by a
`ReplaceBody`; a CRDT editor must withdraw or supersede its preview when accepted
deltas render, so the remote pane never shows the same text twice. Presence and
provisional cursors remain ephemeral. Neither a preview nor its disappearance
advances unread state or the playback sequence.

The candidate now supplies a relocated installed `CollabText::Core` target,
checked `CTPT/1` tokens, typed text apply outcomes, scoped positions, external
pin projection, deterministic concurrent insertion tests and recovery tests.
Its `DocumentSession` and file transport are reference compositions, not Wave's
canonical store or `WaveTransport`. `IdList` is unnecessary for Wave's manifest
(ADR 0006). Formatting remains Wave's responsibility. Certified collection and
checkpoints exist in source, but their complete
provider construction surface is not installed. Wave leaves collection, log
pruning and epoch retirement disabled through initial adoption and stages 4–5.

## The actual boundary to repair first

Today `Document`/`WholeDocumentDocument` appear only in tests. Production
`ConversationProjection::fold` writes `BlockProjection::body` as a `QString` and
`StoreConversationSource` reads that projection. Simply linking collabtext and
implementing another `Document` would leave the real app on the old path.

T-407 makes document application part of the production projection pipeline,
using `WholeDocumentDocument` first. The canonical event row remains the source
of truth, and a materialized body remains a disposable read value. The same
event-to-document path must run on server admission, client cache ingestion,
startup rebuild and isolated playback. Keep the pure structural reducer's
determinism: do not let it obtain a clock, allocator or network dependency.
The implementation may use a separate document projector beside that reducer,
but a read may be published only after both projections reach the same accepted
Wave sequence. A throwaway historical projection must never mint engine IDs.

```text
local editor -> neutral Document edit -> optimistic overlay -> WaveTransport
                                                    |
server ACL + trial document apply -> EventStore canonical event -> committed seq
                                                    |
client LogCache ingest -> structural + document projection -> ConversationSource
                                                    |
                         same read path at head and at playback cut
```

The diagram is an ownership map, not an authorization shortcut. The server
checks membership and admission before append; the client cache only reproduces
accepted bytes. `waveshell` remains linked to `Wave::Core`, never `Wave::Store`
or collabtext. Engine types live in one adapter target behind neutral headers.

## Binding choices T-406 must settle

1. **Delta event and codec.** Amend the closed eight-operation set with a
   versioned `block.apply_delta`. Specify exact payload, maximum bytes, block
   and stream scope, actor/device identity, causal prerequisites, revision and
   contributor effects, idempotency, rejection and invertibility. A decoder
   accepting bytes is not authorization or proof they can apply. The host must
   trial-apply all siblings before an all-or-nothing batch commit; a deferred or
   rejected engine outcome cannot be recorded as an accepted state change.
   Accepted events retain their exact canonical bytes and hash chain.
2. **Durable reader obligation.** The current candidate retains CTBO/0002
   decoding and adds CTBO/0003 for markers; CTPT/1 remains and CTPT/2 adds
   marker tokens. Its retained reader obligations start with this adoption cut,
   not earlier experimental alpha stores. They preserve operation identity,
   dependencies and apply meaning, but do not promise ABI stability or
   deterministic newly generated bytes across versions. Wave must keep literal
   CTBO/0002 and CTBO/0003 fixtures and verify upgrade decoding before durable
   writes. Unknown future versions fail closed; old accepted rows are never
   rewritten.
3. **Legacy history and `ReplaceBody`.** Replay existing `block.insert` and
   `block.replace_body` events into deterministic engine state on two fresh
   replicas, with no device-local minting, preserving visible bodies and hashes.
   Define host-only conversion of an accepted coarse replacement into exactly
   one replayable engine transition. Keep its `expected_revision` precondition;
   say which concurrent deltas make replacement a conflict. Independently
   converting the same string on each replica is not a convergence test.
   An opt-in Wave-linked T-406 test appends `block.insert` and
   `block.replace_body` to EventStore, closes/reopens it, and verifies event IDs
   and history hashes. The current fixture uses the candidate's
   `ProjectionAllocator` with a stable `wave/legacy-body` adapter identity.
   Independent translators replay the complete canonical prefix from counter 1
   and generate identical operation bytes. Never derive actors from event IDs
   or use one actor per event. The fixture does not use the production fold;
   Wave must version its translator, check actor namespace collisions and keep
   it disjoint from device writers. This may keep legacy events free of
   collabtext bytes, but does not remove the reader obligation for new delta rows.
4. **Device and stream identity.** Keep Wave's authenticated user distinct from
   a persistent collabtext producer actor. Bind each text stream to conversation
   plus block and an explicit epoch; never derive a device identity from a user
   name or truncate a block UUID. Reserve counters durably before issuing local
   operations, even before stage 5's general outgoing queue. The Wave envelope
   validates scope and authorship; a CRDT operation's internal identity is not
   a permission grant. Define how one actor's counter survives restart and how
   an old client negotiates its supported operation versions.
5. **Reply marker.** ADR 0009 requires a typed void identity *inside* block
   content. The current candidate supplies public `TextMarker` insertion,
   explicit identity removal and resolution APIs; text range removal preserves
   markers, while marker removal detaches them. CTPT/2 stores the token and
   CTBO/0003 stores marker edits. Wave's installed public-API probe covers
   Unicode, replay, whole-body text removal, detachment and compensation
   restoring the same identity. This settles the engine representation; Wave
   still must specify how its first reply event atomically carries the marker
   operation and thread position, then prove production projection and pin
   replay. Do not substitute a caret boundary or adjacent character.
   Today's `InsertBlock` has `anchor_block_id` but no anchor `Position`, and
   `ThreadProjection` stores no position. Specify how the *first* reply event
   atomically carries both its new block and the anchor-block marker update,
   where the thread's position projects, and how old null-position threads
   migrate. ADR 0009 forbids a second, independently committed marker event.
   The T-305 installed consumer confirmed that `TextAttachment` selects an
   existing character and detaches when that character is removed; it cannot
   stand in for the required independent void identity. The concrete public API
   question and acceptance trace are in
   [`collabtext maintainer feedback`](../handoff/collabtext-integration-feedback.md).
6. **Pin lifecycle.** A non-null reply token is canonical Wave data. Derive its
   pin registration from the accepted first-reply event, with a stable reference
   ID and a contiguous per-stream pin projection frontier derived from Wave's
   canonical sequence. Do not append a second independent pin log. Restart
   replays those events before any future collector can run. Block tombstoning
   does not release a live reply pin; attachment loss keeps the original token
   for playback. Today's protocol has no thread deletion, so it has no release
   event. A future release needs a spec entry and a fresh reference ID on
   restoration. While collection is disabled, prove the lifecycle without
   claiming bounded memory.
7. **Formatting and fallback.** Specify typed span operations, endpoint
   affinity, overlap, insertion inheritance, deletion and undo before writing
   formatting code. There is no writer for `block_span` yet. Provide a
   delta-aware body reader after deployment so a deployment fallback can still
   display every accepted event; falling back to pre-delta
   `WholeDocumentDocument` alone would mark valid history unreadable.

8. **Undo capability.** Core operation replay does not restore the local text
   undo cursor/grouping. The current candidate exposes bounded text-history
   snapshot/restore, coalescing, grouping and retirement acknowledgment APIs.
   T-406 must specify compensating Wave events and the metadata needed for undo;
   Wave persists its own local metadata and restores it only after shared replay,
   without restoring authority to reuse identities.
   Do not replace the canonical log with `DocumentSession` to obtain its undo.
   Any deferral of persistent local undo must be explicit in the stage-5 spec
   and gate; it cannot remove stage-4 inverse/restoration obligations.
   The installed consumer API gap and desired recovery trace are recorded in
   the maintainer feedback handoff.

The protocol amendment must give the new operation an explicit invertibility
verdict. For an accepted delta, a user undo should normally append a compensating
delta based on retained identities, not erase or reverse a canonical event row.
Playback rebuilds a prefix; it is not an inverse operation. T-406 must spell out
what happens when an undo prerequisite has been retired or changed.


## Work order and observable gates

| Order | Task | Result and gate |
|---|---|---|
| 0 | T-303, T-304, stage-3 gate | Remote draft visible; pause commits one ordinary `ReplaceBody`; two real clients, no draft event. |
| 1 | T-305 — complete | The original probe is recorded in ADR 0005 and `docs/reference-notes/reports/2026-10-11-collabtext-consumer-probe.md`. The answered candidate and Wave marker/EventStore probes are in `docs/reference-notes/reports/2026-10-11-collabtext-wave-core-response.md`; production projection and protocol gates remain open. |
| 2 | T-406 | Protocol, ADR and fixtures decide the eight items above, including a downgrade reader. No delta event or engine type enters production first. |
| 3 | T-407 | Put the existing `Document` into real append/ingest/rebuild/playback paths while still using whole-body documents. Two-cut replay and the real two-client gate must behave as before. |
| 4 | T-408 | Package a pinned installed Core dependency, prove the codec reader obligation, old-log seeds, counter durability and independent consumer compilation. No internal `src/crdt` includes. |
| 5 | T-401, T-403 | Add the CRDT adapter and neutral edit-session API; admit and relay deltas through the existing Wave log/transport/cache, with optimistic rendering and typed failure handling. Structural order stays in the manifest. |
| 6 | T-404 | Add the proven void marker and Wave position wrapper, pin replay and four-way resolution (`ResolvedOffset`, `Detached`, `Stale`, `Gone`). Test Unicode offset conversion and undo/restoration. |
| 7 | T-409 | Implement typed formatting only after its separate spec entry; keep plain-text clients readable. If deferred, say so in the stage-4 gate rather than implying a column is a feature. |
| 8 | T-410, T-405 | Deliver the compatibility reader, then run simultaneous same-block edits, old/new client and old-log replay, two-client UI, restart, playback, rejection, crash-prefix and authorization gates. |

T-408's reader and identity proof can begin in an isolated harness before T-407
finishes, but production cutover follows the order above. T-404 may need a
collabtext capability; if so, keep the stage-3 whole-block reply path working
while that capability is built and re-probed. Do not replace ADR 0009 with a
neighbour offset to make a schedule.

## Stage 4 release and stage 5 handoff

First deploy the reader and operation-version negotiation, then enable writing
deltas only for compatible clients. Keep whole-body `ReplaceBody` available;
make its conflict behavior explicit. A rollback after delta history exists uses
the delta-aware reader or an explicit export, never a pre-delta binary asked to
guess at unknown events. Test both migration directions before enabling writes.

Stage 4's success is two online clients editing the same paragraph at once,
with both edits surviving in both delivery orders and after restart. It must
also keep existing replies, history hashes, unread state and playback correct.
Stage 5 then adds the general recoverable outgoing queue, offline editing and
reconnect merge. The stage-4 counter reservation and optimistic overlay are
prerequisites, but they do not by themselves claim local-first durability.
Wave may study collabtext's `DocumentSession` recovery tests; it cannot install
that session's file log as a second canonical conversation log.

Physical CRDT reclamation is a later, independent gate. The candidate's
certificate model and pin registry are useful inputs, but source implementation
is not an installed, Wave-certified provider service. With no collector enabled,
correctness takes precedence over a memory
bound. Before ever enabling collection, test the exact Wave pin frontier,
historical replay archive, epoch transitions, offline devices and undo obligations
against the then-current engine implementation.

Stage 6 gives a private sub-conversation its own ACL-protected canonical log;
its text streams and pin frontier must be scoped to that log, and the parent
anchor cannot grant access. Stage 7 retains one home host that admits deltas
and assigns Wave sequence numbers; federation relays the host's accepted
canonical bytes and invalidation hints, not independent CRDT authority. Stage
8's attachments and gadgets remain typed document nodes, which is another
reason the stage-4 marker must not be an unescaped text convention.
