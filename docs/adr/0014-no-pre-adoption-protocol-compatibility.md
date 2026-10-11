# ADR 0014 — No pre-adoption protocol compatibility obligation

**Status:** accepted · **Date:** 2026-10-11 · **Supersedes:** the mixed-version
fallback-reader requirement in ADR 0010 and protocol §10.1 · **Affects:** T-403,
T-405, T-410, Stage 4

## Context

Wave has no installed users, deployed clients, or adopted data. The retained
`wdlt1` and `wpos2` reader contracts protect data created by the adopted
CollabText candidate as Wave evolves its engine pin; they do not imply a need to
support a released pre-delta Wave client. Building a reader that projects v2
history back into v1 clients would delay the first consumer integration without
protecting any user or data.

## Decision

Stage 4 will cut all Wave consumers over together to protocol 2 after the
server, client cache, replay and window can handle the complete v2 event set.
Wave does not promise mixed v1/v2 sessions, v1 reads of v2 history, a v2-to-v1
fallback reader, or migration of pre-adoption alpha stores. A v1-only server
may return the existing typed `unsupported_version` result during development;
the shipped consumer set must select v2 before Stage 4 is called complete.

This does not remove the canonical `block.replace_body` operation or the
adapter's retained readers for adopted CollabText operation/position formats.
It removes only cross-version Wave client compatibility and pre-adoption data
migration. If Wave later ships v1, or an installation retains v1 data, that
changes the premise and requires a new decision before implementation.

## Consequences

- T-410 becomes a coordinated v2 consumer cutover and default-engine wiring
  task; it no longer builds a fallback reader.
- T-405 verifies the complete v2 event set with real windows, restart and
  playback, without old-client or alpha-store compatibility cases.
- Tests still cover event replay, rejection, Unicode, crash prefixes and
  retained CollabText fixtures because these protect the adopted format and
  canonical log, not an old Wave installation.

## Alternatives rejected

- **Build a v2-to-v1 fallback reader:** no deployed consumer benefits, and it
  creates another projection implementation that must remain correct.
- **Keep mixed-version sessions as a permanent contract:** no released client
  exists to justify that contract; a simultaneous cutover is simpler and
  testable before adoption.
