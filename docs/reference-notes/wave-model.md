# The Wave model, distilled

A digest of `reference/wave-specs/wavespec.rst` and `convspec.rst`. Our terms
are marked **[ours]**. Where Wave's term and ours differ, ours wins — see
`docs/specs/0001-wave-0.1-protocol.md`.

This is a digest, not a spec. If it disagrees with the fetched source, the
source is right and this file is a bug.

> **Corrections register.** Four errors in the first version of this digest were
> found on 2026-10-04 by a later research pass and fixed. The evidence is in
> [`reports/2026-10-04-conversation-federation-findings.md`](reports/2026-10-04-conversation-federation-findings.md)
> §1. In summary: `sort` does not order blips (§3); the `BOTH`/`EDIT`/`READ`/`DENY`
> enum is in no fetched source (§8, was an unverified citation of mine); same-wavelet
> inline replies were anchored **by id**, not by offset (§4, had it backwards); and
> document-operation invertibility has a specific mechanism (§7). §4's corrected
> version is a point in our design's favour — our block-id rule is *closer* to what
> Wave shipped than the thing we rejected.

---

## 1. The hierarchy

```
wave                (identity + title + a set of wavelets)
└── wavelet         (a participant set + a set of documents + an op log)
    ├── document    (structured XML-ish content + stand-off annotations)
    ├── document
    └── ...
```

Wave's own definitions (verbatim from `convspec.rst`):

> - wave — a collection of wavelets
> - wavelet — a collection of named documents and participants, and the domain
>   of operational transformation
> - conversation — an interpretation of a wavelet as a structured collection of
>   messages
> - document — a structured wave document
> - blip — a document containing a conversational message
> - thread — a sequence of blips, each a "continuation" to that before it
> - conversation manifest — a document that defines the structure of a conversation
> - reply — a thread that represents a reply to conversation material above it
> - inline reply — a reply anchored to a particular point in the replied-to blip
> - private reply — a conversation wavelet with a restricted set of participants

**[ours] Stage 0/1 collapses this.** A `Conversation` **[ours]** is a named,
persistent object with a participant set, a set of `Document`s, and a version
counter. We keep the *distinction* between structure and content (§3) but we do
not reproduce the wave/wavelet split up front, because a single wavelet covers
the overwhelmingly common case and the split has no meaning until private
replies exist (stage 6). See `docs/adr/0001-collapse-wave-wavelet-split.md`.

## 2. Participants, hosts, views

The part of Wave we intend to reproduce faithfully (`wavespec.rst` §Wave
Providers, §Wavelets):

- A **wave provider** is identified by its domain. Users have addresses
  `<username>@<domain>`.
- A **wavelet** has its own participant list and its own host provider. "A
  wavelet is hosted by the wave provider of the participant who creates the
  wavelet."
- When participants span providers, every provider holding a participant keeps
  a copy. One designated provider has the definitive copy — **the host**.
- **Different users have different views of the same wave.** Wave's examples:
  - **Per-user data (read/unread state) lives in a user-data wavelet** whose only
  participant is that user, and which is **not federated at all**.
  - a private reply is a wavelet with a restricted participant list, present
    only in those users' views.

This is the security property we must not lose: **a server must never transmit
content the requester is not entitled to see.** Wave got this right by making
the restricted set a property of the object, not of the client.

**[ours] Read state is `last_seen_event_seq` per (user, conversation)** — not a
`message` row, and not a separate federated object.

Wave's choice here is the strongest single argument for our ADR 0001. There is no
`SetAcknowledged` operation in the protocol **because read state is a document**:
one integer of per-user state cost a second wavelet with its own participant list,
its own host, its own provider, and a federation exemption the host must remember
to apply. Unread means "activity you have not seen", and activity includes edits
and participant changes, not just new messages. This is called out in
`wave-impetus.md` as the single most Wave-like decision available to us.

## 3. Structure is a document; content is documents. Never one tree.

Wave keeps conversational **content** in blip documents and conversational
**structure** in a separate manifest document with the reserved id
`conversation`.

```xml
<conversation sort="m">
   <blip id="b+a">                       <!-- first message -->
       <thread id="x123">                <!-- indented reply -->
           <blip id="b+aaa"></blip>
       </thread>
       <thread inline="true" id="x983">  <!-- inline reply -->
           <blip id="b+aba"></blip>
       </thread>
   </blip>
   <blip id="b+b">                       <!-- continuation -->
       <peer id="chess+4342"></peer>     <!-- consistency peer -->
       <thread inline="true" id="J362">
           <blip id="b+baa"></blip>
       </thread>
   </blip>
</conversation>
```

Rules worth copying:

- Blips live in `thread` elements; top-level blips belong to an implicit root
  thread.
- A blip may have several child `thread` elements (several reply groups).
- **Thread ids carry no meaning.** They are identity, not ordering. *(Corrected:
  ordering is not `sort` either — see below.)*
- `<blip deleted="true">` is a soft delete, set **only when the blip has non-inline
  replies**, which have to be re-parented somewhere. It is not a general tombstone,
  and inline replies are destroyed by the same action.
- A `peer` element references a non-blip, non-manifest **data document** — Wave's
  "consistency" mechanism for non-conversational shared state.

**Correction: `sort` does not order blips.** It orders *peer wavelets* — i.e.
sub-conversation manifests — lexicographically. Blip ordering is ordinary document
position, resolved the same way as everything else in a Wave document. (The first
version of this digest said otherwise.)

**Correction: a Wave document is a forest, not a tree.** Per `wavespec.rst`, "there
is no root element… it can have multiple elements and characters at the top level."
That is why a blip document is three sibling elements with no wrapper, and it is
the same structural fact as our "never one tree" rule.

**Wave's paragraph structure is flat.** In a blip body, `<line>` is a *void marker
element that precedes its text*, with heading/list/indent as attributes. There are
no containers to interleave under concurrency. So the familiar "structured HTML
nests badly" explanation is right but narrower than usually stated — Wave avoided
nesting deliberately.

The reason this matters to us: nested `<div class="reply">` trees as the
canonical shared object make deletion, rearrangement, per-branch access control,
playback and synchronisation all harder. Manifest-plus-documents makes them
separate problems.

## 4. Anchors, and the correction that helps us

**Corrected 2026-10-04. The first version of this section had it backwards.**

Wave used **two different anchoring mechanisms**, and the distinction matters:

**Same-wavelet inline replies were anchored by id.** A `<reply id=…/>` marker
element is inserted into the blip body, and resolved by ordinary transform — with
**zero round trips**. This is why `deleted="true"` is set only for blips with
*non-inline* replies: those need re-parenting; inline ones do not.

**Cross-wavelet private replies were anchored by integer offset plus version:**

```
anchorWavelet, anchorBlip, anchorOffset, anchorVersion
```

From `convspec.rst`: "The location and version attributes refer to the corresponding
blip element in the replied-to conversation's manifest document at some previous
version. This ensures the information is still present if the parent blip is
deleted." And: "A forthcoming mechanism will allow clients to request a server to
transform a location to the current version for rendering."

**That forthcoming mechanism is the tell, and it is confined to private replies.**
Wave needed a server round-trip to re-anchor an *offset into another wavelet*, where
separate operation streams make it unavoidable.

**So the practical conclusion is better than we originally claimed: our
"anchors are block ids, not character offsets" rule is closer to what Wave
actually shipped than the offset pathology we rejected.** The pathology is real,
but it lives in cross-wavelet private replies — which for us is **stage 6**, not
stage 1.

**[ours] We therefore anchor to a stable content address, always.** Stage 1
anchors to a **block id**, and ADR 0008 makes that block a paragraph. Several
reply points on one turn are several paragraphs, placed with an insert intent.
One thread per paragraph stays. Two threads on a single paragraph is the
stage-4 relative position. When CRDT text exists (stage 4) an anchor upgrades
to a *relative position*, resolved locally. Stage 6's private sub-conversations
are the case where Wave's offset problem reappears — and they should inherit
the same block-id rule, plus whatever relative-position mechanism the CRDT
gives us, rather than an offset plus version.

## 5. Private replies

Private replies are **distinct wavelets** with their own manifest and their own
participant list, referencing the parent via an anchor tuple. From the spec:
this "prevents leakage of the existence of the private reply to participants who
cannot access it" — while still leaking the existence of the *parent*
conversation, which Wave accepted.

**[ours] We call it a sub-conversation / scope, implemented at stage 6 as its
own ACL-protected object anchored into the parent.** The security property is
inherited unchanged; the name is friendlier. The server never relies on the
client to withhold content.

## 6. Documents: XML plus stand-off annotations

Wave documents were "an XML document and a set of annotations. Annotations are
key-value pairs that span arbitrary ranges of the XML document and are
independent of the XML document structure. They are used to represent text
formatting, spelling suggestions and hyper-links."

The Apache FAQ's explanation of why not HTML: structured HTML nests badly under
concurrent transformation — a `<div>` opened in one edit and closed in another
produces an unresolvable structure.

**[ours]** We do not adopt XML. Stage 1 stores blocks as a flat, id-keyed
sequence; formatting is per-block attributes. When the CRDT lands, the block
sequence is an `IdList` and each block's text is a `Buffer`. This is the same
shape as `~/dev/collabtext`, so it is already a solved problem.

## 7. Operations

> "Operations are mutations on wavelets. The state of a wavelet is entirely
> defined by a sequence of operations on that wavelet." — `wavespec.rst`

**The event log is the state.** That is the sentence our whole design rests on,
and it is Wave's, not ours. It is what makes playback, unread tracking and
replication fall out of one decision instead of three.

Wave operations came in four classes (`wavespec.rst` §Document operation
components): wavelet-level ops (participant add/remove), document ops, and
component-level insert/delete/annotate. Document operations being **invertible**
is what gave Wave its undo — but the mechanism is specific and worth knowing:

> **`deleteCharacters` carries the deleted characters and validates them against
> the input.** That is what makes the strong invertibility claim hold — the
> inverse operation is derivable **from the operation alone**, with no access to
> the state either side of it.

Two consequences for us:

- Our `ReplaceBody` is invertible only because the log retains the prior body.
  **That does not survive transport** — a client holding only the operation needs
  the previous text in the operation if it is to roll back an optimistic
  application without replaying the log. Design input for T-001.
- Whole-body replacement is already one closed-form operation in Wave's algebra:
  `deleteCharacters(all)` then `elementStart`/`characters`/`elementEnd`. There is
  no "replace body" concept at the algebra level at all.

**[ours]** `docs/specs/0001-wave-0.1-protocol.md` (task T-001) defines our
6–8 operation types, and must state for each one whether it is invertible. That
constraint is not optional: playback to any sequence number requires replaying
from a known-good snapshot, and optimistic rollback of a rejected operation
requires inversion.

## 7a. Two facts about Wave's log worth copying

Both are cheap now and expensive later; both are inputs to T-001.

**A chained history hash.** Wave carried a 21-byte rolling hash,
`SHA256(H(n-1) + delta)[0..20]`, and quoted **both endpoint hashes on every
history request**. A bare sequence cursor cannot detect that two ends disagree
about the past. A chain can, with no extra round trip.

**Applied is not committed.** `wavespec.rst` distinguishes `<commit-notice/>` from
`<applied-delta/>`: the first says the host has durably committed, the second says
only that it was applied. A receiver conflating them serves reads from data a
crash can erase.

Also worth noting: **relays wrap, never rewrite.**
`ProtocolAppliedWaveletDelta` carries `signed_original_delta` untouched, plus
`hashed_version_applied_at` recording where the transform landed. That is what
makes third-party signature verification possible at all.

## 8. Access control — [unverified]

**Correction:** the first version of this section cited `access-control.rst` for a
`BOTH` / `EDIT` / `READ` / `DENY` role enum with `DENY` winning. **That enum
appears in no fetched source.** `access-control.rst` says "Different levels of
access to a wavelet is still to be defined" and names only `commenter` and
`confidential` as undelivered plans. `faq.html` describes wavelet access as
*boolean*.

Wave's roles were real in the implementation and are a reasonable model for our
stage-6 ACL work, but treat them as a **reference design, not a specification**.
Design ours from scratch against the one requirement that is not negotiable: the
server must never transmit content to a non-participant.

`access-control.rst` does usefully establish that roles attach **to participants**
rather than to documents, and that a single access decision covers a whole wavelet
— a coarse unit that ADR 0001's collapse means we are deliberately not inheriting.