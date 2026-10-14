# Provider federation contract

**Status:** binding · **Version:** 3 · **Date:** 2026-10-14 · **Task:** T-1006
**Amends:** stage-7 path in `docs/specs/0003-wave-0.1-evolution-path.md`;
ADR 0002 is clarified by ADR 0019; anchored child forwarding is clarified by
ADR 0030. The operation and event formats in
`0001-wave-0.1-protocol.md` remain canonical.

This document defines provider-to-provider authority and recovery. It does not
specify XMPP XML serialization or HTTP framing. T-703 and T-705 implement those
wire bindings without changing the semantics below.

## 1. Authorities and identities

A **provider** is the service authoritative for a set of actor domains and for
conversations whose ids name those domains. An **actor** is a canonical bare
JID (`localpart@domainpart`); a resource is a device/session locator and never
a membership identity. Stage-7 actor addresses in event envelopes are canonical
bare JIDs. Providers authenticate their own users and attest the actor on
forwarded requests. The home provider checks that the attested actor is a
current member with the required role before returning content or accepting an
operation.

A provider domain is its DNS domain in lowercase IDNA A-label form, without a
trailing dot. Input U-labels are converted according to IDNA2008 before
persistence; invalid names, IP literals, ports, resource parts and
noncanonical persisted forms are rejected. Actor JIDs are prepared, validated
and compared under the XMPP address profile (RFC 7622); the persisted actor is
the canonical bare JID. Domain comparison is exact after canonicalization. An
actor's domain must equal the authenticated provider domain that asserted it.
Provider endpoints may be elsewhere, but discovery metadata and TLS identity
must bind the endpoint to the canonical provider domain.

Every new conversation ID is `<32 lowercase hex>@<canonical provider domain>`.
The local part is 16 cryptographically random bytes encoded as lowercase hex;
it carries no actor, time or ordering information. The creator chooses a host
only from the authenticated local provider identity. The home domain is
immutable and is checked against the authenticated home on every authoritative
request. A provider that is not the named home cannot create, sequence, rewrite,
re-host or answer as that conversation's authority. Wave has no installed users
or retained deployment data: local-only experimental IDs receive no migration,
alias, or resolution path.

## 2. Trust and provider service

Federation is default-deny. A provider accepts an inbound peer only when the
peer's mutually authenticated TLS identity validates to the canonical domain
claimed by that peer and local federation policy trusts that domain. XMPP
server-to-server authentication independently validates XMPP routing identity;
TLS downgrade or dialback alone is not sufficient provider authentication.
XMPP identity and endpoint discovery do not themselves grant access to a Wave
conversation.

A remote provider's authenticated TLS identity proves which provider sent a
request, not which human is entitled to act. The provider is responsible for
authenticating its local bare JIDs. It may assert only an actor whose domain is
its own authenticated domain. The home provider then authorizes that actor
against current conversation membership and role on every read, subscription,
draft and submission. No cached membership or prior successful request is an
authorization token.
Before a home accepts an add-participant request for an actor on another
provider, its local policy must explicitly trust that provider domain. Adding a
member grants access to that conversation; it does not establish provider trust
for other domains or objects. Revoking provider trust denies subsequent service
requests from that peer, even while its actor membership rows remain in history.

The provider service has four semantic request classes, carried over mutually
authenticated TLS and discovered as a Wave provider service:

1. **Membership inventory:** list conversation IDs for which the asserted
   provider currently has at least one locally authenticated, current member.
   The home sends no titles, participants, hashes or counts for other objects.
2. **History read:** request a page after `(seq, history_hash)` for one
   conversation. The home checks current provider/actor membership before
   checking or returning the quoted hash. A provider replica request returns
   the complete conversation log, including its full contiguous sequence, only
   when the requesting provider has at least one current member. Actor-facing
   reads continue to use WaveTransport's actor ACL and may contain protocol-
   permitted sequence gaps; they are distinct from replica replication.
3. **Batch forwarding:** send the original actor, conversation, batch UUID and
   immutable ordered operation bytes. The home applies the existing Wave batch
   rules and returns the retained original per-operation outcomes and canonical
   accepted events, with home-assigned sequence and hash. The relay never
   rewrites bytes or invents outcomes.
4. **Invalidation publication/subscription:** send or receive only the hint
   defined in §5. It cannot authorize any of the other request classes.

The provider service is Wave's semantic data path; XMPP stanzas do not carry
history pages, operation batches, snapshots, or concurrency state. Requests
must be bounded and paged. Transport failure is retryable/unknown, not a
rejection. The relay retries an uncertain batch with the exact same actor,
batch UUID and bytes. The home receipt key `(actor, batch_id)` returns the
original outcome. Reuse of a batch UUID with a different conversation or
content is rejected without appending events. Accepted event bytes, ids,
sequences and hashes are created once by the home and copied unchanged.

T-705 binds the service to HTTP/1.1 over mutually authenticated TLS. The
discovered HTTPS endpoint is a base path; append `/v1/membership`,
`/v1/history`, or `/v1/batches`. Each connection carries one `POST`, requires
`Content-Length`, and closes after its JSON response. Chunked transfer and
content compression are rejected. Headers are limited to 16 KiB and request
and response bodies to 16 MiB. History pages contain at most eight events.
The home requires a valid client certificate whose DNS
subjectAltName is exactly the canonical provider domain and whose domain is in
local default-deny trust policy. A body field never overrides that identity.

Every request MUST include exactly one `X-Wave-Protocol: 3` header. A missing,
duplicated, malformed, or non-3 value receives HTTP 426 before the service
reads the route body or discloses membership, history, or batch outcomes.
Provider clients send this marker on every request. There is no protocol-2
fallback or mixed-version provider session; providers upgrade together with
Wave's protocol-3 consumer release (ADR 0026).

The membership request has an empty JSON object as its body and returns the
existing `Wire::Membership` JSON frame. History requests and responses are
existing `Wire::Request`, `Wire::Events`, `Wire::HistoryMismatch`, and
`Wire::Refused` frames. Batch requests use a JSON envelope with the claimed bare
actor and a base64-encoded `Wire::Submit` frame; the home checks the actor's
domain against the authenticated provider. The response includes a base64
`Wire::Resolved` frame and, when accepted events exist, a base64 `Wire::Events`
frame containing the exact home-assigned events. For a refusal, the response is
the constant `Wire::Refused` frame alone. Internal/transient service failure
uses an HTTP 503 and must not be turned into a cached operation outcome.

No wall clock establishes event order, membership, freshness or a replication
frontier. Host `recorded_at` remains the home clock and informational provider
metadata. TLS session security and stable batch IDs handle retries; an expired
clock-based grant is not part of authorization.

## 3. Home authority and admission

The conversation id's domain names exactly one permanent home. Only that home:

- admits/removes members and enforces owner/write-role rules;
- validates operations and document updates;
- assigns `seq`, `event_id`, `prev_hash` and `history_hash`;
- commits the canonical log and durable batch receipts;
- serves authoritative membership and history; and
- decides whether a remote provider may currently replicate a conversation.

A remote submission is a request, not an accepted event. For an existing
conversation, the home checks the route and current actor membership before
inspecting operation details. The only new-object exception is an anchored
child-creation batch under ADR 0030: the home checks actor membership in the
named parent before disclosing or validating child details, then validates and
commits the entire child-create/invite batch atomically. A refusal has the
existing constant response and contains no conversation
existence, membership, frontier or payload detail. A relay cannot optimistically
publish an accepted sequence. It may show its local edit optimistically under
the existing client rules, but refusal/rejection settles that local overlay as
specified by the offline queue contract.

`conversation.add_participant` remains the invitation and admission operation;
there is no separate invitation-accept operation. Once the home commits the add,
the invitee is a current member. The home may send a targeted XMPP invitation
notice to the bare JID containing the conversation ID, home domain and inviter
identity, but no title or history. The notice is only a notification: the home
membership inventory is authoritative if it is lost, duplicated or delayed.
The invited actor's provider may then discover the home service and request
membership/history. Existing event bytes determine the actual grant.

Removing a participant commits at the home. All later reads and writes check
the new membership projection. The next inventory omits a conversation when the
provider has no other current member there. The home stops sending that provider
history and revokes its invalidation subscription. Removal cannot recall bytes
previously delivered to an authorized device or provider cache; caches must be
marked stale/inaccessible for removed local actors and must not be treated as a
grant. If another local actor remains a member, the provider remains entitled
to replicate the shared conversation for that actor.

If the home is unreachable, the remote provider may serve already authorized,
verified cached history to actors whose last known local membership remains
active, subject to local revocation knowledge. It MUST NOT accept or assign a
canonical event, fabricate a receipt/sequence, or claim remote membership is
current. Pending edits remain pending and retry unchanged after reconnection.

## 4. Replication frontier, gaps and repair

A provider replica is an authorized cache of the home's complete log for one
conversation, not a competing log. Its durable frontier is the pair
`(last_verified_seq, history_hash_at_last_verified_seq)`. The initial frontier
is `(0, H(0))`. The replica stores source event bytes verbatim and advances its
frontier only after a complete page passes all checks and the cache transaction
commits.

The home returns the next contiguous page `after_seq + 1 ... to_seq`, plus the
hash at `to_seq`. It verifies the request's quoted hash at `after_seq`. The
receiver checks every sequence is exactly previous sequence plus one, every
`prev_hash` equals the prior hash, every recomputed event hash matches, and the
returned endpoint hash equals its result. It stages and commits the whole page
atomically before advancing the frontier or publishing the new projection.

A provider replication page MUST NOT omit an event. Protocol-level gaps are
valid in actor-filtered WaveTransport reads, but are not valid in a complete
provider-replica stream. On a gap, truncated/malformed page, failed hash, or
mismatched endpoint, the receiver applies none of that page and requests again
from its last verified pair. If the home reports a different hash at that pair,
the receiver quarantines the replica and stops serving it as verified. While
currently authorized, it may discard the local replica and rebuild from
`(0,H(0))`; it never splices two histories or jumps to a later frontier.

A lost or duplicated notification affects latency only. Every provider performs
an authoritative membership inventory and compares each authorized local
replica with the home on login/reconnect, periodically while online, and after
an invalidation. It asks for pages from its verified frontier until caught up.
No XMPP offline queue or stanza archive is a recovery source. A notice version
can only trigger a read; a lower or stale version is harmless, and a higher
version is not proof of history.

The home has one total sequence per conversation. Concurrent requests are
serialized by the home transaction; the home accepts or rejects each according
to existing operation/document rules. Replicas apply accepted events in that
sequence order. Provider wall clocks and XMPP delivery order do not participate.

## 5. XMPP discovery, invitation and invalidation

XMPP is used for authenticated provider identity/routing, discovery of the Wave
provider service, presence/availability, targeted invitation notification, and
lossy change notification. It is not the membership database or event transport.
Presence is advisory availability only; it does not gate invitation delivery,
history retention, authorization, or catch-up.

A home publishes its provider-service feature and endpoint through authenticated
XMPP service discovery. The caller verifies that the endpoint's mutual TLS
identity is the exact canonical home domain named by the conversation. A
mismatch fails closed. Unknown features, untrusted domains or unavailable
endpoints do not fall back to a weaker protocol.

The provider's XMPP service account is `wave-provider@<canonical-domain>`.
Its XEP-0030 disco info advertises feature
`urn:wave:provider:1` and identity `(category=collaboration,type=service)`.
Its XEP-0128 extended disco form has hidden `FORM_TYPE=urn:wave:provider:1`
and exactly one `text-single` field, `endpoint`, containing an absolute HTTPS
URI with no userinfo or fragment. The account JID's domain is the claimed home;
the returned URI may name another host, whose T-705 TLS identity must still
bind to that home domain.

An invitation is one XMPP `headline` message addressed to the invitee's
canonical bare JID and sent from the home's provider service account. It has no
body and exactly one child:

```xml
<invite xmlns='urn:wave:provider:1'
        conversation='11111111111111111111111111111111@alpha.example'
        home='alpha.example'
        inviter='alice@alpha.example'/>
```

The invitation element has no text, children or extra attributes. The receiver
requires a trusted sender whose JID domain equals `home`, requires `home` to
equal the canonical host suffix of `conversation`, and requires `inviter` to
be a canonical actor at `home`. An absent trust entry, malformed element,
sender/home mismatch or destination other than the intended bare JID is
discarded. Presence and message delivery receipts never satisfy these checks.
The element is a notification only; the recipient must still appear in the
home's current membership inventory before accessing anything.

For each authorized remote provider/conversation pair, the home may publish an
XMPP PubSub change item on a non-public, home-controlled node. Configure it as
a persistent notification-only node with `deliver_payloads=false`,
`persist_items=true`, `max_items=1`, and a whitelist containing only the home
and providers currently entitled to replicate that object.
`send_last_published_item` is `never`; login/reconnect uses the authoritative
inventory sweep instead. Only whitelisted providers may subscribe or retrieve
the item. The publisher supplies the home `seq` rendered as canonical decimal
as item ID, with no item payload. The service includes that item ID in the
notification but no payload. The sequence is the **only** notice data beyond
the object-scoped node: conversation ID plus version as represented by `(node,
item id)`. No event, actor, title, participant, child link, or history hash is
in the item. Nodes are not discoverable publicly. A receiver treats the item ID
as an untrusted hint, then uses the provider service and its verified frontier.
A PubSub service that cannot provide a publisher-selected item ID in a
payloadless notification is not a conforming notice route; use an authenticated
direct invalidation message with the same two fields rather than silently
dropping the version.

The direct-message fallback is a `headline` message from
`wave-provider@<home-domain>` to `wave-provider@<entitled-peer-domain>`, with an
empty body and exactly this one child:

```xml
<invalidate xmlns='urn:wave:provider:1'
            conversation='11111111111111111111111111111111@alpha.example'
            seq='6'/>
```

`seq` is a positive canonical decimal home sequence. The receiver checks the
authenticated sender account against the conversation home and its trust
policy, and checks that the destination is its own service account. Any extra
attribute, child, body, or message extension is rejected. A valid notice only
triggers catch-up from the receiver's verified frontier; even duplicate or
lower sequence values do not advance state by themselves.

Invitation notifications are distinct targeted control messages, sent only
after the matching add-participant event commits. They are addressed to the
invitee and carry only the id/home/inviter fields above. They do not include an
operation, content or access credential. Missed invitation notifications are
recovered by the invitee's normal membership inventory.

## 6. Private sub-conversation isolation

A child conversation remains a separately authorized object under ADR 0018 and
has the same home domain as its parent. Federation does not merge the two ACLs.
A provider learns a conversation ID, metadata or bytes only through a successful
membership inventory/history response authorized for a current local member of
that exact conversation. Parent membership does not authorize child inventory,
replication, invitation notification, subscription, drafts, or history; child
membership does not authorize parent access.

The child ID and anchor are present only in child history sent to an authorized
child member. The parent projection may expose a child link only to an actor who
is currently authorized for both objects. If a provider has one parent-only user
and a different child-only user, it may hold each authorized object but must
preserve the actor-level two-membership rendering rule. A third provider with no
current member in either object receives neither id, frontier, title, existence
answer, notice nor content. A guessed id has the same constant refusal as an
unknown id.

When the last local member of a provider is removed from an object, that
provider loses future access to it even if it remains authorized for the parent
or another child. Previously delivered bytes cannot be recalled. Revocation
changes future service authorization and local visibility; it does not rewrite
canonical history.

An authorized replica may forward creation of a new anchored child to the
parent's home even though the child is not yet in that replica's membership
inventory. The child id and anchor must name that same home, the replica must
currently be entitled to hold the parent, and the batch must contain only the
create followed by initial participant additions. The home checks the exact
actor's parent membership and role, anchor liveness, child nonexistence and
invitee provider trust, then commits all child events atomically or returns the
constant refusal. The accepted child events are returned to the creator's
provider through the existing batch response and then replicated under the
ordinary child membership rules. No parent event or placeholder is written.

## 7. T-701–T-706 implementation contracts

- **T-701 — canonical identifiers:** generate and validate the ID/domain rules
  in §1 at creation and reject malformed/noncanonical IDs or create payloads
  whose host differs from the ID. No local-ID migration or fallback resolution.
- **T-702 — home authority:** forward actor-scoped reads and immutable batches;
  bind the authenticated accepting provider to the ID's home; demonstrate that
  only home commits, assigns sequence/hash and returns retained duplicate
  receipts. Failure is retryable; no relay-created canonical event.
- **T-703 — XMPP identity and invitations:** mutually authenticated provider
  identity, default-deny peer policy, service discovery, targeted committed
  invitation notification, current-membership inventory, refusal and revocation.
  XMPP authentication is not conversation authorization.
- **T-704 — invalidation and catch-up:** `(conversation_id, seq)` only, lossy and
  duplicate-safe notices; authoritative reconnect/periodic sweep; complete
  contiguous replica pages; hash, gap and restart repair.
- **T-705 — provider service route:** neutral Wave provider API over authenticated
  service transport for membership, history and submit. XMPP carries no data
  protocol. Keep `WaveTransport`/`FederationAdapter` substrate-neutral.
- **T-706 — independent-provider gate:** run two providers with one user each
  and a third unauthorized provider; concurrent edits, duplicate submit, lost
  notices, link outage, process restart, catch-up and private child divergence
  must match fixture `0002-provider-federation.json`.

## 8. Security and operational limits

Provider-to-provider federation trusts each provider to authenticate its own
users and protect data delivered to its members. A compromised or malicious
provider can disclose bytes it was authorized to receive; federation cannot
recall those bytes. End-to-end encryption, provider-independent identity,
provider migration, multi-home writes, history compaction, and invitation
acceptance are outside this version and require a new decision. The home remains
available or edits wait; there is no split-brain failover. Resource limits and
pagination sizes are implementation requirements for T-705 and may be tightened
without changing authorization or history semantics.

## 9. Standards references

- [RFC 7622](https://www.rfc-editor.org/rfc/rfc7622) defines XMPP JID syntax
  and address preparation; Wave's persisted actor excludes the resource part.
- [RFC 6120](https://xmpp.org/rfcs/rfc6120.html) defines XMPP server identity
  validation and distinguishes strong SASL/TLS authentication from weaker
  server dialback. Wave requires strong authenticated identity for peers.
- [RFC 9525](https://datatracker.ietf.org/doc/html/rfc9525) defines TLS service
  identity verification; the discovered provider endpoint must match the
  conversation's canonical home domain.
- [XEP-0060](https://xmpp.org/extensions/xep-0060.html) defines PubSub access
  models and notification-only items. Persistent notification-only nodes carry
  publisher-selected item IDs while `deliver_payloads=false`; transient
  notification-only nodes do not have item IDs, which is why they cannot carry
  our version hint.
