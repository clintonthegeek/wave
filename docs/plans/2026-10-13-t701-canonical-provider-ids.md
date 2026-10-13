# T-701 — Canonical provider-qualified identifiers

**Status:** complete · **Date:** 2026-10-13
**Task:** [T-701](../../TASKLIST.md#stage-7--federation)
**Contract:** [spec 0004](../specs/0004-provider-federation.md), ADR 0019

## Objective

Make newly created conversation IDs canonical from their first persisted use:
32 lowercase hex random characters plus `@` plus a canonical provider DNS
name. Reject malformed IDs and create payloads whose host differs from the ID.
The authenticated provider's anti-impersonation check is T-702. There is no
migration or fallback resolver for local-only IDs.

## Scope

- Define one QtCore-only domain canonicalizer usable by the core writer and the
  storage validator without making `wavecore` depend on `wavestore`.
- Normalize configured input domains to lowercase IDNA A-labels; reject invalid,
  non-DNS, trailing-dot, IP-literal and noncanonical persisted host forms.
- Ensure `ConversationWriter` creates and submits the canonical host and id.
- Ensure canonical event/host validation rejects malformed or noncanonical IDs
  and home mismatch before persistence.
- Add focused tests for case folding, U-label conversion, malformed labels,
  host mismatch, and the absence of any legacy-ID route.

## Done when

`Canonical::isWellFormed` enforces spec 0004's canonical conversation ID and
provider domain rules; the writer produces canonical ids; create validation
requires an exact ID/host match; focused tests pass; then dev/release checks
remain green. T-702 proves accepting-provider identity. No old ID migration is
added.

## Result

`canonicalProviderDomain` in Wave Core converts input domains to lowercase
IDNA A-labels and rejects invalid DNS labels, trailing dots and IPv4 literals.
The writer uses the canonical domain in both the id and create payload, with
16 bytes from Qt's system CSPRNG. Store validation requires canonical spelling
and an exact ID/host match. There is no legacy resolver or migration.

Evidence: `canonicalizesProviderDomainsBeforePersistingConversationIds` passed;
`cmake --preset dev`, `CCACHE_DISABLE=1 cmake --build --preset dev -j 10`,
full `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`
(17/17), `cmake --preset release`, `CCACHE_DISABLE=1 cmake --build --preset
release -j 10`, and `git diff --check` passed. Loopback access was required for
the full suite because the sandbox initially prevented the two socket tests
from binding ephemeral ports.
