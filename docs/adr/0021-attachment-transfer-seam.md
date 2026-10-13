# ADR 0021 — Attachment bytes use a dedicated transfer seam

**Status:** Accepted · **Date:** 2026-10-13 · **Task:** T-801
**Amends:** attachment transfer boundaries in [ADR 0020](0020-stage8-typed-extension-boundaries.md)
and [spec 0005 §3](../specs/0005-stage8-typed-extensions.md#3-t-801--attachments).

## Context

The canonical event log stores typed attachment references, not file bytes.
`WaveTransport` carries operations and events; putting large file payloads in
`Submit` would make history, retries and event hashing carry duplicate binary
data. A UI still needs an asynchronous way to upload and read those bytes under
the same authenticated identity and object ACL as its conversation actions.
Federated replicas must use the home's authority rather than becoming a second
blob authority.

## Decision

- Add an engine- and store-neutral `AttachmentTransfer` capability in `wavecore`,
  separate from `WaveTransport`. It accepts typed metadata plus bytes for upload
  and returns bytes for a conversation/digest read. Both directions are
  asynchronous and bounded by spec 0005. The interface carries no credentials;
  the authenticated transport session supplies the actor.
- `WebSocketTransport` implements the capability using a metadata text frame
  followed by exactly one binary message for upload. A download request receives
  a metadata text frame followed by one binary response. Only one attachment
  transfer may be in flight per socket; transfer association cannot be guessed
  from untrusted binary content.
- The host stages verified bytes in a filesystem-backed content store. Only a
  typed event reference makes them visible. The store promotes verified bytes
  before event append and retains every blob reachable from accepted history.
- A remote provider stages and reads bytes through the home's mutually
  authenticated provider service. The home checks current provider entitlement
  and the exact conversation/digest reference for each request. A replica cannot
  mint or rewrite an attachment reference.
- No attachment frame is accepted by the shipped protocol-2 session. Stage-8
  tests can opt into the capability; production enablement remains at the
  coordinated version-3 Stage-8 release under ADR 0020.

## Consequences

- The product model can request attachments without naming `EventStore`, a path,
  a provider client or a transport implementation.
- The attachment seam does not expand `WaveTransport` or put binary content in
  an operation batch. `tst_seam_independence` must guard the new core header.
- The WebSocket adapter has a bounded one-transfer state machine and must clear
  partial upload state on disconnect. The provider service owns remote staging
  and content reads under mutual TLS.
- Tests must cross authenticated socket and provider-service boundaries; a
  filesystem-only test does not prove the authorization contract.

## Alternatives rejected

- **Put bytes in `block.insert` or `Submit`.** This duplicates content in the
  canonical log and every history page, and makes event retries and history
  hashes scale with binary payload size.
- **Add transfer methods to `WaveTransport`.** Operation/event transport and
  blob transfer have different size, streaming and retry semantics. A separate
  capability keeps both interfaces narrow.
- **Make a digest a bearer URL.** Digests are public content identifiers inside
  authorized events, not authorization grants. Every read checks membership and
  a reference in that conversation.
- **Let replicas store authoritative attachment state.** The home's event
  reference and immutable blob remain authoritative; replicas only cache exact
  bytes for currently authorized local readers.
