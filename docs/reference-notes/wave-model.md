# The Wave model, distilled

A digest of `reference/wave-specs/wavespec.rst` and `convspec.rst`. Our terms
are marked **[ours]**. Where Wave's term and ours differ, ours wins — see
`docs/specs/0001-wave-0.1-protocol.md` (to be written).

This is a digest, not a spec. If it disagrees with the fetched source, the
source is right and this file is a bug.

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
  - per-user read/unread state lives in a *user-data wavelet* whose only
    participant is that user, and which is **not federated at all**;
  - a private reply is a wavelet with a restricted participant list, present
    only in those users' views.

This is the security property we must not lose: **a server must never transmit
content the requester is not entitled to see.** Wave got this right by making
the restricted set a property of the object, not of the client.

**[ours] Read state is `last_seen_event_seq` per (user, conversation)** — not a
`message` row, and not a separate federated object. Unread means "activity you
have not seen", and activity includes edits and participant changes, not just
new messages. This is called out in `wave-impetus.md` as the single most
Wave-like decision available to us.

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
- **Thread ids carry no meaning.** They are identity, not ordering. Ordering is
  the `sort` attribute on `<conversation>`, compared lexicographically.
- `<blip deleted="true">` is a soft delete. The blip stays in the manifest so
  that replies anchored to it survive.
- A `peer` element references a non-blip, non-manifest **data document** — Wave's
  "consistency" mechanism for non-conversational shared state.

The reason this matters to us: nested `<div class="reply">` trees as the
canonical shared object make deletion, rearrangement, per-branch access control,
playback and synchronisation all harder. Manifest-plus-documents makes them
separate problems.

## 4. Anchors, and why we do not copy Wave's

Wave anchored inline replies and private replies with an integer offset into
the target document plus the version at which the offset was taken:

```
anchorWavelet, anchorBlip, anchorOffset, anchorVersion
```

From `convspec.rst`: "The location and version attributes refer to the
corresponding blip element in the replied-to conversation's manifest document at
some previous version. This ensures the information is still present if the
parent blip is deleted." And: "A forthcoming mechanism will allow clients to
request a server to transform a location to the current version for rendering."

That forthcoming mechanism is the tell. Wave needed a **server round-trip to
re-anchor an offset** as the document changed under it.

**[ours] We anchor to a stable content address instead.** Stage 1 anchors a
reply to a **block id** (`p3`, a paragraph-level id), never a character offset.
When CRDT text exists (stage 4) an anchor upgrades to a *relative position*
(CRDT-relative, resolved locally, no server round-trip). Block-id anchors are
stable across arbitrary rewrites of everything else in the document, which is
strictly better than an offset for the 90% case, and they cost nothing to keep.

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
components): wavelet-level ops (participant add/remove), document ops (invertible,
per `wavespec.rst`: "for any document operation op there is an inverse"), and
component-level insert/delete/annotate. Document operations being **invertible**
is what gave Wave its undo.

**[ours]** `docs/specs/0001-wave-0.1-protocol.md` (task T-001) defines our
6–8 operation types, and must state for each one whether it is invertible. That
constraint is not optional: playback to any sequence number requires replaying
from a known-good snapshot, and undo requires inversion.

## 8. Access control

Wave wavelet roles are `BOTH` (edit), `EDIT`, `READ`, `DENY`, with `DENY`
winning. Useful as a reference when we design stage 6 (`reference/wave-specs/access-control.rst`).