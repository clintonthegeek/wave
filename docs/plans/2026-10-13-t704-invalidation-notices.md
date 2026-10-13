# T-704 — Invalidation notices

**Status:** in progress · **Date:** 2026-10-14
**Contract:** [provider federation spec §5](../specs/0004-provider-federation.md#5-xmpp-discovery-invitation-and-invalidation)

## Objective

Notify a trusted remote provider that a home conversation may have advanced.
The notice carries only the conversation id and committed home sequence. It
does not carry events, operations, hashes, membership, or authorization. The
receiver uses its verified frontier and asks the home service for history; a
duplicate, stale, or lost notice must not alter the canonical log or frontier.

## Implementation path

Use the spec's authenticated direct-message fallback because the current
provider control has no conforming PubSub setup. Add a strict `headline`
message binding with exactly two semantic attributes (`conversation`, `seq`),
from the trusted home service account to the receiving provider service account.
Validate canonical conversation ownership, positive canonical decimal sequence,
sender/home match, trust, and exact destination. Sending is restricted to the
local home and a trusted distinct provider. Receiving emits a typed signal only;
T-705 supplies the service request that catches up from the receiver's own
verified `(seq, hash)` frontier.

The implementation encodes `<invalidate conversation=... seq=...>` as the sole
message extension, verifies trust/home/destination and the canonical positive
sequence on receipt, and emits a typed-data signal without advancing any local
state. After an accepted event batch, `SocketServer` asks `EventStore` for the
currently represented provider domains, rechecks each provider's current read
entitlement, and sends the committed sequence through `ProviderXmppControl`.
Failed entitlement lookup fails closed. Focused codec tests cover valid and
malformed payloads; the two-provider S2S test now commits a real rename through
the server hook and verifies delivery of its exact sequence.

## Evidence still required

The binding spec assigns catch-up and authoritative startup/reconnect/periodic
reconciliation to T-704. T-706 supplies the independent-provider harness for
that behavior. Verify that notices only trigger reads from the held verified
frontier; duplicates/lower notices are harmless; missed notices recover through
inventory/reconciliation; and outage/restart never advances state except after
a complete hash-verified page commits. The invalidation signal alone never
advances replica state.
