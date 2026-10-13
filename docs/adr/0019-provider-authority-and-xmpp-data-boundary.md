# ADR 0019 — One home authority; XMPP is control and invalidation

**Status:** accepted · **Date:** 2026-10-13 · **Task:** T-700
**Supersedes in part:** [ADR 0002](0002-federation-substrate-xmpp.md)'s
implication that `WaveTransport` itself becomes `XmppTransport`; all other
decisions in ADR 0002, including XMPP identity/routing and rejection of MUC,
remain accepted

## Context

Stage 7 already says the conversation's named provider owns membership and
history, while XMPP carries invalidation notices and the receiver fetches from a
Wave service. The task queue nevertheless calls the future client transport
`XmppTransport`, and the sequencing plan leaves unclear whether history and
operation forwarding use XMPP stanzas. ADR 0002 explicitly says they do not.
Provider trust, endpoint discovery, catch-up and the meaning of replica gaps
also need one binding model before implementation.

Wave has no installed userbase or retained deployment data. Requiring legacy
local-only conversation ID migration would preserve data that does not exist
and would weaken the new authority rule with an unnecessary fallback.

## Decision

1. A conversation ID names one immutable canonical home domain. New IDs are
   `<32 lowercase hex>@<canonical lowercase IDNA A-label domain>`. The creator
   must be authenticated by that local provider. No legacy ID migration,
   alias or home rehosting path is supported.
2. The home alone admits membership, authorizes every request, assigns sequence
   and event/hash bytes, persists canonical history and batch receipts, and
   decides current replication entitlement. A remote provider forwards requests
   and stores verified immutable copies; it cannot accept a canonical event.
3. Providers authenticate to one another with mutual TLS bound to canonical
   provider domains, and apply a default-deny trust policy. XMPP server identity
   is validated independently. An authenticated provider attests its own
   locally authenticated bare-JID actors; the home still checks current
   membership and role. Actor resources never grant membership. Adding a
   participant whose domain is remote is permitted only when the home provider
   has explicitly trusted that provider domain; conversation membership does not
   silently establish provider trust. Revoking provider trust fails closed for
   all subsequent requests from that peer.
4. The Wave provider service carries membership inventory, history pages and
   immutable batch forwarding over authenticated service connections. XMPP
   discovers that service and carries targeted invitation notifications plus
   lossy `(conversation_id, seq)` invalidations. XMPP carries no event/history
   page, operation batch, snapshot or concurrency protocol.
5. Provider replication has a separate complete contiguous frontier
   `(seq, history_hash)`, starting at `(0,H(0))`. Actor-facing Wave reads may
   have ACL-filtered sequence gaps under protocol §2; a provider replica page
   may not. A receiver commits only a complete hash-verified page. Gaps and
   malformed pages retry from the last verified pair; a frontier mismatch
   quarantines and rebuilds from zero while authorized.
6. The home commits `conversation.add_participant` before sending a targeted
   invitation notice. Add is immediate admission under the existing operation
   set; there is no accept operation. Notifications and invalidations are hints,
   never grants. Current home membership is checked on every service request.
7. Reconnect, login, periodic reconciliation and each notice trigger an
   authoritative membership/history sweep. Lost XMPP notifications delay
   catch-up but cannot lose accepted history. A disconnected home means no
   canonical writes; exact batch retries and the home receipt recover uncertain
   submissions.
8. Parent and child conversations remain independent authorization scopes under
   ADR 0018. A provider must be authorized for the exact object; a parent link
   is rendered only to an actor currently authorized for both. Removing the
   last local member revokes future service access but cannot recall delivered
   bytes.

The binding details and T-701–T-706 objective checks are in
[`specs/0004-provider-federation.md`](../specs/0004-provider-federation.md).

## Consequences

- `FederationAdapter` remains an invalidation seam; no content or grant enters
  it. The provider service is a distinct server-side route.
- T-705 must not implement history by encoding Wave protocol frames in XMPP.
  Its name/scope is corrected to the provider service route.
- The home is a single availability point for new accepted edits. This is
  deliberate: concurrent home authority and failover are outside Stage 7.
- Providers entrusted with a member's history can retain or disclose bytes they
  received; revocation governs future delivery, not recall.
- New deployments begin with canonical IDs; removing compatibility code is
  safe because there is no population or data to preserve.

## Alternatives rejected

- **Put history and operations in XMPP stanzas:** directly conflicts with ADR
  0002's hint-only first release and couples persistence semantics to stanza
  delivery.
- **Use XMPP membership as Wave authorization:** a transport roster is not the
  canonical operation log and would create a second grant authority.
- **Let every provider assign local sequences:** replicas would no longer share
  one immutable history or deterministic replay order.
- **Treat a sequence gap as a replica frontier:** it cannot prove a complete
  prefix/hash chain; gaps are accepted only in actor-filtered reads.
- **Migrate or resolve experimental local IDs:** there is no installed userbase
  or retained user data, and a fallback can route a conversation to an authority
  that does not own it.
- **Fail over writes to another provider:** it creates split-brain authority
  without a consensus/rehoming protocol and is not needed for this gate.
