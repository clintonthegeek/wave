# T-801 — Typed attachments and authorized blob transfer

**Status:** complete · **Date:** 2026-10-13
**Contract:** [Stage-8 spec 0005 §3](../specs/0005-stage8-typed-extensions.md#3-t-801--attachments)
**Interface decision:** [ADR 0021](../adr/0021-attachment-transfer-seam.md)

## Objective

Implement attachment references as typed block-body nodes backed by immutable,
content-addressed bytes. Uploads and downloads are independently authorized;
committed bytes remain available for replay, while unreferenced staged bytes are
collected after the specified grace period.

## Implementation path

1. Define an `AttachmentTransfer` capability seam separate from `WaveTransport`
   under ADR 0021; conversation events remain metadata/reference operations and
   never carry blob bytes.
2. Add a filesystem-backed `AttachmentBlobStore` for staged and immutable
   `sha256:` content. Verify digest and size before promotion. Promote bytes to
   durable immutable storage before the event transaction can commit; failed
   operations leave only unreachable orphans. Collection scans accepted history
   before deleting a blob and removes staged/unreferenced objects only after 24h.
3. Add one closed typed attachment-node codec to `BlockBody`. Parse/validate the
   canonical body in host admission and projection replay. A submitted operation
   that references unavailable, malformed or mismatched bytes cannot append.
4. Add bounded upload/download frames to the authenticated WebSocket session.
   WebSocket transfer uses one pending binary payload, limited to 25 MiB; it
   must not enlarge the canonical event path. Recheck actor ACL before accepting
   an upload and before every download.
5. Add trusted-provider blob stage/read routes over the existing mutually
   authenticated service. A home checks the requesting provider's current
   conversation entitlement and exact accepted attachment reference. A remote
   replica uploads bytes to the home before forwarding a referencing batch and
   fetches bytes from the home on an authorized read; it never invents a reference.
6. Keep Stage-8 payload and transport entry points disabled in normal protocol-2
   sessions until the coordinated protocol-3 portfolio release. Tests explicitly
   opt into the feature path; existing consumers remain unaffected.
7. Add `tst_attachments` to CTest and exercise real user WebSocket requests,
   provider mTLS transfer, event replay, restart, ACL denial, malformed requests,
   and orphan collection.

## Acceptance gate

`tst_attachments` must show: a home user uploads bytes and commits a typed
reference; an admitted second user downloads the exact bytes; a non-member gets
the same constant refusal for missing and referenced digests; invalid bytes,
metadata and limits do not append; the reference and bytes survive restart and
replay before/after soft deletion; a provider replica transfers the same bytes
through mTLS; revoked membership stops later reads; and a staged/unreferenced
blob becomes collectible only after 24h. The test verifies SHA-256 and exact
file bytes rather than only checking a row or signal.

**Evidence:** `tst_attachments`, `tst_provider_federation`, and
`tst_provider_service` exercise the home and provider paths. The attachment test
loads the Stage-8 fixture vectors, verifies tampered stored bytes fail closed,
and checks historical rendering separately from current-state deletion. The
full dev suite passes 21/21; both dev and release builds pass.

## Done when

All acceptance cases pass through the transport/service boundary, the release
build compiles, the full dev suite passes, `git diff --check` and fixture/link
validation pass, and task/state/archive evidence is committed.
