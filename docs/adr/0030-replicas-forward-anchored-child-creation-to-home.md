# ADR 0030 — Replicas forward anchored child creation to the parent home

**Status:** accepted · **Date:** 2026-10-14 · **Task:** T-1006
**Clarifies:** [ADR 0018](0018-private-subconversations-are-independent-acl-scopes.md)
and [ADR 0019](0019-provider-authority-and-xmpp-data-boundary.md)

## Context

ADR 0018 requires a private child to share its parent's home and commits the
child creation plus initial invitations as one atomic batch. A client connected
to that home can submit the batch directly. A client connected through an
authorized replica cannot: the child id is new and therefore is absent from the
replica's existing membership inventory, while the home provider service
currently requires membership in the submitted conversation before forwarding.
The UI requirement is to create the same private reply from either view without
making the replica a second authority or teaching a widget how to reach a home.

## Decision

- An authenticated provider replica may forward a batch that creates a new
  anchored child only when the child id and anchor parent name the same home,
  the parent is a conversation that replica is currently entitled to hold, and
  the batch has `conversation.create` first followed only by its initial
  `conversation.add_participant` operations.
- The parent home validates the exact actor's current parent membership and
  role, the live root anchor, child id/home, nonexistence, invitee provider
  trust, and the entire batch. It commits the child and initial invitations
  atomically or refuses the whole batch with the existing constant response.
- Only the home creates events, sequence numbers, hashes and batch receipts.
  The replica ingests and returns the exact accepted home events through the
  existing provider batch-forwarding path. No new operation, endpoint, XMPP
  payload, parent event or placeholder is introduced.
- Forwarding is attempted only through the replica that authenticated the
  creator as a local actor. After commit, ordinary child membership inventory,
  replication, invitation and client visibility rules apply. This does not
  disclose the child to another parent-only actor on the same provider.

## Consequences

The desktop client can use one injected `WaveTransport` and submit the normal
atomic child batch. A replica uses its existing provider-service client to
forward that batch to the parent home, and the home remains the sole admission
and event authority. The admission exception must stay narrowly limited to
anchored creation and must preserve ID-free refusals, durable duplicate-batch
receipts and parent/child ACL independence.

## Alternatives rejected

- **Have the GUI connect to the home directly.** This would require a second
  authenticated client transport, endpoint discovery, credentials and
  connection state in the UI before the account/profile workflow exists. It
  would break the neutral transport boundary for one operation.
- **Let the replica create or sequence the child.** That makes it a second home
  authority and violates ADRs 0018/0019.
- **Put a child id or pending marker in the parent log.** Parent-only members
  would learn that the private child exists.
- **Allow any remote create batch through the provider service.** The narrow
  parent-entitlement and anchored-create checks are required; generic creation
  would expand authority beyond the existing protocol contract.
