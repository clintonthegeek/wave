# ADR 0011: Scoped document producer identities

**Status:** Accepted · **Date:** 2026-10-11 · **Task:** T-406  
**Supersedes:** none · **Amends:** ADR 0010 · **Superseded in part by:** ADR 0012
**Spec:** [`../specs/0001-wave-0.1-protocol.md`](../specs/0001-wave-0.1-protocol.md) §4.9.3

## Context

Collabtext operations need a stable 128-bit actor and monotonic counter for each
document stream. The Wave event envelope instead names the authenticated user.
Those identities have different jobs: a user may edit from more than one device,
and an event id is assigned only after the host accepts the operation. The host
must bind the opaque operation producer to the event principal without treating
the producer id as a credential.

The legacy-body projector also uses deterministic engine actors. Reusing its
identity for live writes, or creating a fresh actor for every event, would make
replay diverge or grow causal vectors without bound.

## Decision

Each local device has one stable random 128-bit producer actor per
`(conversation, block, primitive, document_epoch)` stream. A fresh local stream
gets its actor from a cryptographically secure random source and stores it with
its counter in `local.db`. It is reused for every edit and compensation in that
stream across process restarts. It is not derived from the user name, event id,
timestamp or operation content. A different device or stream gets a different
actor. A lost local database or producer row is treated as a new device writer
with a new random actor; accepted history remains replayable and is never
rewritten to recreate the identity.

The producer counter is unsigned 64-bit state scoped to that actor and stream.
`reserve_run(n)` accepts only positive `n`, reserves the next checked range in a
SQLite `BEGIN IMMEDIATE` transaction, commits the new high-water mark before
returning the first counter, and never rolls the reservation back after a later
edit or submission failure. Gaps are legal; reuse is not. Store the high-water
mark as exactly eight big-endian bytes so the full Core counter domain is
representable despite SQLite's signed integer limit. During complete replay,
observed operations from this stream's producer advance the stored high-water
mark when necessary. Exhaustion is a typed failure before an operation is
created. A `local.db` copy represents one logical device; two independently
active installs must initialize separate local databases and producer actors.

The host obtains the producer actor from the decoded operation only after
checking the authenticated user's write authorization. The first accepted
operation atomically claims `(producer_actor, source=device, principal, stream)`
in the host registry in the same transaction as its canonical event. Later
operations must match that binding. A producer id is never authorization. If a
claimed actor is presented by another principal, source or stream, the host
returns a constant refusal without disclosing the owner. A failed or rejected
batch does not claim an actor.

The host's `ReplaceBody` converter has a separate persistent server producer
actor and counter per stream. It reserves counters before trial generation, so
an aborted replacement can leave a harmless gap. The system actor is source
`server`, cannot be claimed by a device, and is used only by host conversion.
The event envelope still records the authenticated user who requested the
replacement.

Legacy projections use the candidate's versioned `ProjectionAllocator`, one
deterministic actor per stream. Those actors are replay-only and cannot be
registered as device or server producers. The host checks producer ids against
projector ids and the producer registry. A collision is an integrity error;
the host does not remap an actor or regenerate accepted operations. Projection
and producer identities are scoped separately from Wave sequence numbers.

The host producer registry is a rebuildable projection of accepted history:
device claims derive from the CTBO producer id and the authenticated event
actor; the server producer derives from host-generated replacement updates.
Registry updates and accepted event appends are atomic. Registration is not a
second canonical log.

## Consequences

- `local.db` needs a per-stream producer row containing the raw 16-byte actor
  id and an 8-byte counter high-water mark; the host needs equivalent durable
  state for replacement conversion and a rebuildable producer registry binding
  actor to principal and scope.
- A device may edit many blocks without introducing one causal actor per event.
  Within any one block stream, actor count grows with the number of active
  writing devices and remains subject to Core's actor resource bound.
- Counter gaps after failed edits are visible only as unused identities. They
  do not change Wave history, and counter rollback never grants reuse authority.
- T-406 fixes the identity and atomic-claim rules. T-408/T-403 implement the
  database allocator, host registry and their collision/restart tests.
- No migration is required from pre-adoption alpha stores. The adopted
  candidate's literal writer fixtures remain the starting reader contract.

## Alternatives rejected

- **Event id as actor:** event ids do not exist before commit and would create
  one causal actor per event.
- **Authenticated Wave user as actor:** two devices for one user would share
  allocator state and could reuse counters or merge unrelated local histories.
- **One actor for the whole device across all streams:** it complicates counter
  recovery when a device cannot replay every conversation; stream-local actors
  let complete replay recover only the relevant counter history.
- **Regenerate an actor after restart or accepted-history loss:** this would
  either reuse operation identities or split one producer's history silently.
- **Treat random producer ids as credentials:** authorization remains the
  server's responsibility and the event envelope remains the audit identity.
