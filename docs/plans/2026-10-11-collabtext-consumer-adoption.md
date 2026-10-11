# collabtext consumer adoption in Wave

**Date:** 2026-10-11. **Task:** T-905 planning review; implementation remains
T-305 and stage 4. **Authority:** ADRs 0005, 0006 and 0009 and evolution §2.
This records an adoption route, not an engine acceptance verdict.

## Delivered baseline and evidence

Read `docs/handoff/consumer-adoption.md` in the clean local worktree
`/home/clinton/dev/collabtext/.worktrees/reliability-v2` (the requested
`~/collabtext` path was absent). The annotated local tag
`collabtext-adoption-2026-10-11` resolves to
`0d21670896d02dda3dc44d18d37f9657935333ed`; the handoff identifies its parent
implementation as `20fdbb2e6354b44bfa0e8e00c8dec6af19dcbaff`.
Package `0.2.0-alpha.2` alone is not a dependency pin. Capability manifest v14
and the handoff agree that the C++ API/ABI is alpha and operation storage lacks
the supported-reader obligation of `CTPT/1`. No new engine tests were run in
this documentation review; the October 10 appraisal remains dated evidence.

Production inspection confirms `ConversationProjection::fold` still assigns
QString bodies directly and `StoreConversationSource` reads those projections.
T-407 is necessary; implementing an unused `Document` adapter would not switch
Wave. The old plan's “stage 3 is open” and “collection is not implemented”
claims were stale: stage 3 passed, and source collection exists, with incomplete
installed provider construction. Neither change waives Wave's own gates.

## When to switch

Start adoption now, using T-305 to expose consumer blockers against the pinned
installed package. Do not wait for an upstream performance overhaul or master
merge. Next specify the compatibility contract (T-406), route whole-body replay
through `Document` (T-407), and prove packaging/readers/identity (T-408). Then
implement the adapter and real editor path (T-401/T-403), marker and formatting
(T-404/T-409), and fallback/release gates (T-410/T-405).

Deliver readers and version negotiation before enabling delta writes. Both
real clients must pass concurrent same-block edits, restart, historical cuts,
old-log/mixed-log replay, refusals and fallback. This remains a stage-4 switch;
stage 5 supplies the general crash-safe offline outgoing queue. Keep existing
whole-body editing usable during adoption. No task is completed by this review
except the documentation review itself.

The existing stage order still serves the product. No new model ADR is needed
for this planning update; T-406 must record its actual model decisions before
code depends on them. Preserve the marker and formatting obligations rather
than silently narrowing the stage-4 gate to make adoption appear complete.

## Wave's intended consumer contract

- **Installed component:** `find_package(collabtext CONFIG REQUIRED COMPONENTS core)`
  and `CollabText::Core` in a Wave-owned adapter target. No private headers,
  FileTransport, Qt engine binding, or IdList dependency is required. Structural
  order remains Wave's manifest. Pin the exact SHA and record the full package
  label; publish/obtain a reproducible package separately from a local tag.
- **Persistence owner:** Wave's canonical EventStore and transaction/recovery
  rules. Core is a disposable projection. Wave owns durable device allocation,
  operation envelopes, submission retry, undo metadata and pin projection.
  `DocumentSession` is useful reference material, not a second authoritative log.
- **Coordinates:** Qt/editor and Core text mutations use UTF-16 units; scoped
  position queries/resolution use UTF-8 bytes at scalar boundaries. Centralize
  checked conversion against the current editor revision, reject scalar splits,
  and retain exact valid text. `A😀é` has end offsets 4 and 7 respectively.
- **References:** flexible caret boundaries and strict reply identities have
  different semantics. Choose and test caret/selection affinity in T-406.
  ADR 0009 requires an invisible marker, not attachment to an adjacent character.
  Preserve binary CTPT tokens losslessly with matching scope/kind; loss keeps
  the original token and thread. Creation and pin registration derive atomically
  from the accepted first-reply event. Tombstoning does not release the pin.
- **Initial lifecycle:** one explicit epoch; retain accepted operation history.
  Disable physical GC, log pruning and epoch/device retirement. Rebuild fresh
  engines from accepted history; `discard_local_view()` is not a replay reset.
- **Publication and callbacks:** select returned local operations or local-op
  callbacks as the single publication source. Use one owner thread, retain RAII
  subscriptions and avoid mutation during synchronous callbacks. Coalesce
  invalidations after a batch, including drained deferred operations; suppress
  editor feedback during remote rendering.

These are intended choices for the integration record, not claims that the
implementation already meets them. T-406 settles remaining exact semantics.

## Remaining blockers after the answered candidate

The 0.2.0-alpha.3 response resolves the API capability questions below; Wave's
consumer evidence and protocol work remain its responsibility. See the exact
candidate, test commands and limits in
[`../reference-notes/reports/2026-10-11-collabtext-wave-core-response.md`](../reference-notes/reports/2026-10-11-collabtext-wave-core-response.md).

1. **First reply transaction:** public `TextMarker` covers typed identity,
   invisible width, detachment and compensation. Wave must specify and test one
   accepted event that atomically creates the marker and its thread position,
   then derive the durable pin projection from that event. The current probe is
   an installed Core trace, not production reply-path evidence.
2. **Archival operations:** the candidate retains CTBO/0002 and adds CTBO/0003;
   Wave now has a literal CTBO/0002 insert/compensation fixture and typed
   unknown-version refusal. It still needs CTBO/0003 archive coverage and an
   literal reader fixtures for every format Wave writes, rerun against each
   replacement candidate before moving the pin. The reader obligation starts at
   this candidate; pre-adoption alpha stores have no migration guarantee, and
   the package has no ABI stability promise. Never recreate populated CRDT state
   from visible strings.
3. **Legacy replay/replacement:** the public `ProjectionAllocator` and its
   versioned scope/adapter derivation settle projection identity. Wave must
   version the edit-shape translator, check namespace collisions, keep it
   disjoint from device writers, and define the host's `ReplaceBody` conversion
   and concurrent-delta conflict policy. Do not use event IDs as actors.
4. **Undo:** Core supplies compensation and bounded local history snapshot,
   restore, grouping and retirement APIs. Wave specifies the shared compensating
   event, persists local history metadata, restores it after shared replay and
   proves identity allocation cannot be reused. Stage-4 invertibility and
   restoration remain distinct from stage-5 crash-safe local recovery.
5. **Protocol and cutover:** amend `block.apply_delta` validation, authorization,
   size bounds, causal/apply outcomes, event atomicity, replay and explicit
   invertibility. Define version negotiation, post-delta fallback and formatting
   scope or explicitly defer formatting while updating the gate. No durable
   delta write begins before these and the real-client stage-4 gate pass.
5. **Admission/recovery:** validate authenticated user, producer, stream and
   epoch before trial apply. Deferred/rejected inputs never become accepted Wave
   events. Cover duplicates, reordered dependencies, resource limits, failed or
   uncertain append and durable counter reservation without identity reuse.

For each blocker record the exact pinned fixture/command, result and owning
task. T-305 is complete with the limited Wave-specific verdict in
`docs/reference-notes/reports/2026-10-11-collabtext-consumer-probe.md`; an
upstream package smoke still cannot replace EventStore evidence. The prepared
maintainer feedback at `docs/handoff/collabtext-integration-feedback.md`
translates the concrete marker, reader and undo gaps into testable API questions.
T-406 closed after those protocol and capability decisions became binding and
the mixed-history event/reader fixtures passed. T-407 now routes production body
projection through `Document`. T-408 completed the installed package, retained
reader and durable identity evidence; the acceptance list below now governs
host admission, reply markers and real-client cutover in T-403/T-404/T-405.
T-401 has since wired the installed adapter through EventStore, cache and playback.

## Consumer evidence and upstream coordination

Wave's adoption report must record the tested dependency SHA, relocated package,
compiler/configuration, nonempty test selection, enabled lifecycle features,
persistence owner, coordinates and reference policy. Compile without source
include paths. Exercise actual server/cache/playback and GUI routes, including
Unicode, concurrent typing/paste, callback feedback, unknown block/scope,
original-token reopen, corrupt input, durable write failures and promised undo.
Record editing latency, history growth, many-reference resolution and reopen
cost against an explicit workload; T-902's current-application dogfood session
provides a useful baseline. A measured workload failure needs resolution or an
explicit accepted limit, not a speculative performance rewrite.

Upstream's merge gate requires Wave and Markoff to pass against the SAME final
candidate SHA. If fixes move the baseline, use a new annotated candidate tag
and retest; do not move the starting tag. Wave records its evidence here;
Markoff's results cannot be inferred from Wave or upstream-shaped fixtures.
Upstream merge needs the user's explicit instruction and publication is separate.
This review neither merges nor sends messages to another repository. After an
upstream merge, pin and validate the resulting master commit/integration tag.
