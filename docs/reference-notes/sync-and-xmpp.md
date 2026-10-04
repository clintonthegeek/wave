# Sync, transport, and XMPP

A digest of `reference/wave-specs/client-server-protocol.rst`, `attachments.rst`,
`wavespec.rst` §Protocol Specification, and XEP-0060, XEP-0313, XEP-0198. Our
terms are marked **[ours]**. Where Wave's term and ours differ, ours wins — see
`docs/specs/0001-wave-0.1-protocol.md` (to be written) and ADR 0002.

This is a digest, not a spec. If it disagrees with the fetched source, the
source is right and this file is a bug. Where the source says nothing, this file
says nothing either, and says so.

---

## 0. Read this first: two of the six sources are hollow

`client-server-protocol.rst` (v2.0, May 2010) is a skeleton. Every section that
would tell us how to talk to a server is `TBD`: transport errors and timeouts,
`normalize()`, the entire protocol buffer schema, the example flow, security,
`Closing a wave`, `Search`, wave-id entropy. It admits as much:

> "This current draft only covers a small subset of the functionality that is
> required to build a full client... There are many things that are not covered by
> this specification at this time, such as authentication, authorization, how a
> client determines which server to talk to, or which port to use." — §Editorial
> Notes, §Scope

**The `Bucket` message and the request-id correlation mechanism appear nowhere in
the fetched corpus.** Verified by exhaustive string search across all of
`reference/wave-specs/*`: `Bucket`, `wfe`, `bundle`, `request id`, `RequestId`,
`client_id` — zero occurrences. Apache Wave had these (the Java client used a
`Bucket` per wavelet inside a `Bundle` request, correlated positionally), but they
live in `federation.protodevel` and `ClientServerProtos`, not in any published
whitepaper. **Do not treat any recollection of `Bucket`'s field numbers as
sourced.** If we want them, the honest route is to clone Apache Wave into
`~/src/ref/` (permitted by `AGENTS.md`, never vendored) and read the `.proto`.

**Consequence for stage 2:** the published client-server protocol gives us a
*shape* — bidirectional, JSON, one message per frame, open → submit → update — and
nothing else. The details we invent, and we should invent the ones we want.

`wavespec.rst` is the opposite: §Protocol Specification is fully specified, with
exact stanza examples and a Relax NG schema in `waveschema.rnc`. **That section,
not the client-server whitepaper, is the real Wave protocol source**, and most of
this note is about it.

## 1. The client-server protocol as actually specified

### 1.1 Transport and framing

> "The connection is handled by the WebSockets protocol. After the connection is
> initiated Wave messages are sent between the client and server encapsulated in
> WebSocket frames. Each message occupies a single frame." — §Transport

Rationale: WebSockets "provides the two-way communication channel needed to
efficiently handle wave messages, while being light weight and targeted to
browsers, which are considered a primary platform for client developers."

One message per frame, no multiplexing, no fragmentation logic of our own.
**Reusable at stage 2, in full** — the same reason it was Wave's: a browser opens
it without a proxy, and Qt has `QWebSocket`.

Versioning is per-message, not negotiated: "if the server does not understand the
version sent it closes the connection" (§Protocol Version). **[ours]** Send the version once, in the open message, and refuse
to continue on mismatch with a readable error rather than a silent close. This is
the one place where Wave's ceremony is actively worth dropping.

### 1.2 The four message types

> "There are two kinds of Wave requests, ProtocolOpenRequest and
> ProtocolSubmitRequest. Communication begins when a client sends a
> ProtocolOpenRequest to the server with the id of a Wave it wishes to monitor
> and/or mutate. After opening a wave the client may send ProtocolSubmitRequests
> to the server to manipulate the wave. The server will send ProtocolWaveletUpdates
> to the client as the server representation of the wave changes."
> — §Message Flow

**`ProtocolOpenRequest`** — "contains a wave id and a wavelet_id_prefix. Those two
determine the set of wavelets that the client will be notified of changes to."
Plus prefix shortening ("with the empty string matching all wavelets in the given
wave") and a capability flag: "The client can indicate if it supports snapshots
when it sends a ProtocolOpenRequest."

**`ProtocolWaveletUpdate`** — unsolicited server→client stream:

> "In response to a ProtocolOpenRequest the server may send any number of
> ProtocolWaveletUpdate messages. The ProtocolWaveletUpdate may contain a snapshot
> of the current wave state or it will contain one or more ProtocolWaveletDelta
> messages... it will only be sent on the first ProtocolWaveletUpdate, and will only
> be sent if the client has indicated in its ProtocolOpenRequest that it supports
> receiving snapshots."
>
> "ProtocolWaveletUpdate messages will only be sent for wavelets that the client is
> an explicit participant in."

**`ProtocolSubmitRequest`** — client→server mutation:

> "This message contains a ProtocolWaveletDelta which the client requests the
> server to apply to a wave. **Only one submit per wavelet may be outstanding at
> any one time.** The client specifies which version to apply the delta at, and the
> client is expected to transform deltas pending for submission against deltas
> received in ProtocolWaveletUpdates from the server. ProtocolWaveletDelta's are
> applied atomically and either fully succeed, or the whole delta will fail."

**`ProtocolSubmitResponse`** — "acknowledges the ProtocolSubmitRequest and if the
delta was successfully applied it also supplies the ProtocolHashedVersion of the
wavelet after the delta, which the client will need to successfully submit future
deltas to the wavelet."

### 1.3 Ordering and handshake rules

The client "MUST NOT send mutations for a wave id that it has not issued a
ProtocolOpenRequest for", and "must wait for the server to acknowledge the
ProtocolOpenRequest before sending ProtocolSubmitRequests for the given wave **as it
needs to include the document hash with each ProtocolSubmitRequest**" (§Message Flow).
Opening errors come back "in a ProtocolWaveletUpdate", not a separate channel.

Keep three:

- **Open is a subscription, not a fetch** — it registers interest, and updates then flow
  unsolicited. That is the point of a persistent object. **[ours]** Stage 2's open
  message carries a conversation id and a cursor, not a request for a document dump.
- **The client must know the current version before it may write** — but as a value it
  caches, not a blocking handshake. Wave enforced it with a synchronous
  open/acknowledge round trip; **[ours]** take the version from the open response.
- **Errors arrive on the update stream**, not a separate channel: one inbound message
  type, discriminated.

Drop four:

- **"Only one submit per wavelet outstanding"** — a consequence of OT
  transform-against-incoming, which we do not have. Stage 2 is
  `ReplaceBody(expected_revision, body)`, stage 4 is CRDT, so pipelining is safe and
  serialising is a latency tax for nothing.
- **Client-side transformation** — "the client is expected to transform deltas pending
  for submission" is the OT engine leaking into the client, which `wave-impetus.md`
  exists to prevent.
- **`wavelet_id_prefix`** — it exists so one client can watch a subset of a wave's
  wavelets, a wave/wavelet-split artefact. With the split collapsed (ADR 0001) a
  client watches what it participates in. Keep the `supports_snapshot` boolean.

### 1.4 Protobuf-as-JSON serialisation

§Serializing Protocol Buffers as JSON: root object is JSON; `repeated` → array;
`required` → always emitted; `optional` → only if present; `string` → JSON string;
`int` → JSON number; **`bool` → "a JSON number with a value of 1 for true and 0
for false"**; `enum` → JSON string of the value; `bytes` → hex-encoded string;
nested messages recurse. `normalize()` is TBD.

**Skip entirely.** We are Qt 6 C++, not a browser: use CBOR or JSON with a real
encoder. The bool-as-number rule is a trap for JavaScript clients that will
silently send `"false"` and be misread as truthy. The one durable idea — that a
wire message *is* a serialised schema message rather than an ad-hoc document, so
the schema lives in one place — is satisfied by CBOR over a declared struct. Not
worth a protobuf dependency.

## 2. Ack, read state, and commit

### 2.1 The client-server protocol says nothing about read state

No read-state, no `blip_read`, no acknowledgement-of-application message in
`client-server-protocol.rst`. "acknowledg*" appears exactly once, in
§ProtocolSubmitResponse, and means "your submit was applied".

Wave's actual read-state design lives in the federation spec, and it is a
different object entirely:

> "per-user data for a user in a wave, such as the user's read/unread state for
> the wave, is stored in a user-data wavelet in the wave with the user as the only
> participant. The user-data wavelet only appears in this user's wave view."
> — `wavespec.rst` §Wavelets
>
> "user-data is not federated, i.e., not shared with other wave providers."
> — §Wave Service Architecture

**[ours] This is the one Wave decision we explicitly do not copy**, as
`wave-model.md` §2 says: `last_seen_event_seq` per (user, conversation) as ordinary
server state. A user-data wavelet costs a wavelet, a participant set, an ACL and an
OT domain to express an integer. The federated log already carries the sequence
number, so read state is a comparison, not a document.

### 2.2 What Wave did have: delivery ack and commit notice

Two distinct things. Conflating them is the classic mistake.

**Delivery ack** — XEP-0184 receipts, per stanza, no semantics: "The wavelet update
response is an XMPP receipt of the form specified in XEP-0184." The exchange is a
`<received xmlns="urn:xmpp:receipts"/>` message (§Update Stanzas). That is "I got
the bytes". It says nothing about durability or application.

**Commit notice** — Wave's actual "it is on disk" signal, and the genuinely good
idea in this part of the protocol:

> "A `<commit-notice/>` element... is used to indicate that the wave server has
> committed deltas up to this point. 'version' -- REQUIRED attribute... 64-bit
> integer to base 10." — §Commonly used elements. In a history response it is
> "indicating that some range of the returned deltas has not been committed to
> persistent storage by the hosting wave server" (§History Response).

**[ours] This maps cleanly onto a `committed_through` column on the event log, and
it is the difference between "the server said yes" and "the server will still say
yes after a crash".** Stage 5's story — local-first, optimistic apply, outgoing
queue — needs exactly this: render immediately, yet know unambiguously when an edit
became durable.

**Its second job is a working demonstration of ADR 0002 sub-decision 1:**

> "When the requester is resending updates after reconnecting a XMPP stream, the
> `<wavelet-update/>` MAY omit the `<applied-delta/>` elements but MUST resend the
> `<commit-notice/>` elements. In this case the `<commit-notice/>` informs the
> receiver of the existence of updates, and it is up to the receiver to request
> these using a `<history-request/>` on a service stream." — §Update Stanzas

On reconnect the sender sends nothing but a version number; the receiver fetches the
payload. Wave shipped that, and it is exactly the shape we intend at stage 7.

### 2.3 The rolling history hash

Every version is paired with a hash, not bare:

> "A `<hashed-version/>` element contains the version and history hash pair of a
> wavelet... The initial hash value H(0) is the wavelet-name. The hash value H(n) is
> computed as SHA256( H(n-1) + delta )[0..20]. The '+' operator means that the hash
> and the delta are concatenated." — §hashed-version

Truncated to 21 bytes of SHA-256, chained over applied deltas. Its purpose is
implicit in its use: every history request carries a start **and**
start-version-hash (§4.6), so the responder can detect that the requester's idea of
the past disagrees with its own.

**[ours] Adopt this in stage 0's spec, cheaply.** A bare `seq` cursor answers "give
me events after 41"; it cannot answer "you and I disagree about what happened at
41". A chained hash over the canonical event encoding answers both and catches a
diverged log on the first history fetch instead of at some indeterminate later
point. Cost: one column, five lines. **This is the single most reusable thing in
this note.**

The submit response echoes it — `<submit-response application-timestamp="1234567890"
operations-applied="2"><hashed-version history-hash="..." version="1234"/>` — and
includes an honest admission:

> "'error-message' -- OPTIONAL string attribute containing an error message if the
> an error occurred while applying the delta. Note it's possible to partially apply
> a delta, in which case the error message will be present."

**[ours] Reject that.** Our batches are all-or-nothing at the storage layer (one
SQLite transaction), so `partially applied` is a state we cannot represent and
must not accept from a peer either. If a batch fails it is rejected whole and the
sender's cursor does not move.

## 3. Attachments

### 3.1 The model: metadata is a document, bytes are an HTTP fetch

> "Attachments are represented within a wave by an XML document, allowing changes
> (in upload progress, for instance) to be propagated to all users on the wave. Each
> attachment has a corresponding thumbnail image... Attachments are uploaded by the
> wave client using HTTP POST, and download of both attachments and their thumbnails
> is done using HTTP GET." — §High level summary

**The blip reference is a typed node at the insertion point**, not an attribute on
text: "The blip in which the attachment was inserted also contains an XML node which
references the attachment, located at the insertion point of the attachment. This
XML element (known as the embed) is a placeholder for the thumbnail to be rendered
and takes the form::

  `<w:image attachment="attachment id"><w:caption>the thumbnail caption</w:caption></w:image>`"

**Metadata lives in a separate data document, one per attachment per wavelet** — and
that copy is why no special wave-load path is needed:

> "Storing this metadata in the wavelet means that we don't have to do anything
> special at wave load time to ensure that the client has a copy of the attachment
> metadata. Whenever the attachment server makes a modification to the attachment
> metadata, it pushes out the change to all relevant wavelets."
>
> "This copy of the metadata is represented by an XML sub-document on a data document
> within the wavelet. The ID of the Data Document is based on the attachment ID such
> that there is exactly one attachment data document for each attachment on a given
> wavelet." — §Schema

The RNC in the spec, in full:

```
element attachment {
  attribute attachmentId { text },
  attribute uploadProgress { xsd:integer },
  attribute attachmentSize { xsd:integer },
  attribute malware{ 0, 1 },
  attribute stalled { 0, 1 }? // default = 0
  attribute filename { text },
  attribute mimeType { text },
  attribute downloadToken { text },
  element thumbnail { attribute width, attribute height,
                      attribute clientGenerated }?
  element image { attribute width, attribute height }?
}
```

Note `uploadProgress`, `malware`, `stalled`. **Attachment state is part of the
shared conversation state and arrives as ordinary document operations.** That is
the load-bearing decision, and it is worth copying in spirit.

### 3.2 The upload dance, the HTTP surface, authorisation

Fourteen steps in §Example creation flow. The shape:

1. Client generates a globally unique attachment id.
2. Client generates and uploads a **thumbnail first** and renders it locally;
   "other clients seeing the `<image>` tag will display an empty thumbnail frame".
3. Thumbnail upload returns success; the metadata document appears on the wavelet.
4. Client POSTs the real bytes. "Steps 8-14 may happen in parallel with 3-7."
5. Server re-encodes images "to prevent XSS attacks", scans for malware, generates a
   thumbnail if none arrived, then updates the metadata document.

So: **optimistic render, smallest useful payload first, scanning in between,
metadata document as the single source of truth about blob state.** The client never
waits on the server to show something.

Create requires `attachmentId`, `waveletName`, `uploadType` (0 attachment / 1
thumbnail); optional `complete`, `thumbnail_width`, `thumbnail_height`, `fileName`.
Upload for chunks needs `attachmentId`, `offset`, optional `fullSize`. Download needs
`attachmentId` and `downloadToken`, with "Requests for thumbnails / attachments are
sent on different URLs, but otherwise look identical." Responses are
`{"responseCode":..., "errorMessage":"..."}` with codes `0 (OK)`,
`1 (INVALID_TOKEN)`, `2 (INVALID_REQUEST)`, `1000 (INTERNAL_SERVER_ERROR)`, and a
candid note on why the custom codes exist at all: "due to limitations with
cross-domain POSTs, the JSON response codes are used in preference" over HTTP status
(§Uploading).

No pipelining: "An upload request may not be sent until the upload request (or create
request) for the previous chunk has been acknowledged. That is, we don't currently
support pipelining. Chunks must not overlap." Create is idempotent: an existing
record with an unlinked `waveletName` is linked to the new wavelet, and "Other
fields which are already present in the existing attachment will be ignored."

**Authorisation is a capability token in the shared document:**

> "In order to write the corresponding attachment data document into an associated
> wavelet, the user must be a participant on that wavelet."
>
> "Downloads are authenticated using a download token which is stored in the
> attachment data document on the wavelet. Thus to download an attachment or a
> thumbnail, the user must at some point in time have had access to both the
> attachment id and the download token." — §Authentication / Authorization

Neat consequence of "metadata is a document", and it satisfies our standing rule
(authorisation is the server's job) without a membership check on the blob server:
that server never needed to know about conversations, and it still cannot serve a
non-participant, because a non-participant never receives the token.

**Deduplication keeps an indirection, for one reason beyond efficiency:**

> "We maintain a level of indirection for these large blobs, so that we don't have to
> update the pointers upon duplicate detection **and to prevent the leakage of
> information about the existence of previously uploaded attachments**."
> — §Duplicate elimination

An unindirected `GET /blob/<id>` returning 200 for content somebody else already
uploaded is an existence oracle.

### 3.3 What we take

**[ours] Stage 8, in one paragraph:**

- A **typed document node** in the conversation (AGENTS.md: "no HTML blobs, no
  untyped payloads" — an image embed is exactly the thing that must be typed), plus a
  **separate blob record** reached by HTTP.
- **Blob state lives in the event log** as `AttachmentMeta {id, size, sha256, mime,
  filename, state, scan_state, download_token}` edits — `state` for Wave's
  `uploadProgress`/`stalled`, `scan_state` for `malware`. Wave's reasoning is unchanged
  by our substrate: a shared object several people are looking at must be able to say
  "this upload is 40% done" and "this file is quarantined" with no second round trip.
- **Upload is optimistic**, placeholder rendered immediately; thumbnail-first
  generalises to "smallest useful payload first".
- **Authorisation by capability token in the document** — copy the mechanism verbatim.
- **Content-address the blob store with an indirection** so dedup cannot become an
  existence oracle.
- **Skip**: `waveletName`, Bigtable, the RPC-internal-agent story, the Gears/HTML5
  multipart branch (Qt has real multipart), `complete`/`fullSize` as separate flags,
  and the JSON response codes — those existed for 2009 browser cross-domain POST
  limits, and Qt is not a browser.

**Stage 2 relevance: none.** Attachments are stage 8. What stage 2 must get right is
what they depend on: a typed node in a block sequence referencing an external object
by id, whose reference survives edits elsewhere in the document. That is content
addressing, and we already decided it.

## 4. XEP-0060 PubSub

### 4.1 ADR 0002's claim, checked

ADR 0002 sub-decision 2 calls XEP-0060 "the preferred low-level primitive past the
prototype: named nodes, publishers, subscribers, event broadcasts. Structurally far
closer to 'subscribe to changes in a hosted object' than ordinary messaging."

**Correct about the spec; misleading about Wave's practice.** PubSub genuinely does
model "subscribe to changes in a named hosted object" — that is its core model. But
see §4.6: Wave did not use it that way at all.

### 4.2 The core model

> "The focal point for publication and subscription is a 'node' to which publishers
> send data and from which subscribers receive event notifications. **Nodes can also
> maintain a history of events** and provide other services that supplement the pure
> pubsub model." — §1.1 Overview

Node types are only two (§4.4): *Leaf* ("contains published items only... the most
common node type") and *Collection* (nodes/collections, no items; XEP-0248).

The two event dimensions (§4.3) are node config fields with non-obvious
consequences. `pubsub#persist_items` selects persistent vs transient;
`pubsub#deliver_payloads` selects notification-only vs payload-included:

> "Persistent Node: Publish request MUST include an `<item/>` element, which MAY be
> empty or MAY contain a payload; **even if publish request contains a payload,
> pubsub service MUST NOT include the payload in event notifications**"
>
> "Transient Node: Publish request MUST NOT include an `<item/>` element; payload is
> not included in publish request or event notifications, **although event
> notifications MUST include an empty `<items/>` element**; item ID is neither
> provided in publish request nor generated by pubsub service"

**A transient notification-only node is exactly our stage-7 invalidation notice**,
and PubSub has first-class vocabulary for it — §1.2's "even simpler example", a
doorbell:

```xml
<message from='pubsub.shakespeare.lit' to='francisco@denmark.lit'>
 <event xmlns='http://jabber.org/protocol/pubsub#event'>
  <items node='elsinore/doorbell'/>
 </event>
</message>
```

Wave used precisely this in `wavespec.rst` for its commit-notice-only resend. Two
independent implementations of the same idea, three years apart, both reaching for
"notify without payload".

### 4.3 Publishing models, affiliations, retrieval

`pubsub#publish_model` (§16.4.4 `pubsub#node_config` FORM_TYPE), default
`publishers`: `publishers` (only publisher-affiliated entities may publish),
`subscribers` (any subscriber may), `open` (anyone).

The privilege lattice is §4.1 Affiliations Table 1 — Subscribe / Retrieve / Publish /
Delete item / Purge / Configure / Delete node:

| Affiliation | Subscribe | Retrieve | Publish | Delete item | Purge | Configure | Delete node |
|---|---|---|---|---|---|---|---|
| Owner | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| Publisher | Yes | Yes | Yes | Yes* | Yes* | No | No |
| Publish-Only | No | No | Yes | Yes* | No* | No | No |
| Member | Yes | Yes | No | No | No | No | No |
| None | Yes | No | No | No | No | No | No |
| Outcast | No | No | No | No | No | No | No |

> "Publish-Only: An entity that is allowed to publish items to a node but that is
> not allowed to receive notifications. (This affiliation is useful in the context of
> nodes that do not have an open access model when automated entities need to
> generate notifications on behalf of the owner.)" — §2 Glossary

**[ours]** Natural mapping: one node per conversation, `publish_model =
publishers`, publishers = participants; a gateway or bot writing on a user's behalf
takes `publish-only`; a read-only user takes `member`. A genuinely good fit, and the
one place PubSub's model beats XMPP messaging. Note the state machine (§4.1 Table 2)
is **owner-driven and one-directional** — every escalation out of `outcast`/`none`/
`member` is "Owner adds entity to X list". **There is no self-service affiliation
escalation**, which is exactly what stage 6's sub-conversations need.

Retrieval (§6.5) is the complete set of primitives:

| Ask for | Mechanism |
|---|---|
| All items | `<items node='...'/>` |
| Some items | RSM (XEP-0059) `<first index='0'>`, `<last>`, `<count>` |
| The last published item | service MAY return it even with `persist_items=false` |
| Specific items by id | `<items node='...'><item id='...'/>...` — MUST allow multiple |
| The N most recent | `max_items='2'` |

With a caveat that makes the last row conditional: "**Batch publication renders the
concept of 'last published item' problematic**; therefore, if information coherence
is needed, a publisher SHOULD publish items in separate requests rather than in
batch mode" (§12.11). There is **no "items after version N"**, no range query, no
`since`, no cursor, no `start-version`. `max_items` gets the newest N — useless when
you hold 3 of 900 and want 4 through 900.

### 4.4 Ordering, retention, and the absence of a log

**Stated plainly, because it is load-bearing for stage 7: XEP-0060 has no reliable
total order and no replay-from-sequence-number primitive.**

Verified by exhaustive string search over the rendered XEP: `sequence number`,
`sequence-number`, `replay`, `catch up`, `catch-up`, `resume`, `out of sequence` and
`gap` occur **zero times in the document**. There is no ordering primitive anywhere
in it.

What the spec offers instead is a *conceptual* data model, carefully hedged:

> "Note that **this section describes such a conceptual model for informational
> purposes only and does not define any requirements about how, where or in what
> format an implementation actually stores data.**
>
> A persistent pubsub node may be viewed as an **ordered key-value store**, where the
> ItemIDs are the keys, and the item payloads are the values. The order of items is
> publication order... The order is of most importance when the **max_items** option
> is used to limit the number of items on the node. When the limit is reached, the
> oldest item may be dropped from the node according to the configured policy."
>
> "If published ItemIDs are always unique, a persistent node may also be viewed as a
> kind of 'first in, first out' (FIFO) queue." — §12.1 Data Model

Read that carefully. "Ordered" means **publication order inside a bounded retention
window**, and the order is explicitly subordinate to `max_items`: when the window is
full the *oldest item is dropped*. The FIFO characterisation is conditional on unique
ItemIDs, which §12.9 then spends three paragraphs telling you will collide: "If a
publisher publishes an item and the ItemID matches that of an existing item, the
pubsub service MUST overwrite the existing item and generate a new event
notification."

ItemIDs are opaque strings with no ordering semantics of their own. Two providers
have no shared notion of which publish arrived first. Therefore:

- **No total order across publishers.** Confirmed by absence.
- **No replay.** Items age out via `pubsub#max_items` (default `10` in the §8.3.3
  example) and `pubsub#item_expire` (default `604800` seconds — one week). Once gone,
  gone. A subscriber offline for a fortnight has no protocol-level way to ask what it
  missed; it can only fetch the current item set.
- **"Last published item" is not "latest state."** §4.3/§12.10: a service MAY cache
  exactly one item, and whether it is even sent is config
  (`pubsub#send_last_published_item`: `never` / `on_sub` / `on_sub_and_presence`).
- **Delivery is push, per-stanza, with no subscriber-side batching primitive.**
  §12.11 batching is a *publisher* convenience, explicitly incompatible with
  coherent "last item" semantics.

**What this means for ADR 0002 sub-decision 1.** XMPP-carries-a-notice-then-fetch is
not a workaround for PubSub's limitations; it is the only thing PubSub's model
permits. A PubSub node holding our event log would still have to be told never to
expire items, would still offer no way to ask for events after sequence *N*, and would
still not order two providers' concurrent publishes. **Fetching from our service is the
design, not a shortcut around one.**

**[ours]** Corollary for the stage-7 protocol: the notice should carry enough to decide
whether to fetch at all — conversation id, `version`, ideally the `history_hash` at that
version (§2.3). A receiver at version *V* with hash *H* getting a notice for *V′*/*H′*
can usually skip the fetch; it cannot fetch the delta from the notice.

### 4.5 Node configuration vs subscription options

Two forms, and the split is the mechanism by which "one conversation, many readers
with different needs" is expressed.

**Node configuration** (`pubsub#node_config`, owner-only, §8.2) — §16.4.4:
`pubsub#title`, `pubsub#description`, `pubsub#deliver_notifications`,
`pubsub#deliver_payloads`, `pubsub#notify_config`, `pubsub#notify_delete`,
`pubsub#notify_retract`, `pubsub#notify_sub`, `pubsub#persist_items`,
`pubsub#max_items`, `pubsub#item_expire`, `pubsub#subscribe`,
`pubsub#access_model`, `pubsub#roster_groups_allowed`, `pubsub#publish_model`,
`pubsub#purge_offline`, `pubsub#max_payload_size`,
`pubsub#send_last_published_item`, `pubsub#presence_based_delivery`,
`pubsub#notification_type`.

**Subscription options** (`pubsub#subscribe_options`, per-subscriber, §6.3) —
§16.4.2: `pubsub#deliver` (on/off), `pubsub#digest` + `pubsub#digest_frequency`,
`pubsub#expire` (a lease), `pubsub#include_body`, `pubsub#show-values`
(away/chat/dnd/online/xa), `pubsub#subscription_type` (items|nodes),
`pubsub#subscription_depth` (1|all).

**[ours] Right shape, right split.** Node config says what this conversation *is*
(who may publish, how much history the service keeps, whether notices carry
payloads). Subscription options say what this *reader* wants (deliver or not, show
values, a lease that expires when the lid closes). "Quiet this conversation" and
"notify me only while I'm at the desk" are subscription options; "only participants
may write" is node config. Keep the split.

`pubsub#presence_based_delivery` deserves attention because it is what makes XMPP
unsuitable as a *delivery* mechanism: "Implementations of pubsub MAY deliver event
notifications only when the subscriber is online... the pubsub service needs to
subscribe to the subscriber's presence and check the subscriber's current presence
information before sending any event notifications" (§12.6). And §12.7: "Sending
events to users of existing XMPP servers may force event notifications to be routed
to offline storage for later delivery... This may not always be desirable."

**Design constraint for stage 7: XMPP is an unreliable, best-effort hint channel.**
Events must never be delivered only via presence-gated or offline-stored
notifications, or a laptop that was asleep silently loses edits. Same reason our
design has the receiver *fetch* after being notified. Consistent.

Also note `pubsub#max_payload_size`, default `9216` in the §8.3.3 example. Small. If
we ever did put payloads in the notice, 9 KB is the ceiling.

### 4.6 Access control, retraction, and what Wave actually did

Five access models, "in order of openness" (§4.5): `open` ("any entity may subscribe
to the node... and any entity may retrieve items from the node (i.e., without being
subscribed); this SHOULD be the default access model for generic pubsub services"),
`presence` (subscribed to owner's presence, "from" or "both"), `roster` (plus a named
roster group), `authorize` ("The node owner must approve all subscription requests,
and only subscribers may retrieve items"), `whitelist`.

**[ours] Two cautions, both pointing the same way.**

1. **`open` is the default, and under `open` anyone can read the items without
   subscribing.** We must set `pubsub#access_model = authorize` or `whitelist` on
   every conversation node. This is not a detail: the protocol's default
   configuration is insecure for our use, and a provider that forgets leaks
   conversations.
2. **The ACL vocabulary is binary.** The unit is the *node*. To say "Alice can read
   this conversation but not that one", or "Carol participates in the parent but the
   private reply node denies her" (our stage 6 requirement), the only move is a
   **separate node with its own ACL**. Which is exactly what ADR 0001 decided for the
   wave/wavelet split, and exactly what stage 6's "private reply is another shared
   object with its own participant set" means. **PubSub per-node ACLs give us no way
   to express partial access to one object** — that is why our sub-conversation is a
   separate node and not a scope inside a node. ADR 0001 and PubSub agree, and the
   agreement is not a coincidence.

Affiliations key on **bare JIDs only**: "All affiliations MUST be based on a bare
JID... instead of a full JID." **[ours]** Fine — our participant set is people, not
resources. `outcast` is the ban and is a first-class affiliation; worth having at
stage 6.

**Retraction** (§7.2): support is RECOMMENDED, not REQUIRED. "The `<retract/>`
element MUST possess a 'node' attribute, MAY possess a 'notify' attribute, and MUST
contain one `<item/>` element; the `<item/>` element MUST be empty and MUST possess an
'id' attribute." Notification, if requested: "The syntax is identical to event
notifications except that instead of an `<item/>` element, the `<items/>` element
includes a `<retract/>` element" → `<items node='...'><retract id='...'/></items>`.

**[ours] This is the one PubSub feature we should take almost unchanged.** Our log
cannot delete an event (that would break replay and invertibility), so
`DeleteBlock(block_id)` is an event marking a block gone; a subscriber who already
applied it needs to be told to re-read, and `<retract id=.../>` is precisely that. Pair
with `pubsub#notify_retract = true`. The affiliation table's asterisk is the right
instinct — "A service MAY allow any publisher to delete / purge any item once it has
been published to that node... This behavior is NOT RECOMMENDED for the publish-only
affiliation" — so **[ours]** a participant may delete any block in a conversation they
can edit, not only blocks they created. Retraction does require `persist_items` ("The
node does not support persistent items" is an error condition); fine, our
conversation node persists events.

**Worth noting for later** — §6.1.5 Publishing Options lets a publisher attach
preconditions to a single publish: "Each form field denotes a precondition to
publishing the request... it MUST reject the publication upon encountering unknown
fields", failing with `<conflict/>` / `<precondition-not-met/>`. A cheap
optimistic-concurrency assertion on the Pubsub path itself, independent of our version
check. Defence in depth; decide later.

**Now the complication.** From `wavespec.rst` §Protocol Specification: "All
communication except wavelet updates are sent via PubSub [XEP0060] events. Wavelet
updates are sent using Message stanzas." And the node names are **hardcoded
singletons**, per `waveschema.rnc`:

```
history-request = element iq {
  ...
  element pubsub:items {
    attribute node { text },          # set to "wavelet"
    element wavesrv:delta-history { ... }

signer-get-request = element iq {
  ...
  element pubsub:items {
    attribute node { text },          # need to be hardcoded value "signer"
```

Every history request in the protocol goes to a node literally named `"wavelet"`.
Every signer exchange goes to a node named `"signer"`. The wavelet being discussed
travels as an **attribute** (`wavelet-name`) inside the item payload, not as node
identity. **Wave used PubSub as a stateless RPC envelope over two fixed nodes, not as
"a hosted object you subscribe to."** The full history request (§History Request):

> "The `<delta-history/>` element is used within a PubSub [XEP0060] event. It is sent
> by a federation remote to request wavelet operations from the hosting wave
> providers. The response by the host provider's federation host will contain the
> operations for the requested version range."
>
> Attributes, all REQUIRED unless noted: `wavelet-name`; `start-version` (inclusive,
> "the start version MUST fall on a delta boundary"); `start-version-hash`;
> `end-version` (exclusive, same boundary rule); `end-version-hash`;
> `response-length-limit` (OPTIONAL, "measured as the aggregate number of characters
> in the XML serialization of the applied deltas", and "the responder is advised but
> not required to respect the limit").

Every capability §4.4 found missing from XEP-0060, Wave bolted on as a private
namespace: version ranges, hashes, deltas, commit notices, truncation.

**What this means, honestly.** ADR 0002's *reasoning* survives — PubSub's abstract model
really is closer to "subscribe to changes in a hosted object" than XMPP messaging. But
Wave's implementation is evidence that putting your protocol inside PubSub item payloads
is the road to a private namespace: the
`http://waveprotocol.org/protocol/0.2/waveserver` namespace exists *because* PubSub could
not carry deltas, versions or commits. Read `waveschema.rnc` and you see a protocol that
is XMPP-shaped but is not XEP-0060. **So there is a decision to make explicitly at stage
7** — not a contradiction of the ADR, but the ADR does not settle it:
  1. **PubSub-native.** One node per conversation. Publish an invalidation notice as
     the item payload (`{conversation, version, history_hash}`), transient /
     notification-only, `access_model=authorize`, `publish_model=publishers`.
     Subscribe/unsubscribe maps to participant add/remove. History comes from our
     service. Everything stays inside XEP-0060; no private namespace; a stock PubSub
     service could front a conversation.
  2. **Wave's way.** Two fixed nodes, everything in our namespace. Maximum control, no
     dependence on implementation quirks — and a protocol that is not PubSub.

  **[ours] Option 1**, which is what the ADR already implies: it keeps the
  subscription model honest (participants are subscribers, ACLs are node ACLs) and
  keeps `FederationAdapter` genuinely substitutable. Option 2 is the fallback if a
  target PubSub implementation misbehaves. **Whichever we pick, write it into the
  stage-7 plan as a decision with the alternative recorded** — this is exactly the
  kind of thing that rots silently if it lives only in a spec's whitespace.

**One more Wave detail worth stealing** — the `wavelet-name` encoding (§wavelet-name):

> "These components are encoded into a single string in the format of a an absolute
> URI. The wavelet id domain is used as the host part (since this is where the wavelet
> is hosted). The wave id is used as the first path element, which contains the wave id
> domain if it does not match the wavelet id domain, in this case it is prepended to a
> unique identifier with a '$' delimiter... URI generic delimiter characters
> (:/?#[]@) appearing in the id parts must be percent-escaped."
>
> "For example, a 'wavelet-name' might be
> 'wave://initech-corp.com/acmewave.com$w+4Kl2/conv+3sG7'... If the wavelet was hosted
> at 'initech-corp.com' and the wave had also been started on that domain, the
> 'wavelet-name' would be 'wave://initech-corp.com/w+4Kl2/conv+3sG7'."  (sic)

**[ours]** Our stage-7 id is `uuid@example.net` naming a home provider. For the *node
name* we need something that survives being a PubSub NodeID and being compared as a
string. `wave://<home-domain>/<uuid>` is the generalisation, with the second domain
dropped because ADR 0001 collapsed the split. Use it, percent-escape, and state the
canonical form in the stage-7 spec — XEP-0060 compares NodeIDs by string equality
and defines no normalisation rule.

Wave also signed deltas and exchanged X.509 chains over PubSub (§Get Signer, §Post
Signer): "Before its first submit request to a hosting wave server, a remote wave
server MUST supply the certificate chain". And it is candid that this was unfinished:
"More details on signing are still to be added to this document." **[ours] Skip.**
ADR 0002 already assigns authentication to XMPP; s2s TLS plus XMPP authentication is
where our integrity story comes from. Revisit if that proves insufficient; do not
design it now.

## 5. XEP-0313 MAM

### 5.1 What it is

> "It is a common desire for users of XMPP to want to store their messages in a
> central archive on their server. This feature allows them to record conversations
> that take place on clients that do not support local history storage, to
> synchronise conversation history seamlessly between multiple clients, to read the
> history of a MUC room, or to view old items in a pubsub node." — §1 Introduction

Designed against client history needs: "Automatic history synchronization between
multiple clients", "Calendar-based on-demand display of historic messages",
"So-called 'infinite' scrollback".

### 5.2 Genuinely close to an append-only log on three specific points

**Order is a hard requirement, and timestamps are explicitly insufficient:**

> "Order within the archive MUST be preserved, where the order of messages is the same
> as the order that the client originally received them (or would have received them if
> online)... implementors should take care **not to rely on timestamps alone for
> ordering messages, as multiple messages may share the same timestamp**."
> — §3.1 Order of messages

**Retention is prefix-only — no holes, exactly our log's shape:**

> "A server MAY impose limits on the size of an individual archive... **Any such
> deleted messages MUST be the oldest in the archive, i.e. it is not permitted to
> create gaps or 'holes' in the archive.** The UIDs of deleted messages MUST NOT be
> reused for new messages." — §3.2 Message retention and deletion

**Range queries by cursor work**, in the extended feature set:

> "If the client has already seen some messages, it may choose to restrict its query to
> before and/or after messages it already knows about. This may be done through the
> 'before-id' and 'after-id' fields." — §4.1.3 Limiting results by id

Query fields (§10.2 Form Types, `urn:xmpp:mam:2`): `with`, `start`, `end`,
`before-id`, `after-id`, `ids`. `urn:xmpp:mam:2#extended` gates `before-id`,
`after-id`, `ids`, page flipping and archive metadata; servers advertising it MUST
implement them. The metadata query is a first/last-pair summary — "this element MUST
include `<start/>` and `<end/>` elements, which each have an 'id' and XEP-0082
formatted 'timestamp of the first and last messages in the archive respectively'" (§5).
`<metadata/>` returning `{start: {id, timestamp}, end: {id, timestamp}}` is a
genuinely good cheap "what is the state of this thing" primitive, cheaper than our
hypothesised `committed_through`.

### 5.3 Why it is still a poor fit for our object — checked honestly

**1. The archive is keyed by an XMPP address and stores stanzas** (§3 Message
archives):

> "An archive contains a collection of messages relevant to a particular XMPP address,
> e.g. a user, MUC, pubsub node, server."
>
> "A stored message consists of at least the following pieces of information: A
> timestamp... The remote JID that the stanza is to... A server-assigned UID that MUST
> be unpredictable and unique within the archive. The message stanza itself. **The
> entire original stanza SHOULD be stored, but at a minimum only the `<body/>` tag MUST
> be preserved** (ie. the server might, at its discretion, strip certain extensions
> from messages before storage)"

An archive is a transcript of stanzas keyed by JID. Ours is a versioned change log of
a shared object keyed by conversation id. Different unit, key and type. Routing a
`DeleteBlock(block_id)` event through `<message><body>` would be a lie about what the
thing is.

**2. Our cursors are not MAM UIDs, and MAM says so** (§6.2 IDs):

> "These IDs are strings that servers may construct in any manner, and clients must
> treat as opaque strings (**e.g. there is no requirement for them to be numeric,
> sequenced or GUIDs**)."

No requirement to be sequenced. The spec's own examples hand out
`"28482-98726-73623"` — neither comparable nor our `seq`. So `after-id` means
"everything after this opaque string this server once gave me", not "everything after
version 41". Carrying both values side by side means MAM is indexing our log as
opaque stanzas.

**3. MAM admits it does not solve synchronisation — which is our whole contribution**
(§6.3 Client synchronization):

> "In addition to one-off queries, clients may use this protocol to synchronize a
> local archive with the server's archive. However because this protocol is detached
> from normal routing of messages, **it is possible that a client will receive messages
> while trying to synchronize, which has the potential to cause duplicated messages.
> Resolving this is beyond the scope of this specification**, but may instead be solved
> during the initial connection phase by using an alternative connection protocol such
> as Bind 2.0 (XEP-0386)."

That is exactly the problem our event log solves by construction: a total order and a
cursor make "what have I missed" answerable without a race. **The strongest single
argument against MAM for the object layer, and it comes from MAM itself.**

**4. The archival model is lossy by design.** "at a minimum only the `<body/>` tag
MUST be preserved" plus discretionary server-side stripping. Our `draft-preview`
events (stage 3) and CRDT deltas (stage 4) have no `<body/>`.

**5. Access control is per-JID and mostly about private conversations** (§8.1): "a
server MUST adequately protect an archive from unauthorized third-party access. For
example authorized parties for a user's archive would likely include just the user,
and a MUC archive for a private room might be restricted to room members." Two
per-participant checks for one shared object, plus a per-user concept ("a user's
archive") our model deliberately does not have (§2.1). The *MUC archive* rules are
closer to what we want — "A MUC archive MUST check that the user requesting the
archive has the right to enter it at the time of the query and only allow access if so"
— which again points at "the object is the archive and it has its own ACL", not at
MAM's mechanism.

**6. The pubsub integration is a pointer elsewhere** (§6.1.3 Pubsub archives):

> "This specification reserves the 'node' attribute of the `<query>` element for use
> with pubsub archives. Its use is defined in **Pubsub Message Archive Management
> (XEP-0442)**."

So for the case we would actually want — archived items in a pubsub node — MAM defers
to a *different XEP*, which is not in our corpus. **If we wanted MAM-for-pubsub, the
specification we would need is not the one ADR 0002 names.** Worth fetching before any
stage-7 commitment, and worth noting that ADR 0002's "MAM covers archived history" is
thinner than it looks.

**Verdict: poor fit for the object layer, as ADR 0002 assumes — because MAM is a
message archive and we have a change log.** Take the ideas, implement them ourselves,
because our log already has them better: §3.2's no-holes prefix retention becomes an
invariant of our own log; §5's `<metadata/>` first/last pair becomes a cheap extent
check against `committed_through` + `history_hash`; §6.3's admitted race is the thing
we get free from the log.

**[ours] Where MAM would earn its keep, if anywhere: per-user notification digests.**
"A client may use this protocol to synchronize a local archive with the server's
archive" is close to "here are the conversations that changed while you were away" — a
genuine multi-account UI need where a server-side digest is assembled for you. Stage 8
at the earliest, and only for the digest.

## 6. XEP-0198 Stream Management

### 6.1 What it is, and the three acks it warns us about

> "The core XMPP specification does not provide tools for actively managing a live XML
> stream." The two features of interest: "**Stanza Acknowledgements** -- the ability
> to know if a stanza or series of stanzas has been received by one's peer", and
> "**Stream Resumption** -- the ability to quickly resume a stream that has been
> terminated." — §1 Introduction

**[ours] Relevant to stage 5 (local-first, offline, reconnect) and stage 7 (s2s). Not
relevant to stage 2** — stage 2 has one long-lived WebSocket and no XMPP. Worth
reading §8.2 for the batching idea, which applies to our WebSocket too.

**A boundary we must respect**, from §1:

> "By contrast with stream management, Advanced Message Processing (XEP-0079) and
> Message Delivery Receipts (XEP-0184) define acks that are sent end-to-end over
> multiple streams; these facilities are useful in special scenarios but are
> unnecessary for checking of a direct stream between two XMPP entities."

| XEP | Scope | Answers |
|---|---|---|
| XEP-0198 SM | one stream | did these bytes reach the peer socket |
| XEP-0184 receipts | end-to-end | did the far application see the stanza |
| our `committed_through` | durable storage | will this survive a crash |

Wave used 0184 for federation delivery (§2.2) and would have used SM beneath it.

### 6.2 Enabling

After SASL and resource binding — "the client MUST NOT attempt to enable stream
management until it has completed Resource Binding unless it is resuming a previous
session". One attempt only: "a client SHALL only make at most one attempt to enable
stream management. If a server receives a second `<enable/>` element it SHOULD respond
with a stream error, thus terminating the client connection."

```
<enable  xmlns='urn:xmpp:sm:3' resume='true'/>
<enabled xmlns='urn:xmpp:sm:3' id='some-long-sm-id' resume='true'
         max='600' location='[2001:41D0:1:A49b::1]:9222'/>
```

`location` matters at stage 7: "the server's preferred location for reconnecting (e.g.,
a particular connection manager that hold session state for the connected client)". With
s2s, the receiving provider can say "resume me at this host", which matters when session
state lives on one of several frontends.

### 6.3 Ack, and the `h` counter

> "The 'h' attribute identifies the last handled stanza (i.e., the last stanza that the
> server will acknowledge as having received)."
>
> "Definition: Acknowledging a previously-received ack element indicates that the
> stanza(s) sent since then have been 'handled' by the server. By 'handled' we mean that
> the server has accepted responsibility for a stanza or stanzas... **until a stanza has
> been affirmed as handled by the server, that stanza is the responsibility of the
> sender** (e.g., to resend it or generate an error if it is never affirmed as handled
> by the server)." — §4 Acks

> "The value of 'h' starts at zero at the point stream management is enabled... The
> value of 'h' is then incremented to one for the first stanza handled and incremented
> by one again with each subsequent stanza handled. In the unlikely case that the number
> of stanzas handled... exceeds the number of digits that can be represented by the
> unsignedInt datatype ... the value of 'h' SHALL be reset from 2^32-1 back to zero."
> (the source renders the exponent as a superscript; 2^32 = 4294967296)

Two independent counters per stream: "a counter of stanzas it has sent, and a counter of
stanzas it has received and handled ('h')".

**`h` is a count of stanzas — not a byte offset, not a content hash.** If a
subscriber's stanza count diverges from ours, `h` cannot detect it. **This is why Wave
still needed `history-hash` (§2.3) on top of SM-style transport:** SM tells you where
the stream resumed; the hash tells you whether the two ends agree about the content.
Complementary, not redundant.

**[ours] Two consequences for stage 5:**

1. `h` is not a durable cursor. On session expiry "the sequence number and any
   associated state MAY be discarded by both parties." Our reconnect protocol must not
   assume resumption; it must assume the worst case and recover from our own log.
   **Design the recovery path first, the fast path second.**
2. The wrap after 2^32 is handled by the spec only for the *live* session. A
   long-lived subscriber on a pubsub notification stream will hit it. Either
   implementations handle the reset, or a periodic full-refetch path is required. Note
   it in the stage-5 plan.

**Ack cadence**, from §8.2: request every N stanzas rather than every stanza ("A more
efficient approach is to periodically request acks (e.g., every 5 stanzas)"), and: "In
particular, on mobile networks, it is advisable to only request and/or send
acknowledgements when an entity has other data to send, or in lieu of a whitespace
keepalive or XMPP ping (XEP-0199)."

**[ours]** Applies to the stage-2 WebSocket even though SM does not: do not ack every
message; piggyback the ack on traffic you were sending anyway. A per-message ack on a
busy conversation is a round trip and a wakeup per keystroke-batch.

### 6.4 Resumption

> "Definition: The 'id' attribute defines a unique identifier for purposes of stream
> management (an 'SM-ID'). The SM-ID MUST be generated by the server. The client MUST
> consider the SM-ID to be opaque... The SM-ID MUST NOT be reused for simultaneous or
> subsequent sessions... The SM-ID SHOULD NOT be longer than 4000 bytes."
> — §5 Resumption

The handshake, and the exact shape of `h` in each direction:

> "the client sends a `<resume/>` element... MUST include a 'previd' attribute whose
> value is the SM-ID of the former stream and MUST include a 'h' attribute that
> identifies the sequence number of the last handled stanza sent over the former stream
> **from the server to the client**."
>
> "If the server can resume the former stream, it MUST return a `<resumed/>` element,
> which MUST include a 'previd' attribute set to the SM-ID of the former stream and MUST
> also include an 'h' attribute set to the sequence number of the last handled stanza
> sent over the former stream **from the client to the server**."

```
<resume  xmlns='urn:xmpp:sm:3' h='some-sequence-number'   previd='some-long-sm-id'/>
<resumed xmlns='urn:xmpp:sm:3' h='another-sequence-number' previd='some-long-sm-id'/>
```

**`h` points in opposite directions in `<resume>` and `<resumed>`, and that is the
thing to get right.** Reading it wrong resends nothing or resends everything.

Three failure modes, all graceful:

- no support → `<failed/>` with `<feature-not-implemented/>`;
- unknown/expired `previd` → `<failed/>` with `<item-not-found/>`, and "If the server
  recogizes the 'previd' as an earlier session that has timed out the server MAY also
  include a 'h' attribute indicating the number of stanzas received before the timeout";
- old stream still open → "the server SHOULD send a 'conflict' stream error and close
  that stream".

On both failure paths: "the server SHOULD allow the client to bind a resource at this
point rather than forcing the client to restart the stream negotiation process and
re-authenticate."

Post-resume rules (§5): "The sequence values are carried over from the previous session
and are not reset for the new stream"; both parties retransmit anything unhandled based
on the peer's `h`, and "MUST re-send to the peer any stanzas that are still marked as
unhandled"; and then three SHOULDN'Ts — do not request the roster, do not resend
presence, and "SHOULD NOT try to re-establish state information."

**After a successful resumption, do not re-establish state.** That last one is a direct
instruction, and it maps onto ours: after resuming, do not re-open every conversation.
Trust the stream, then reconcile by cursor.

The protocol is honest that it cannot prevent duplicates:

> "Because unacknowledged stanzas might have been received by the other party,
> resending them might result in duplicates; **there is no way to prevent such a result
> in this protocol**, although use of the XMPP 'id' attribute on all stanzas can at
> least assist the intended recipients in weeding out duplicate stanzas." — §4

**[ours] The strongest argument for making our event ids part of the protocol rather
than a transport detail.** An `event_id` that is a content hash of the event is
dedupable by construction at every layer, on every transport, including the local SQLite
and the WebSocket. Wave could only advise "use the `id` attribute"; we should make it
structural. **A stage-0 spec item — cheap there, expensive later.**

Two smaller rules worth copying: send an `<a/>` "right before they gracefully close the
stream, or it can happen that stanzas are re-sent (usually by the server) although they
were actually received" — a one-line shutdown rule for our WebSocket close path. And
distinguish clean close from drop server-side, since an uncleanly closed stream is
treated as unfinished and the session maintained "for a limited amount of time".
Peer-lying defence: `<handled-count-too-high xmlns='urn:xmpp:sm:3' h='10'
send-count='8'/>` with an undefined-condition stream error.

## 7. Consolidated recommendations

**Stage 0** — add the chained `history_hash` (§2.3); make `event_id` a content hash,
because XEP-0198 §4 admits its protocol cannot prevent duplicate delivery, so dedup must
be structural (§6.4); name the durability boundary as `committed_through`, distinct from
"the server replied" (§2.2); keep `WaveTransport` able to distinguish *applied*,
*delivered* and *committed*, which Wave conflated into "acknowledges"; state the
all-or-nothing batch rule, since Wave had to admit `partially applied` and our storage
makes it unrepresentable (§2.3).

**Stage 2** — one message per frame, JSON with a real encoder or CBOR, not
protobuf-as-JSON; drop `bool`-as-number (§1.4). Four message types, errors on the update
stream (§1.2). Version in the `open` message, not per message, and a readable error on
mismatch rather than a silent close (§1.1). Do not serialise submits per conversation —
Wave's rule was an OT consequence (§1.3). No blocking open handshake before the first
write. Carry the expected revision on every submit; return the new revision plus the
history hash on response. Ack on a cadence, not per message (§6.3). Distinguish clean
close from dropped socket, server-side (§6.4). Skip `wavelet_id_prefix`, client-side
transformation, and the auth ceremony (undefined in the source anyway).

**Stage 5** — our own reconnect protocol is primary; SM is an optimisation beneath it at
stage 7, never a dependency, and every recovery path must work with no session state.
Adopt the unhandled-outbound queue discipline, the two-counter model, ack batching, "do
not re-establish state after resumption", the clean-close distinction, and the
`h`-points-opposite-direways rule as a test case. Do not adopt SM as the durability
mechanism: `h` is a per-stream byte-count, `committed_through` is per-conversation.
A cheap extent check is worth having — ours is `committed_through` + `history_hash`.
State no-holes prefix retention as an invariant of our own log (§5.2).

**Stage 7** — *confirms* ADR 0002 sub-decision 1: notices only, then fetch. Three
independent sources agree (§4.4, §2.2, §4.6). *Complicates* sub-decision 2: decide
explicitly between a node per conversation (recommended) and Wave's two fixed nodes,
and record the alternative (§4.6). Set `pubsub#access_model = authorize` or
`whitelist` on every node — the default `open` lets anyone retrieve items without
subscribing. Set `pubsub#notify_retract = true` and adopt `<retract id=.../>` for
soft-delete. Use a `wave://<home-domain>/<uuid>` node-id shape and state its canonical
form, since XEP-0060 does not normalise NodeIDs. Remember `pubsub#max_payload_size` is
small (9216). Never depend on presence-gated or offline-stored delivery for events. Read
XEP-0334 SMACKS (`reference/xmpp/`, not yet digested) when writing the s2s path. Skip
Wave's signature chain over PubSub — unfinished in the spec itself. Revisit MAM only for
a server-side "what changed while you were away" digest, never for the object layer, and
note MAM's pubsub story is XEP-0442, which we have not fetched (§5.3).

**Stage 8** — attachments: typed node plus separate blob fetch; blob state in the event
log; optimistic upload; capability token in the document; content-addressed blob store
with an indirection (§3.3).
