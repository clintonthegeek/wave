# After shared text: stages 5–8

**Status:** direction and decision gates, not permission to skip stages 3–4.
The [roadmap](../../ROADMAP.md) fixes the order and user-visible gates;
[`TASKLIST.md`](../../TASKLIST.md) owns task status. This page keeps later
work executable without pretending that interfaces, event payloads or security
contracts have already been decided. Each stage starts with the named contract
task. A later agent writes the binding ADR/spec and a task plan before coding
new operations, tables, wire messages or published interfaces.

## Stage 5: local-first after an online CRDT gate

**Entry:** stage 4 passed with stable durable delta bytes, producer identity,
host admission and a fallback reader. The server log stays canonical. A local
snapshot is a replay cache, and an outgoing operation is a pending request
until the home host accepts it; do not present a queued item as an accepted
Wave event with a fabricated global sequence.

**T-500 decision:** see [ADR 0016](../adr/0016-offline-queue-and-snapshot-frontier.md)
and protocol §7.4 / storage §11. The queue is ordered by durable batch, while
each batch contains ordered operations and keeps the same `batch_id` forever.
Accepted-prefix snapshots are validated against `(seq, history_hash)`; pending
operations are replayed as a separate optimistic overlay. Producer reservations
commit before operation generation. Membership is always rechecked by the host.
Catch-up precedes uploads; host receipts settle the exact batch, independent of
ack arrival order. Rejected/refused work is removed from the shared optimistic
view and retained locally as a visible conflict/draft until the user discards or
edits it into a new batch. Offline edits never grant continuing membership.

There is no installed population or user data to migrate. The alpha `outgoing`
and `local_snapshot` layouts are disposable and may be replaced in T-501/502;
do not add compatibility migrations for them. Server canonical history and
accepted event ids remain immutable. The only unbounded retry state for now is
the server's applied-batch receipt: it is retained indefinitely so a restored
device can retry an old batch without duplicate effects. Add explicit quotas
for local pending bytes/batches and fail closed with the draft preserved when
the quota is reached; do not silently drop queued work. Revisit receipt
compaction only with a protocol that proves no client can retry a compacted id.

**T-500 executable fixture map:** existing tests already execute the producer
reservation failure/restart boundary (`documentProducerReservationsAreScopedDurableAndMonotonic`,
`producerCounterExhaustionUsesThePinnedSentinel`) and duplicate host delivery
(`repeatedBatchIdIsIdempotent`, plus batch-id reuse with changed contents).
T-501 adds snapshot corruption/frontier fixtures; T-502 adds queue commit/crash
and duplicate-ack fixtures; T-503 adds catch-up-before-upload and reordered-ack
fixtures; T-505 adds revoked-membership and two-offline-writer process-restart
fixtures. These are named gates, not permission to mark T-500 complete before
the binding decisions and existing fixtures pass.

**Build order:** T-501 snapshot/replay cut, T-502 durable queue and optimistic
overlay, T-504 offline open from cache, T-503 reconnect/catch-up/upload/merge,
then T-505 interruption gate. Test an edit before and after queue transaction
commit, a crash between send and ack, duplicate delivery, a server rejection,
a missing event gap, membership revocation, and two offline devices editing one
block. Restart each side from disk and compare host log plus both visible
documents.
The gate is a real client continuing to edit with the network down and
converging after reconnection without losing accepted or pending work.

**Stage 5 passed 2026-10-13.** T-501–T-505 now cover verified snapshots,
durable batches, cache-only open, catch-up-before-retry, lost acknowledgements,
queue commit recovery, revocation, terminal outcomes and two offline writers.
The complete dev suite passes 17/17 and the release build passes; see the
[T-505 interruption evidence](2026-10-12-t505-interruption-tests.md).

## Stage 6: private sub-conversations as separate objects

**Entry:** stage 5 can persist and resynchronize independent conversations.
ADR 0001 already reserves stage 6 for this split. A private reply has its own
identity, participant set and canonical log; the parent holds an anchor to it,
not its hidden content.

**T-600 contract:** [ADR 0018](../adr/0018-private-subconversations-are-independent-acl-scopes.md)
and protocol §4.1.1 settle the parent anchor, atomic creation/invitation,
no-delete lifecycle, one-level scope, independent ACLs, no existence leak,
read/cache rules, and invertibility. Wire vectors in
[`fixtures/0001-stage6-private-subconversation.json`](../specs/fixtures/0001-stage6-private-subconversation.json)
bound the unauthorized membership, history and revocation cases. T-601–T-603
implement the object/ACL, authorized anchor rendering, and divergent-membership
proof against real sockets and playback.

**Build order:** T-601 object and server ACL, T-602 parent rendering through
authorized reads, T-603 divergent membership and end-to-end proof. Exercise
Alice and Bob in a private reply under a parent shared with Carol. Capture
Carol's actual wire traffic and server responses across subscribe, reconnect,
playback, search and draft relay. Carol must receive neither content nor a
private-object identifier. A UI flag or
encrypted-looking payload that the server sends to Carol fails this gate.

## Stage 7: provider federation around one home authority

**Entry:** local operation replay, ACL and private-object isolation work on
one host. ADR 0002 fixes XMPP's routing role; the home provider remains the
single authority for admission, membership, sequence and canonical bytes.

**T-700 contract:** [spec 0004](../specs/0004-provider-federation.md) and
[ADR 0019](../adr/0019-provider-authority-and-xmpp-data-boundary.md) define
canonical IDs, provider/user authentication, home discovery, forwarding,
invitation and revocation, verified replica frontiers, gap repair,
duplicate/idempotent delivery, outage behavior and private-object isolation.
The provider service carries history and submissions over authenticated service
connections; XMPP carries identity/routing, invitation notices and lossy
invalidation hints, never a second event log or MUC transcript.

**Build order:** T-701 IDs, T-702 home authority, T-703 XMPP identity and
invitations, T-704 invalidation/catch-up, T-705 provider service transport,
T-706 two-provider replication. T-707 is an ADR reconsideration only if the
project's stated philosophy changes; it is not on the implementation path.
Gate with two independently run providers, one user at each, one shared
conversation, concurrent edits, restart and a link outage. Compare canonical
event bytes and replayed state; verify a third, unauthorized provider receives
no private history.

## Stage 8: typed extensions one at a time

**Entry:** federation gate passed. Stage 8 is a feature portfolio, not one
cross-cutting migration. **T-800** first chooses an order and an acceptance
demo for each selected feature, with a typed payload, ACL, replay, inversion,
versioning and fallback story. Keep the existing eight-operation Wave 0.1 set
closed; each new operation needs a spec amendment before implementation.

- **T-801 attachments:** typed node and authorized blob lifecycle, stable
  reference from the canonical log, replay and garbage-collection policy.
- **T-802 search:** index as rebuildable projection, with history and ACL
  filters tested before results are shown.
- **T-803 robots:** explicit participant identity, credentials, scopes and
  authored events under the same host admission as humans.
- **T-804 gadgets:** typed embedded document state and sandboxed rendering;
  no HTML blob as canonical state.
- **T-805 semantic playback:** indexes over accepted event kinds and historical
  cuts, with the same visibility filter as ordinary playback.

The binding contracts and order are in
[`0005-stage8-typed-extensions.md`](../specs/0005-stage8-typed-extensions.md).
They select all five features and a coordinated protocol-3 upgrade boundary;
Wave has no installed population or retained data for a rolling migration.
Each task adds and runs its named end-to-end CTest gate, including restart/rebuild,
historical cut and non-member checks. The stage-8 gate is a real shared-document
demo whose selected extensions survive those checks. Do not mark the whole
portfolio complete because one demo works.
