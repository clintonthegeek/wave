# T-705 — Provider service transport

**Status:** complete · **Date:** 2026-10-13
**Contract:** [provider federation spec §2](../specs/0004-provider-federation.md#2-trust-and-provider-service), ADR 0019

## Objective

Provide the semantic service path for provider membership inventory, complete
history pages, and immutable batch forwarding. The TLS-authenticated home
remains the only writer and authorizer. XMPP carries none of these requests or
responses.

## Wire boundary

The binding spec deliberately leaves HTTP framing open. Implement bounded
HTTP/1.1 JSON over TLS using Qt Network, with one request per connection and
no chunked or compressed bodies. Require a CA-verified client certificate,
then require its DNS identity to equal the canonical provider domain and that
domain to be locally trusted. Do not trust a body-supplied provider identity.

Use `POST /v1/membership`, `POST /v1/history`, and `POST /v1/batches`. Existing
closed `Wave::Wire` frames are base64-wrapped where used; their operation and
event bytes therefore remain under the existing conformance decoders. The
membership endpoint returns IDs only. History requests carry the conversation,
verified cursor and quoted hash; authorize provider membership before hash
comparison, and return a bounded contiguous page plus endpoint hash. Batch
requests carry a bare actor and a `Submit` frame; bind the actor domain to the
authenticated peer, then run normal home admission and idempotent batch receipt
handling. Only the home-assigned accepted events and retained outcomes return.

## Implementation order

1. Add store queries for current provider membership and bounded event pages.
2. Add the TLS HTTP service with strict request parsing, response size limits,
   canonical certificate identity extraction and default-deny trust.
3. Route requests through EventStore/LocalTransport; never append or authorize
   through a parallel implementation.
4. Add focused parser/auth tests and live local mTLS tests for inventory,
   history, successful/refused submission, duplicate batch, and wrong identity.

## Remaining evidence

The server-side listener implements all routes with bounded HTTP/1.1 parsing,
CA-verified client certificates, canonical SAN identity and the shared
default-deny provider trust policy. The typed asynchronous client authenticates
the discovered home identity, validates membership scope and complete history
hash chains, and checks the batch receipt/event pairing. The live mTLS test
exercises all three routes, the typed client, duplicate retry byte equality,
and trust revocation; the store test covers provider-scoped current membership
and bounded pages.

The two-provider recovery gate is T-706: it must prove retries preserve the
exact actor, batch id and operation bytes, history advances only over
contiguous pages after restart/link outage, and no successful or refused
request can write outside the named home. The XMPP interoperability blocker is
tracked separately in the T-703 plan. The focused live test requires loopback
network access; inside the default sandbox it and the existing `tst_socket`
both fail to bind with `Unknown error`, while the mTLS test passes when run with
network access enabled. The complete 19-target dev CTest suite, release build,
and `git diff --check` passed for T-705.
