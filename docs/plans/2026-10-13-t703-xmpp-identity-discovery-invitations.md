# T-703 — XMPP identity, discovery, presence and invitations

**Status:** passed · **Date:** 2026-10-13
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

## Evidence

The pinned QXmpp 1.16.3 source had two defects exposed by real interoperability
tests. `QXmppIncomingServerPrivate` received an accepted `QSslSocket *socket`
but initialized its `XmppSocket` as `socket(qq)`, creating a different,
unconnected socket. The matching incoming-client constructor correctly uses
`socket(socket, qq)` ([QXmpp source](https://github.com/KDE/qxmpp/blob/v1.16.3/src/server/QXmppIncomingServer.cpp#L40-L44)). The second defect was in the [IQ response matcher](https://github.com/KDE/qxmpp/blob/4a2e6f122a334d17c577614f69d24000f1174ffc/src/client/QXmppOutgoingClient.cpp#L1314-L1324): a disco request addressed to a bare service account received a valid response from that account's authenticated resource, but QXmpp discarded it because the full JID did not equal the requested bare JID. The downstream matcher now accepts the response when its bare JID exactly equals the requested bare JID; full-JID requests retain exact matching. Both patches are pinned and applied by `scripts/build-qxmpp-patched.sh`.

`tst_provider_xmpp::incomingServerAnswersTheStandardStreamOpening` verifies
that the S2S listener responds with a stream id and STARTTLS, while
`tst_provider_federation` runs independent `alpha.localhost` and
`beta.localhost` providers through mutual TLS/SASL client authentication,
both S2S dialback legs, bare-account service discovery, advisory presence,
and a bodyless invitation delivered to beta's authenticated user. The local
proxy routes `*.localhost` S2S traffic through IPv6 `::1:5269` to each
provider's ephemeral listener. The full federation test passed eight
consecutive runs against the patched dependency.

`tst_socket::aRemoteInvitationRequiresCurrentProviderTrust` covers default-deny,
accepted membership and post-revocation refusal. `SocketServer::onBatchResolved`
sends the invitation only in the `Applied` branch, after the home commits the
membership operation. Parser tests reject malformed or untrusted identities
and assert that notices contain no title, history, event or credential. The
tests require loopback binding and run outside the restricted build sandbox.

## Done when

**Passed 2026-10-13.** Two independently configured provider identities
authenticate, discover the Wave service bound to a home domain, observe
advisory presence, and deliver a targeted bodyless invitation. Trust and
refusal behavior is covered through the home socket path; the committed-batch
handler sends only after an `Applied` outcome. The XMPP boundary remains
replaceable and no XMPP type reaches `wavecore`.
