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

The current implementation encodes `<invalidate conversation=... seq=...>`
as the sole message extension, verifies trust/home/destination and the canonical
positive sequence on receipt, and emits a typed-data signal without advancing
any local state. Focused codec tests cover a valid round trip, sender and
recipient mismatch, default deny, wrong conversation home, zero/noncanonical/
overflowing sequence, body, extra attribute, child payload, and extra
extension. The receive signal is the handoff point for the future T-705
catch-up consumer.

## Evidence still required

Codec fixtures and tests must show the exact two-field payload and reject
missing/extra data, malformed or overflowing sequences, untrusted sender,
wrong home, and wrong recipient. A live two-provider route must deliver a
notice; a consumer test must show duplicate/lower notices cause a history read
from the existing frontier and never append an event or advance a frontier by
the notice alone. T-703's current QXmpp S2S fixture blocker prevents that live
consumer evidence until the two-provider test route is repaired.
