# Stage 8 typed extensions

**Status:** binding · **Version:** 3 · **Date:** 2026-10-13 · **Task:** T-806
**Decision:** [ADR 0020](../adr/0020-stage8-typed-extension-boundaries.md)
**Attachment transfer:** [ADR 0021](../adr/0021-attachment-transfer-seam.md)
**Amends:** version 1; extension points and stage-8 statements in
[`0001-wave-0.1-protocol.md`](0001-wave-0.1-protocol.md), especially §§4.5,
4.5.3, 7 and 12. [ADR 0024](../adr/0024-robot-credential-sessions.md) binds
the service-authentication seam. [ADR 0026](../adr/0026-provider-service-requires-protocol-3.md)
binds the provider service release boundary. **Supersedes:** versions 1 and 2
of this spec.

This specification selects all five Stage-8 tasks and fixes their order,
protocol boundaries and acceptance gates. It does not authorize implementation
before the named task. The canonical event log remains the only source of shared
conversation state; search indexes, blob metadata indexes and semantic-playback
indexes are rebuildable projections.

Normative accepted/rejected payloads and boundary values are collected in the
[Stage-8 conformance fixture](fixtures/0003-stage8-typed-extensions.json).
Feature tests should consume these vectors rather than retyping expected values.

## 1. Selected order and demonstration

Implement one extension at a time in this order:

1. **T-801 Attachments.** Alice attaches a file to a block in a shared
   conversation; Bob opens it, replays the conversation after restart and reads
   the exact bytes; a non-member cannot learn whether the reference or blob
   exists.
2. **T-802 Search.** Alice finds a phrase in a current block and a historical
   event; Bob's private child is absent from Carol's result ids, snippets and
   counts; rebuilding the index produces the same authorized results.
3. **T-803 Robots.** A scoped robot acts as an ordinary admitted participant,
   its event names the robot actor, and it cannot act outside its credential
   scope or after revocation.
4. **T-804 Gadgets.** Two clients replay and render a shared typed checklist;
   concurrent whole-state edits settle through ordinary revision checks, and
   neither client executes content from the document.
5. **T-805 Semantic playback.** “Next edit”, “next contribution” and “next
   participant change” land on the next authorized matching event, and the
   resulting historical view equals ordinary playback at that sequence.

The order preserves the roadmap's value order. Each task has a separate gate;
passing one does not pass the Stage-8 portfolio gate.

T-806 runs the selected features together under the production protocol-3
boundary. Stage 8 is complete only after that shared-document demo passes.

## 2. Shared rules

### 2.1 Canonical state, replay and inversion

No extension may mutate shared conversation state outside an accepted event.
An index, cache or blob metadata row is derived state and must be reconstructible
from accepted events and immutable content. A feature that requires a new
operation must amend the operation registry in `0001` and its wire vectors
before implementation.

Existing `block.insert`, `block.replace_body` and `block.apply_delta` remain the
only document-write operations for this portfolio. Attachment reference and
gadget state live in a registered typed body format and are created/changed only
by those operations. Search and semantic playback add no event. Robot identity,
credential and scope records are authentication policy, not conversation
content; the robot's accepted conversation actions use the existing operation
and event envelope, attributed to its authenticated actor.

Inversion follows the existing operation rules. A reference insertion is
inverted by the existing soft-delete setter and restored by its inverse; neither
operation destroys historical bytes. A typed gadget body replacement is
inverted by restoring the prior typed body under the same revision checks as any
other `block.replace_body`. CRDT-backed updates remain governed by `block.apply_delta`
and ADR 0010. Search, robot credentials, access decisions and semantic cursors
are not conversation events and have no conversation-log inverse.

### 2.2 Authorization

The host checks current actor membership and role before returning any content,
search result, blob bytes, semantic event or history cut. A parent conversation
does not grant access to an anchored private child. A child grant does not grant
access to its parent. Revocation stops future disclosure; it cannot recall bytes
already delivered to a provider or device.

Derived indexes must carry a conversation/object key and filter by current ACL
before returning result ids, counts, snippets, event kinds, blob references or
existence answers. A denial uses the existing constant refusal behavior; no
extension may provide a more informative denial.

### 2.3 Versioning and reader boundary

Typed identifiers and payload schemas are versioned independently of the
transport. Version 1 readers reject malformed known payloads and never discard
unknown fields silently. The T-806 Stage-8 release established Wave protocol
version 3 as a coordinated upgrade boundary after all five feature gates and
the shared demo passed. Every client and provider must run a version-3 reader
and writer before using a Stage-8 payload or service route. The authentication
handshake refuses a version-2-only client before returning membership or
content; the provider service refuses replication from a peer that has not
completed the same upgrade. There is no mixed-version fallback and no
conversion of accepted event bytes.

Wave has no installed client/provider population and no retained user data that
requires mixed-version compatibility. Version 3 is therefore a documented
deployment-wide upgrade boundary, not a rolling compatibility promise. Each
typed payload still has its own version field so a later schema change is
explicit, but an incompatible later version requires another coordinated
protocol boundary before it is enabled. There is no fallback that rewrites,
strips or converts accepted event bytes. The canonical log is immutable.

## 3. T-801 — Attachments

### 3.1 Typed reference

An attachment is a typed node in `application/wave-blocks+json`, never a file
path, data URL, HTML element or untyped event field. Its version-1 canonical
shape is:

```json
{
  "type": "attachment",
  "version": 1,
  "blob": "sha256:<64 lowercase hexadecimal digits>",
  "media_type": "<lowercase registered media type>",
  "size": 123,
  "name": "report.pdf"
}
```

`size` is the exact byte count, from 0 through 26,214,400 bytes (25 MiB).
`name` is display-only UTF-8 of 1–255 bytes, has no path separators or control
characters, and is never used to open or store a file. `media_type` is a
lowercase ASCII RFC 6838 type/subtype of at most 127 bytes, with no parameters;
it is validated and never selects executable rendering. A matching blob is
immutable. The host recomputes SHA-256 and size on upload and on any
storage-integrity check.

### 3.2 Upload, read and lifetime

Blob transfer uses the separate `AttachmentTransfer` capability from ADR 0021;
it is not a conversation event or a method on `WaveTransport`. The asynchronous
upload receives typed metadata and bytes from the authenticated session. Its
WebSocket binding sends a metadata text frame followed by one binary message;
downloads return the metadata text frame then one binary message. One transfer
may be in flight on a socket, and the whole transfer is bounded by the 25 MiB
limit. Provider-to-provider stage/read routes use the existing mutual-TLS
service and carry raw bytes separately from history/events. Upload requires an
authenticated actor with current write permission in the target conversation.
The service may store an unreferenced staged blob, but it is not visible to
readers and is eligible for orphan collection after 24 hours without a
committed reference. The host accepts the attachment node only if the
referenced staged or already stored blob has the declared digest, size and media
type policy.

Download requires current read permission and proof that the exact digest is
referenced by a block in that conversation's reconstructed history. Unknown
conversation, non-member, missing reference and
missing blob produce the same refusal. The server must check this on every
request; a digest is not a bearer capability.

A blob referenced by any accepted event is retained indefinitely in version 1.
Soft-deleting a block does not make its historical attachment collectible:
playback to an earlier sequence must still work. There is no hard-delete or
history-compaction operation in Wave 0.1. Deduplication is permitted internally
but must not weaken per-conversation authorization. Orphan staging bytes may be
garbage-collected; committed references may not.

**Replay:** event replay reconstructs the typed reference. Blob bytes are
immutable external content verified by digest. A missing/corrupt committed blob
is a host integrity failure, never an empty attachment.

At a remote provider, the local actor must be a current member of the replicated
conversation. Upload bytes are staged at the home before the referencing batch
is forwarded; download bytes are fetched from the home over the provider service
and cached only after digest/size verification. The home checks current
provider entitlement and the exact reference on each request. Provider trust
alone does not authorize content.

**Gate:** `tst_attachments` (T-801) uploads, accepts, downloads, restarts,
replays at head and before deletion, verifies exact digest/bytes, collects an
unreferenced staged blob, and proves a non-member cannot distinguish a missing
blob from an unauthorized one. It also tests oversize upload, digest mismatch,
malformed name/media type and altered stored bytes.

## 4. T-802 — Search

Search is a rebuildable index over reconstructed current document state and
accepted event history. It is not canonical state, is not federated as a second
log and never makes an unauthorized conversation discoverable. The index stores
conversation id, block id, event sequence, searchable normalized text and typed
source kind; it stores no authorization grant.

Queries are actor-scoped. The request has `query`, `scope` (`current`, `history`
or `both`; default `both`), `limit` (1–100; default 50) and an optional opaque
`cursor`. Query text is at most 256 Unicode scalar values. It is normalized as
Unicode NFKC, full case-folded and whitespace-collapsed; matching is literal
substring matching over that normalized text. The host resolves the actor's
current readable conversation ids first, then searches only those objects. It applies the same
filter to hit count, conversation title, block id, sequence, source kind,
snippet and continuation cursor. Private child objects are indexed and searched
as independent ACL scopes. A parent hit never includes child identity or text.

Version 1 searches the current conversation title and visible typed text in
current live blocks, including attachment display names and checklist
labels/items. Historical scope searches body states, not former titles. It also
searches historical reconstructed body states: replay the accepted log and
index a block state after its create or any accepted body-changing event. A
result identifies whether it matched current state or a historical body state
at sequence `s`; it never returns soft-deleted content as a current-state hit,
but historical hits are available only to a currently authorized reader. Binary
attachment bytes are never indexed. Timestamps are display metadata, never
ordering authority. Stable ordering is conversation id, block id (null first),
sequence, source kind (`current` before `history`) and field kind (`title`,
`body`, `attachment_name`). Pagination cursors encode the complete sort key
and are invalidated if the actor's readable set changes. Each result
contains `conversation`, optional `block`, `seq`, `source` (`current` or
`history`), `field` (`title`, `body` or `attachment_name`), and a plain-text
`snippet` of at most 160 Unicode scalar values. The response includes no total
hit count.

The index can be deleted and rebuilt solely from verified canonical logs and
current projections. Rebuild must produce the same ordered results as incremental
indexing. Search observes a committed frontier and never includes an uncommitted
batch or optimistic local overlay. An implementation may add a separate search
read interface; it must not make `ConversationSource` depend on a database,
search engine or provider transport.

**Gate:** `tst_search` covers incremental versus rebuilt results, current and
historical matches, soft deletion, restart, stable ordering, a replica catch-up
boundary, a parent/private-child ACL split, revocation between query and result
serialization, and zero leakage through result ids, snippets, counts or cursors.

## 5. T-803 — Robots

A robot is an ordinary canonical actor identity authenticated as a service
principal by its home provider. It is admitted through the existing
`conversation.add_participant` event and has an existing role; version 1 grants
no robot-specific owner role or membership shortcut. A robot's credential
proves identity only. It cannot grant membership or override the role recorded
in the conversation log.

Each credential has an explicit non-empty allowlist of conversation ids and
existing operation types, plus issue/revocation state in the provider's
authentication store. A one-time-provisioned 256-bit secret is stored only as a
SHA-256 digest; rotation replaces it and revocation disables it immediately.
Credential id and secret are sent in a distinct `robot_hello` first frame,
never in a human `hello`, `auth`, batch or event. The home checks current
membership, role, credential status and both allowlists on every submission.
Scope is a ceiling: membership can narrow it, never widen it. The host derives
the event actor from the credential record, not a payload field. Accepted
events, receipts and replay use the same canonical actor and rules as
human-originated events. Credentials and secrets never enter an event, history
page, search result, invitation or debug log.

The exact client frame is
`{"type":"robot_hello","credential_id":"<uuid>","secret":"<64 lowercase hex>","supported_protocols":[3],"document_adapters":["wdlt1","wpos2"]}`.
It is valid only as the first frame on a connection. A valid credential receives
the ordinary `welcome` and `membership` frames; its welcome token is empty, so
reconnects prove the robot secret again. Invalid or revoked authentication
receives only the constant `refused` frame; out-of-scope submissions receive
the same refusal. Production enables
this frame only at protocol 3; test servers may enable it under the existing
Stage-8 test-mode switch before the portfolio release.

Credential issue, rotation and revocation are provider administration, not
conversation operations, so they have no log inverse. Revocation is immediate
for later requests; already accepted events remain attributed and replayable.
Audit records for credential administration are local security records and do
not change conversation state.

**Gate:** `tst_robots` creates a least-privilege robot, admits it through the
normal event, accepts an in-scope participant edit, denies an unadmitted object,
owner-only operation and out-of-scope conversation, verifies authenticated actor
attribution, rotates/revokes credentials, and replays identical accepted events
without credential material. It also proves wrong/revoked secrets disclose no
membership and that a connected robot is denied immediately after revocation.

## 6. T-804 — Gadgets

Version 1 gadgets are declarative typed document nodes, not executable plugins.
The host accepts exactly `checklist/v1`, represented as a node in
`application/wave-blocks+json` with a label and an ordered list of stable item
ids, text and checked booleans. Its canonical shape is
`{"type":"gadget","version":1,"app":"checklist/v1","label":"Tasks","items":[{"id":"<32 lowercase hex>","text":"Review","checked":false}]}`.
The label is 1–200 Unicode scalar values; there are 1–200 items, each item text
is 1–2,000 Unicode scalar values, and ids are unique within the node. Array
order is display order. A write with an unregistered type or version is
rejected. A reader encountering an unrecognized historical node preserves its
raw bytes and shows it as unsupported; clients do not execute scripts, fetch
code or grant network authority based on a node.

A checklist block is created with `block.insert` and updated with the existing
`block.replace_body` whole-body operation. The host validates the closed schema,
item-id uniqueness and text/size limits before append. Concurrent replacements
of the same block use normal `expected_revision` rejection and resynchronization;
there is no last-writer-wins merge hidden in a renderer. The previous complete
typed body is the inverse. Replay at any sequence reconstructs the exact typed
state; a non-member receives neither the body nor its schema payload.

The host does not run gadget logic. Wave clients render the checklist using a
built-in native component and ordinary local interaction that submits a typed
body replacement. A future executable gadget system would require a new
specification and security review and is outside Stage 8's current task.

**Gate:** `tst_gadgets` runs two real clients through create, edit, revision
conflict, restart and historical playback; both reconstruct identical checklist
state, the unknown-version fallback preserves bytes without allowing edits, and
a non-member receives no gadget body. A test fixture contains no script or HTML
payload.

## 7. T-805 — Semantic playback

Semantic playback is a read operation over accepted events, not a new event or
mutable cursor in canonical state. For an authorized conversation and current
sequence `s`, “next” returns the smallest later authorized sequence matching:

- **edit:** `block.replace_body` or `block.apply_delta`;
- **contribution:** `block.insert` that creates a block in the queried conversation;
- **participant change:** `conversation.add_participant` or
  `conversation.remove_participant`.

If no event matches before the authorized head, the cursor remains at the head
and returns no match. Results are sequence-based; timestamps do not affect
selection. The historical conversation view is produced by the ordinary
`ConversationSource::conversation(id, upToSeq)` path at the returned sequence.
Private conversations are queried separately under their own ACL. Semantic
navigation over a parent never returns a child event or child identity.

Semantic kind indexes are rebuildable from the event log. Missing/corrupt index
data falls back to scanning verified accepted events, never to changing replay.
The read path checks current authorization before returning the target sequence
or any related event metadata. A history cut remains read-only and writes away
from the head remain refused under the existing protocol.

**Gate:** `tst_semantic_playback` checks each category, unrelated events between
matches, no later match, restart/rebuild, a private-child ACL split, revocation,
and equality between each returned historical view and ordinary playback at
that exact sequence.

## 8. Task implementation boundaries

The feature gates above become runnable with the following implementation
slices. Each task adds its named test executable to CTest and may not claim its
gate from a library-only unit test:

| Task | First implementation boundary | Required gate |
|---|---|---|
| T-801 | typed node, bounded blob service/store, host authorization | `tst_attachments` end-to-end |
| T-802 | rebuildable search projection and actor-scoped read API | `tst_search` against real event stores and ACLs |
| T-803 | robot service authentication, credential scopes, canonical submit path | `tst_robots` through the authenticated host boundary |
| T-804 | checklist schema validation, typed rendering and replacement flow | `tst_gadgets` with two clients and restart |
| T-805 | semantic event-kind index/read method over authorized history | `tst_semantic_playback` against ordinary historical cuts |

Before a task changes a published interface, it adds the ADR and compatibility
plan required by ROADMAP sequencing rule 2. Any new transport/service frame is
specified in `0001` or a feature-specific binding amendment before code. No
feature task may add arbitrary HTML, untyped payloads, client-side ACL, or
conversation state outside the event log.
