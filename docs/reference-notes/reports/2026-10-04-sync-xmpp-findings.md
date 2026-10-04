# Report — findings from the `client-server-protocol` / XMPP digest

**Date:** 2026-10-04 · **Author:** research pass for T-007 · **Digest written:**
`docs/reference-notes/sync-and-xmpp.md` (1088 lines, 61 KB)

This is the report *about* that digest. The digest is the deliverable; this file
records what affects our stage-2 and stage-7 designs.

---

## 1. Wave's client/server protocol is a hollow document

Verified mechanically across every file in `reference/wave-specs/`: **`Bucket`,
`wfe`, `bundle`, `request id`, `client_id` appear zero times.**

The protobuf schema, the worked example flow, authentication, and `normalize()`
are all `TBD`. Apache Wave had these in `federation.protodevel` /
`ClientServerProtos`, which are not in the published whitepapers.

**Consequence for us:** the digest could not quote message shapes, because they
are not published. If we want them, someone must clone the archived source into
`~/src/ref/` (outside this repo — it is AGPL). **Do not treat recalled field
numbers as sourced.**

**The real Wave protocol source is `wavespec.rst` §Protocol Specification** —
fully specified, with `waveschema.rnc` (plus the HTML-only Appendix B noted in
the companion report). Everything about federation, acknowledgement and history is
there.

## 2. XEP-0060 has no ordering primitive whatsoever

Exhaustive search of the XEP: `sequence number`, `replay`, `catch up`, `resume`,
`gap` — **zero occurrences.**

§12.1 offers only an *informational* conceptual "ordered key-value store" where
order is explicitly subordinate to `max_items`, and **the oldest item is dropped**
when the window fills. The FIFO characterisation is conditional on unique
ItemIDs, which §12.9 says will collide.

**No "items after version N" query exists.**

This **confirms** ADR 0002 sub-decision 1 (XMPP sends invalidation notices only;
the receiver then fetches events from our own service) as the only thing PubSub
permits — not as a cautious workaround we chose.

## 3. This complicates ADR 0002 sub-decision 2 — Wave did not use PubSub as we describe

`waveschema.rnc` hardcodes `node="wavelet"` and `node="signer"`; the wavelet id
travels as an **attribute inside the item payload**. Wave used PubSub as a
**stateless RPC envelope over two fixed nodes**, then had to bolt version ranges,
hashes, deltas and commit notices into a private namespace
(`waveprotocol.org/protocol/0.2/waveserver`) **because PubSub could not carry
them.**

**There is an undecided fork here that ADR 0002 does not settle:**

- **Node-per-conversation** — PubSub-native, one node per conversation, natural
  access control per node. Our recommendation.
- **Wave's two fixed nodes** — fewer moving parts, but every Wave concept becomes
  a private namespace extension.

This needs recording in the stage-7 plan, not decided now.

## 4. Wave independently implemented our reconnect design

`wavespec.rst` §Update Stanzas: a resent `<wavelet-update/>` **MAY** omit the
`<applied-delta/>` elements but **MUST** resend the `<commit-notice/>`, and "it
is up to the receiver to request these".

Version number only, then fetch. Exactly ADR 0002 sub-decision 1, arrived at
independently a decade earlier.

## 5. Two XEP-0060 defaults are unsafe for us

- **`pubsub#access_model` defaults to `open`**, under which **any entity may
  retrieve items without subscribing**. Must be set to `authorize` / `whitelist`
  on every conversation node. This is a security default, not a tuning knob.
- **`pubsub#max_payload_size` defaults to 9216 bytes** — smaller than most of our
  operation batches.

## 6. PubSub's ACL vocabulary is binary — the unit is the node

There is no way to express partial access to one object. This **independently
justifies** ADR 0001 and stage 6's "private reply is a separate shared object"
over "a restricted scope inside a node". The ADR and the XEP agree.

## 7. MAM: a poor fit, and it says so itself

- §6.2: archive IDs have "no requirement for them to be numeric, sequenced or
  GUIDs".
- §6.3 Client synchronization: "it is possible that a client will receive messages
  while trying to synchronize… **Resolving this is beyond the scope of this
  specification**" — that is precisely the race our event log eliminates.
- §6.1.3: MAM's PubSub story is deferred to **XEP-0442**, which we have not
  fetched.

So ADR 0002's "MAM covers archived history" is thinner than it reads. Either
fetch XEP-0442 or soften the claim.

## 8. Two stage-0 items that are nearly free now and expensive later

Both are direct inputs to T-001, and both were taken from Wave's design:

1. **A chained `history_hash`**, exactly Wave's `SHA256(H(n-1) + delta)[0..20]`,
   with both endpoint hashes quotable on any history request. A bare `seq`
   cursor cannot detect that two ends disagree about the past; a 21-byte chain
   can, with no extra round trip.
2. **`event_id` as a content hash**, because XEP-0198 §4 admits "there is no way
   to prevent" duplicate resend. Idempotency keys must be derived, not random, if
   they are to survive a client that retries from a different process.

## 9. XEP-0198 — `h` is a stanza count

Not a hash and not an offset, which is exactly why Wave needed `history_hash` on
top of it. `<resume h=…>` points server→client while `<resumed h=…>` points
client→server; reading it backwards resends either nothing or everything.

`h` is **not durable**: on session expiry "the sequence number and any associated
state MAY be discarded". So Stream Management cannot be our resume mechanism
across reconnects to a *different* server process — only within one.

## 10. Attachments

Blob state (`uploadProgress`, `malware`, `stalled`) lives **in the shared
document** and arrives as ordinary operations. Download authorisation is a
**capability token inside that document**, so the blob server never needs to know
about membership.

Wave's dedup indirection exists "to prevent the leakage of information about the
existence of previously uploaded attachments" — i.e. an unindirected
`GET /blob/<id>` is an **existence oracle**. Worth copying at stage 8.

---

## Summary of actions for `wave`

| Action | Where |
|---|---|
| Read `wavespec.html` Appendix B before designing any stage-7 wire format | T-701+ |
| Note the node-per-conversation vs two-fixed-nodes fork | stage-7 plan; ADR 0002 does not settle it |
| Add chained `history_hash` | **T-001 — nearly free now** |
| Make `event_id` a content hash | **T-001** |
| Set `access_model` to `authorize`/`whitelist`, raise `max_payload_size` | stage 7 |
| Either fetch XEP-0442 or soften the MAM claim | ADR 0002 errata |
| Clone archived source into `~/src/ref/` if we need Wave's real client/server protos | T-202 |