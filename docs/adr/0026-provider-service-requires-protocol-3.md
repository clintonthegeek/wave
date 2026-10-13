# ADR 0026 — Provider service requests require protocol 3

**Status:** accepted · **Date:** 2026-10-13 · **Task:** T-806
**Amends:** provider service boundary in [spec 0004](../specs/0004-provider-federation.md)
and [spec 0005 §2.3](../specs/0005-stage8-typed-extensions.md#23-versioning-and-reader-boundary)

## Context

The coordinated Stage-8 release requires every provider to use protocol 3.
The authenticated user socket negotiates a protocol version, but the provider
service is a separate mTLS HTTP boundary. Its current requests carry no version,
so an older provider can still request history or transfer attachment bytes
after the user-facing protocol cutover.

## Decision

- Every provider-service POST includes exactly `X-Wave-Protocol: 3`.
- The mTLS server rejects a missing, malformed, or unsupported value with HTTP
  426 before processing the route or returning provider data.
- The current provider-service client sends version 3 on every request. There is
  no v2 service fallback or mixed-version negotiation; providers upgrade
  together with clients.
- Attachment routes are enabled in production behind the same protocol marker;
  they no longer depend on a test-only enable switch.

## Consequences

- Provider submissions, history, and attachment transfer share the same
  coordinated release boundary.
- Tests must prove old/missing versions cannot read or write, while an
  authenticated version-3 peer can replicate accepted history and attachment
  bytes.
- This adds no event operation and changes no canonical event bytes.
