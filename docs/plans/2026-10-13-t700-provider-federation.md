# T-700 — Provider authority and catch-up

**Status:** complete · **Date:** 2026-10-13
**Task:** [T-700](../../TASKLIST.md#stage-7--federation)

## Objective

Specify a provider federation that keeps one immutable home authority per
conversation, lets a remote provider serve its locally authenticated members,
and repairs lost or duplicated delivery without turning XMPP into another event
log. The contract must cover provider and actor identity, trust, invitation and
revocation, event-history verification, idempotent submission, outage recovery,
and private child isolation. It must give T-701–T-706 implementable scopes and
fixtures.

## Decisions to settle

1. Canonical authority domains and actor identity; new conversation IDs have no
   legacy migration obligation because there is no Wave install base.
2. Provider authentication and trust policy, including what an authenticated
   domain does and does not prove about a human actor.
3. Home-only membership admission, sequencing, canonical event bytes, history,
   and batch receipts; remote provider behavior on forwarding and retries.
4. Which paths use XMPP, which use the Wave provider service, and how homes are
   discovered without putting event protocol into XMPP stanzas.
5. Per-conversation replication frontiers, exact hash verification, gap repair,
   reconnect sweep, and invalidation loss/duplication.
6. Revocation, current membership, provider caches, and independent parent/child
   visibility.
7. Two-provider fixtures with an unauthorized third provider and executable
   expected outcomes for T-701–T-706.

## Implementation route

- T-701 implements canonical `<32 lowercase hex>@<canonical host>` identifiers
  on creation and parsing. No compatibility path for local-only IDs.
- T-702 implements authenticated home forwarding and proves only the home
  assigns sequence/event bytes and retains the `(actor, batch_id)` outcome.
- T-703 implements XMPP provider identity/discovery and invitation notification,
  with default-deny unknown peers and explicit refusal/revocation behavior.
- T-704 implements payloadless invalidation hints plus authoritative startup,
  reconnect, periodic and gap-triggered reconciliation.
- T-705 implements the neutral provider-service client/server route; it does not
  rename the client `WaveTransport` to imply that history travels in XMPP.
- T-706 runs two independently configured providers and an unauthorized third
  against the fixtures through concurrent edits, process restart and link loss.

## Acceptance evidence

T-700 is complete when `docs/specs/0004-provider-federation.md`, ADR 0019, and
`docs/specs/fixtures/0002-provider-federation.json` bind all decisions and give
T-701–T-706 concrete expected behavior; references to obsolete compatibility or
transport behavior are corrected; JSON parses; links resolve; and `git diff
--check` passes. Product federation remains unimplemented until its numbered
tasks and Stage-7 gate pass.

## Result

The contract is recorded in spec 0004 and ADR 0019; fixture 0002 provides
implementation vectors for T-701–T-706. The protocol, evolution path, roadmap,
onboarding, ADR index and T-705 queue entry now point to the same model. We
distinguished complete provider replication from actor-filtered reads, which
retain the protocol's legal gaps. Validation passed on 2026-10-13:
`jq empty docs/specs/fixtures/0002-provider-federation.json`, relative Markdown
link check across 12 governing files, and `git diff --check`.
