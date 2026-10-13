# T-703 — XMPP identity, discovery, presence and invitations

**Status:** in progress · **Date:** 2026-10-13
**Contract:** [spec 0004](../specs/0004-provider-federation.md), ADRs 0002 and 0019

## Objective

Connect provider identities through XMPP discovery and targeted invitation
notices while keeping conversation authorization and content on the Wave home
service. XMPP authentication proves the sending/receiving XMPP identity; it
does not grant provider trust or Wave membership.

## Implementation direction

Use QXmpp behind a server-side federation boundary: it is Qt-native and
supports the project's Qt 6 baseline. Keep XMPP types out of Wave Core and the
conversation model. Add only the managers and stanza forms needed for domain
identity, service discovery, presence, and the invitation notification defined
in spec 0004; do not add a MUC, roster-based Wave ACL, or XMPP history path.

## Environment and current evidence

QXmpp 1.16.3-2 is now installed. The dev build compiles the production control
plane and its live test. A localhost QXmpp server has verified TLS-required
account authentication, live disco response parsing when addressed to the
service's authenticated full JID, and delivery of a minimal invitation to an
authenticated client. QXmpp disables SASL PLAIN by default;
the provider client enables it only with mandatory TLS and certificate errors
fatal. The test requires loopback binding, so it runs outside the restricted
build sandbox.

The cross-provider probe started two independently authenticated
`alpha.localhost` and `beta.localhost` identities and routed QXmpp's standard
S2S port through a local proxy to each ephemeral server listener. The proxy
must listen on IPv6 because QXmpp resolves the `*.localhost` federation
fallback to `::1`. The first diagnostic shows both local identities completing
TLS and SASL, then alpha sending an S2S stream opening for beta. The proxy
selected beta's reported S2S listener port, but did not log whether its backend
socket connected or whether bytes reached that listener. Beta emitted no
incoming-server log and sent no stream response before the discovery timeout.
An isolated listener probe confirmed that QXmpp exposes two `QXmppSslServer`
listeners on IPv4, and a raw TCP connection to the second listener succeeds.
Its `QXmppSslServer::newConnection` signal fires, and the accepted socket's
`readyRead` contains the complete 197-byte stream opening, but QXmpp sends no
response. The resulting `QXmppIncomingServer` remains disconnected with an
empty stream ID. Removing the XML declaration and adding `xml:lang` did not
change that result. This reproduces the failure without the proxy and narrows
it to QXmpp's incoming S2S stream handling or an untested part of this minimal
handshake; the exact parser/negotiation requirement remains unknown. The cross-provider
S2S handshake, bare-account routing, advisory presence filtering and live
revocation remain unproven. The next diagnostic should compare this minimal
opening against QXmpp's expected stream setup and capture its incoming-stream
logs and errors. The temporary full fixture corrupted memory during failure
cleanup, so it was removed rather than kept as a failing test. The same-domain
full-JID discovery and invitation checks still pass;
codec and policy tests cover malformed identity, default-deny and revocation,
but none substitutes for the cross-provider wire gate. Do not mark T-703
complete until the remaining live evidence passes.

The next S2S fixture should inspect stream negotiation, STARTTLS and the
server-dialback exchange, and route any verification connection in both
directions. [XEP-0220](https://xmpp.org/extensions/xep-0220.html) requires the
receiving server to verify the claimed sending domain before it authorizes
stanzas; the current probe has not yet located the first failing step. This is
a diagnostic hypothesis, not a change to the binding provider-authentication
contract.

QXmpp 1.16.3 source confirms the expected sequence: the incoming server answers
the stream opening with its own stream and TLS features; after receiving a
`db:result`, it opens an outgoing stream to the claimed source domain to verify
the key, and only then marks that source authenticated. The next fixture should
capture both S2S connections and their cleartext negotiation up to STARTTLS,
then confirm the verification result returns over the first connection.

## Done when

Two independently configured provider identities can authenticate, discover
the Wave service bound to a home domain, observe advisory presence, and deliver
a targeted invitation notice only after the corresponding home admission is
committed. Tests cover identity/service mismatch, default-deny trust, refusal,
revocation, and prove the notice contains no title, event, history, or access
credential. The XMPP boundary remains replaceable and no XMPP type reaches
`wavecore`.
