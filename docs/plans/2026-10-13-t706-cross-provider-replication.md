# T-706 — Cross-provider replication

**Status:** complete · **Date:** 2026-10-13
**Contract:** [provider federation spec §4, §6 and §7](../specs/0004-provider-federation.md#4-replication-frontier-gaps-and-repair)

## Objective

Turn the provider service, XMPP invalidation signal and durable event cache into
one consumer path. A remote provider mirrors only conversations in the home’s
current membership inventory, advances only after an entire contiguous page
passes hash checks and commits, and uses invalidations as fetch triggers. The
home remains the only authority and writer. This plan supplies T-704’s required
catch-up/reconciliation evidence and T-706’s independent-provider gate.

## Implementation path

1. Add a provider replication coordinator above `ProviderServiceClient` and
   `EventStore`. It performs a membership inventory on startup/reconnect and
   periodically, discovers the home service, creates a history request from the
   replica’s stored `(seq, history_hash)`, ingests a complete verified page, and
   loops until caught up. An invalidation for an authorized conversation only
   schedules that same fetch path. Duplicate, stale and higher notices never
   set the local frontier.
2. Keep each conversation’s ingest atomic. A malformed page, service error or
   gap leaves the last committed frontier unchanged. A history mismatch
   quarantines the replica and, only while current membership inventory still
   authorizes it, permits a rebuild from genesis. Inventory removal makes the
   local conversation unavailable to local actors; it never grants access to
   another object.
3. Route remote submissions through the home's typed provider service while
   preserving the exact actor, conversation, batch id and ordered operation
   bytes across uncertain retries. Accepted home events enter the same verified
   replica ingest path; receipts do not synthesize events or sequences.
4. Exercise the coordinator with independently configured provider stores,
   service identities and XMPP identities. Run concurrent submissions through
   one home, resend an identical batch, drop notices, interrupt the service
   link, reopen a provider store, then reconcile from its persisted frontier.
   Add a third untrusted provider and a private child whose parent-only and
   child-only actors differ.

## Invariants to preserve

- XMPP carries identity, routing and `(conversation, seq)` hints only.
- The authenticated home assigns event ids, sequence, hash and batch outcomes.
- A replica frontier advances only in the same durable transaction that accepts
  every event in a complete, contiguous, hash-valid page.
- Current membership inventory controls which objects may be replicated;
  parent access never implies child id or content access.
- Unknown network outcome means retry with identical submission identity and
  bytes. It is never rewritten as refusal or applied a second time by the home.

## Evidence

Satisfied by `tst_provider_federation`, which runs independent Alpha and Beta
provider identities, XMPP links, mutually authenticated provider-service TLS,
two durable event stores, and a Beta user connected through the real WebSocket
`SocketServer` consumer route. Beta inventories Alpha on startup, receives
membership, catches up by verified history pages, submits a block edit through
its socket, and retries the same batch identity and operation through that
route. Alpha commits an independent concurrent edit; both home-assigned events
arrive at Beta in order. The test also covers duplicate and stale invalidation
notices, a private child with distinct parent-only and child-only access, and a
third CA-authenticated but untrusted provider denied membership, history and
write access.

For recovery, Alpha's service is stopped while Beta is offline, Alpha commits
another event, and Beta is verified not to advance. Beta's replica database is
then reopened and its provider control link/coordinator restarted; inventory
and history reconciliation catch it up from the durable frontier. This covers
startup, reconnect and periodic reconciliation paths without treating notices
as state. `EventStore::ingestDelivered` now materializes producer claims,
anchor pins and participant projections in the same transaction as verified
replica events; ACL assertions exercise that derived state.

Validation: full dev build; full CTest (20/20); release configure and build;
focused live federation test (3/3); and `git diff --check` passed.
