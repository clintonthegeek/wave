# T-702 — Home provider authority

**Status:** complete · **Date:** 2026-10-13
**Contract:** [spec 0004](../specs/0004-provider-federation.md), ADR 0019

## Objective

Bind each local server endpoint and its existing log to one canonical provider
domain. Only conversations named for that home may be created, read, changed,
or served by the endpoint. This is the local authority boundary; authenticated
provider-to-provider forwarding is T-705.

## Implementation

- Configure the home domain explicitly, defaulting the development server to
  `waves.local`; reject invalid configuration.
- Refuse to listen when the event store contains a conversation for another
  domain. There is no migration or implicit rehosting.
- Require logged-in actors to be owned by the configured domain.
- Apply one constant refusal to non-home conversation IDs before any lookup or
  operation processing on socket requests.
- Test wrong-home create/read/write requests and store/configuration mismatch.

## Done when

The socket server cannot accept, return history for, or relay drafts for a
conversation whose ID names another provider; it refuses startup for a store
or configured provider mismatch; focused authority tests and the dev suite
pass. T-705 adds authenticated remote forwarding and proves accepted event
bytes and sequence numbers come from the home.

## Result

`SocketServer` now has an explicit canonical home domain (default
`waves.local`, configurable with `WAVE_HOST`). It refuses invalid/noncanonical
configuration and refuses to listen when the event store contains a foreign
home. Authenticated sessions must belong to the local actor domain, and every
socket path that reads or mutates a conversation checks the conversation's home
before consulting the store. The regression verifies foreign create and read
refusals, no create persistence, and startup refusal for a mismatched store.

Evidence: focused authority socket test passed; full dev CTest passed 17/17;
release configure/build and `git diff --check` passed. Provider forwarding is
not claimed here and remains T-705.
