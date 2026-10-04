# Conversation structure, display and federation, distilled

The second half of the Wave reference: everything in `convspec.rst` after the
manifest and blip examples, the operation and document algebra in
`wavespec.rst`, and the two whitepapers on access control and service
architecture.

`wave-model.md` covers the hierarchy, participants and anchors. This file does
not repeat it; read that one first. Where we disagree with it the correction is
marked **[correction]** inline and collected in §13.

Our terms are marked **[ours]**. This is a digest, not a spec. If it disagrees
with the fetched source, the source is right and this file is a bug.

---

## 1. Scope, and the thing that is not there

Read in full: `convspec.rst`, `wavespec.rst`, `waveschema.rnc`, `wavespec.html`
(Appendix B), `access-control.rst`, `google-wave-architecture.rst`,
`client-server-protocol.rst`, `operational-transform.rst`, `model-code-walk.html`,
`faq.html`. `convspec.html` is a TOC render with no extra content.

**The thing that is not there: semantic operations.** There is no `AppendBlip`, no
`DeleteBlip`, no `MoveBlip`, no `SetBlipDeleted`, no `SetConversationProperties`, no
`SetAcknowledged`, no `AddThread`, no `SetThreadDwell`, no `BlipSubmissionChange`.
`grep -r` over the whole corpus returns zero hits for every one. `AddParticipant`
appears twice, both times as prose. Those names are client-side model methods from
the Google-internal Java implementation — they are not protocol operations, and they
are in nothing we have fetched. **Do not design against them.**

What *is* on the wire is in `wavespec.html` Appendix B — the `federation.protodevel`
file that `wavespec.rst` §Protocol Buffers `include::`s, and which is therefore
missing from the `.rst` we fetched. The HTML render was built with the include
resolved. **Our corpus effectively contains the wire format; the `.rst` alone does
not.**

## 2. The operation set that actually exists

`wavespec.html` Appendix B, verbatim:

> An operation within a delta. Exactly one of the following seven fields must be
> set for this operation to be valid.
>
> ```
> message ProtocolWaveletOperation {
>   // A document operation. Mutates the contents of the specified document.
>   message MutateDocument {
>     required string document_id = 1;
>     required ProtocolDocumentOperation document_operation = 2;
>   }
>   // Adds a new participant (canonicalized wave address) to the wavelet.
>   optional string add_participant = 1;
>   // Removes an existing participant (canonicalized wave address) from the wavelet.
>   optional string remove_participant = 2;
>   // Mutates a document.
>   optional MutateDocument mutate_document = 3;
>   // Does nothing. True if set.
>   optional bool no_op = 4;
> }
> ```

**Four fields.** The comment says seven; the comment is stale, and the corpus does
not tell us what the other three were. Treat four as authoritative.

A complete closed set of four, of which exactly one does anything to content:

1. **There is no semantic conversation operation.** Appending a blip, deleting a
   blip, marking it deleted, adding a thread, acknowledging one — all of these are
   `mutate_document` against the manifest or a user-data document. The protocol has
   no idea what a blip is.
2. **Authorisation is per-delta, not per-operation** (§10).
3. **There is no document-creation operation.** A `mutate_document` naming a
   `document_id` the server has never seen must be materialised server-side. That
   is an inference from the absence, not something either spec says.
4. **`no_op` is a first-class operation** — a version bump with no state change.

**[ours]** Our stage-0 spec is to define 6–8 operations. Wave's protocol needed
four and its client layer needed a whole vocabulary above them. We are choosing to
put the vocabulary *in* the operation set, which is better: the vocabulary becomes
replayable, diffable and auditable, all of which the event log gives us free and
which Wave could not have without the `model.adt` layer. We are adding operations
Wave did not have, not recovering ones it lost.

## 3. Document operations and their components

`wavespec.rst` §Document operation components: a document operation is a
streaming program over the input document, carrying two pieces of state beyond
the document — a **cursor**, and an **annotations update** (annotation key →
`(old-value, new-value)` pairs). The invariants are the whole grammar:

> Initially, the cursor is to the left of the first item, and the annotations
> update is empty.
>
> After the final component, the annotations update must be empty, and the cursor
> must be to the right of the last item in the input document.

An operation is a balanced program that consumes its input exactly and leaves no
dangling annotation state. Components, in the spec's four-way classification:

| Class | Components | Cursor | Output |
|---|---|---|---|
| update | `retain(itemCount)`, `replaceAttributes(old, new)`, `updateAttributes(updates)` | advances | yes, modified |
| insertion | `characters(s)`, `elementStart(type, attrs)`, `elementEnd` | does not move | yes |
| deletion | `deleteCharacters(chars)`, `deleteElementStart(type, attrs)`, `deleteElementEnd` | advances | no |
| annotation | `annotationBoundary(ends, changes)` | does not move | no |

And the ten fields that carry them on the wire
(`wavespec.html` Appendix B, `ProtocolDocumentOperation.Component`):

> ```
> optional AnnotationBoundary annotation_boundary = 1;
> optional string characters = 2;
> optional ElementStart element_start = 3;
> optional bool element_end = 4;
> optional int32 retain_item_count = 5;
> optional string delete_characters = 6;
> optional ElementStart delete_element_start = 7;
> optional bool delete_element_end = 8;
> optional ReplaceAttributes replace_attributes = 9;
> optional UpdateAttributes update_attributes = 10;
> ```

Six things about this, in order of importance for designing a body-replacement
operation.

**1. Deletes carry the deleted value.** `deleteCharacters(characters)` — "The
characters must match the actual characters in the input document." A delete is a
*checked* delete, not a range. This is the mechanism behind the spec's
invertibility promise:

> Document operations are invertible; for any document operation `op` that turns
> an input document A into an output document B, an inverse operation that turns
> B into A can always be derived from `op` without knowledge of A or B.
> — `wavespec.rst` §Document operations

Note the strength: the inverse comes from the *operation alone*. It holds because
the operation carries everything it destroys. A range-delete-without-content has
no such property. **[ours] Our `ReplaceBody` is invertible for a different
reason — the previous body is already a row in the log — and that reason does not
survive transport. An operation that crosses a wire must carry what it destroys,
or it is not invertible.**

**2. Whole-body replacement is one closed-form operation.**
`deleteCharacters(entire-old-body)` then `elementStart(body)` /
`characters(new)` / `elementEnd`. The delete consumes the whole input, leaving the
cursor at the right end; the insert produces the new output. Both invariants hold.
The inverse is the same shape with the strings swapped, derivable from the
operation alone. **There is no need for a "replace body" concept at the algebra
level** — that concept exists only to make the client code and the event log
readable. Note also that the operation is a pure function of its input: "For the
purpose of this specification, the operation does not modify the input document,
although implementations that perform destructive updates are possible."

**3. You cannot create an element and set attributes on it in two steps within
one operation.**

> This component must be terminated with an elementEnd. Between an elementStart
> and its corresponding elementEnd, only insertion components are permitted.

Symmetrically for `deleteElementStart`. There are no input items inside a freshly
inserted region, so nothing there can be retained or updated; attributes arrive
with `elementStart(type, attributes)` and that is the only way in. Corollary: **a
body-replacement operation that rebuilds a whole document is simpler than one that
patches a document**, because rebuilding lets every attribute ride in on its own
`elementStart`.

**4. Annotation state is explicit in the operation.** Making text bold means
opening the annotation, inserting, closing it:

> `annotation-boundary(ends, changes)` — […] Ends is a set of annotation keys; these
> keys are removed from the annotations update. […] An operation must not contain
> two consecutive annotationBoundary components. Ends must only contain keys that
> are part of the current annotations update.

Formatting is therefore *not* nesting and *not* implied by surrounding markup: it
is a pair of markers bracketing a run of characters. That is the real reason Wave's
rich text "behaves in a much more natural way when two clients concurrently edit
overlapping regions of text" (`convspec.rst` §Schema Design) — there is no `<b>` to
interleave with anything. **[ours] We get formatting as per-block attributes at
stage 1, which is the same idea one level coarser.**

One source inconsistency, so nobody wastes an hour on it: the prose classifies the
component as `annotationBoundary`, the definition heading calls it
`annotation-boundary(ends, changes)`, and the wire field is `annotation_boundary`.

## 4. The document is a token stream, and it is a forest

`wavespec.rst` §Documents (the second one, under §Protocol Specification) is not
about XML:

> A document is a sequence of items, where each item is a character, a start tag,
> or an end tag. Each item has a key-value map of annotations. […] Each end tag
> terminates the rightmost unterminated start tag; the tag name is implicit. The
> number of start tags in the document equals the number of end tags, and for every
> prefix of the document, the number of start tags equals or exceeds the number of
> end tags. Thus, start and end tags nest properly, and there are no self-closing
> tags.

And then the sentence that explains the entire blip schema:

> Note that a naive serialization of the document without annotations into a string
> is not formally an XML document because it can have multiple elements and
> characters at the top level, while XML requires a single root element. How to
> interpret the document as XML is up to the application.

**There is no root element.** A Wave document is a forest, not a tree. That is why
a blip document can be `<contributor/>`, `<contributor/>`, `<body>` — three
top-level elements, no wrapper — and why the manifest is a single `<conversation>`
with no enclosing element. Only the *interior* of an element is properly nested;
the top level is flat. The prefix-balance rule is the entire structural invariant:
a Dyck-word condition, checkable in one linear pass. That is the closest thing in
the corpus to a formal statement of what a document may contain, and it is far
weaker than a schema.

`convspec.rst` §Document namespace and validation supplies the rest: ids are
`+`-separated tokens whose first token is the namespace, which together "determine
the type of document (its schema)", and "Operations which violate the schema for a
document must be rejected by the server." Namespaces: `b` for a blip document
(`b+a8w3SD_k`), `conversation` for the manifest, `conv` for a conversation wavelet
(`conv+root`). Anything else is a data document.

**[ours] Take both.** A document id is `namespace+local` and the namespace is the
type tag — free to carry, and it means a reader can tell a blip from a manifest
from an attachment without a lookup; stage 0's schema should carry it. And the
server rejects schema-violating operations, which stage 2 needs and is easy to
forget, because the client that produced the operation believed it was valid.

### The blip schema, in full

Allowed elements: `contributor`, `body`, `line`, `image`, `reply`. Allowed
annotation key prefixes: `style/`, `user/`, `link/`.

**`body`** — "The first child of the body element must be a line element. If a
document contains two body elements then the first is the canonical body and
others should be ignored or removed."

**`line`** — the interesting one:

> The displayed textual content of a blip is broken up into lines. Each line is
> preceded with a "line" element. The line element must be an empty element, that
> is, having no other items between the begin element and the end element.

Attributes: `t` (type — `h1`–`h5`, or `li`), `i` (indent, only meaningful for
`t="li"`), `a` (alignment — a/m/r/j), `d` (direction — l/r). So:

```
<body>
  <line></line>The is a theory which states
  <line></line>that if ever anybody
  <line></line>discovers exactly what the
</body>
```

**`line` is a marker, not a container.** It is a void element that *precedes* its
content rather than wrapping it, and heading level, list membership and indent are
attributes on a flat marker. **Paragraph and list structure is not nested.**
There is no container whose open and close can be separated by a concurrent edit,
because there are no containers.

`[correction]` `wave-model.md` §6 attributes the resistance to nesting to
"structured HTML" in general. The mechanism is narrower and stronger: Wave's own
paragraph structure is flat too, and the FAQ's complaint is about *arbitrary*
nesting, not about markup as such ("HTML makes OT difficult if not impossible.
Wave documents do have schemas"). We are right to reject HTML and right to use flat
blocks — they are the same decision.

**`image`** — a typed embedded node referencing a *different document in the same
wavelet*, not a blob and not a URL:

```
<image attachment="a+sadkfd">
    <caption>A lazy dog.</caption>
</image>
```

That is already the design `AGENTS.md` calls "typed document nodes", a year early.
See `reference/wave-specs/attachments.rst` for the blob lifecycle.

**`reply`** — the inline-reply anchor, and the most important element in the file:
"It has an attribute 'id' that contains the id of the thread whose location it
marks." It is spliced into the text stream with nothing around it:

```
<line></line>There is a theory which states that if ever<reply id='aF8j_s'></reply> anybody
```

**`user/` annotations** — Wave federated live cursors and selections through the same
operation stream: `user/d/<session id>` covers the whole document with a
comma-separated `(userid, timestamp [, IME composition state])` list, `user/r/` is
the selection range, `user/e/` is the caret. Session ids must include the server's
domain "to avoid name clashes when federating waves".

**[ours] Our stage-3 `draft-preview` is strictly better and costs nothing to be:
ephemeral, never in the log, never federated.** The corpus supports this reading —
the spec's own defence against being drowned by cursors is a timeout ("clients …
stop displaying the users carat after a period of inactivity"), which is an
admission that the operation stream is the wrong place for them.

## 5. Blip lifecycle

### Creation

`convspec.rst` §Mechanisms §Creating a new blip, in full — two sentences and no
more:

> To add a new blip to a thread an operation is sent to insert a blip element (with
> a unique id) to the thread in the conversation manifest. The added blip document
> may or may not be empty

The id is client-generated, `b+`-prefixed, unique within the wavelet. There is no
blip-creation protocol because there is no create operation: an insert into the
manifest is the whole of it, and the server materialises the document.

§Creating a reply thread:

> To add a new thread an operation is sent to insert a thread element (with a unique
> id) to the replied-to blip element in the conversation manifest. If the thread is
> an inline reply an anchor element must first be inserted in the replied to blip.

**This is a two-document mutation and the spec does not say it is atomic.** Insert
`<reply id="t1"/>` into blip `b+a`, then insert `<thread inline="true" id="t1">`
into the manifest. Under an operation stream that transforms per-document, those
two transform independently and can survive in different orders at different
replicas. The result is a manifest thread with no anchor, or an orphan anchor with
no thread — and both are schema-valid, so server validation will not catch them.

This is not sloppiness; it is inherent to having no transaction primitive.
`client-server-protocol.rst` §ProtocolWaveletDelta puts atomicity one level up, in
the delta — which is the right answer. **[ours] our atomicity unit is the event,
and a reply-creation must be one event touching both the structure and the
anchor.** `docs/specs/0001-wave-0.1-protocol.md` should say so.

### Contributors

`convspec.rst` §contributor, verbatim:

> Each contributor element has a single required attribute 'name' with the id of a
> participant who has contributed to the blip content. If there are duplicates
> (which may occur with concurrent editing) then the first is the canonical
> contributor and the others should be ignored or removed. Individual contributors
> are responsible for adding themselves to this list. This allows for "trivial"
> contributors such as annotators to voluntarily omit themselves. Absolute
> contributor information may be recovered from the operation history if required.

Four consequences, all uncomfortable. **There is no author field** — a blip does not
record who wrote it; the contributor list is a self-declared set of `<contributor>`
elements in the blip document, above the `<body>`, in the same OT-transformed
document as the text, so **anyone can add or remove any contributor**. Duplicates
resolve first-wins, and "first" means *first in document order*, which is
OT-determined — under concurrent self-additions the canonical contributor of a blip
is decided by transform order, not by who typed first. And the escape hatch is the
operation history: "the document is not the record of authorship; the log is." Wave
knew it and had no better option.

The principle behind all of it is stated once, in §Documents:

> As a general principle of data modeling in waves, metadata is embedded in
> documents where it can be manipulated by operations. The conversation metadata
> includes the message structure and contributors.

**Metadata is in the document because operations are the only mutation primitive in
the system.** There is no other way to make a piece of metadata mutable by a
participant. Everything else in this section follows. **[ours] We have a real event
log and a real schema, so we do not have that constraint and should not inherit the
consequences.** Authorship, timestamps and structure belong in columns, where the
server validates them, no concurrent editor can touch them, and nobody has to guess
whether the first `<contributor>` in document order is canonical.

### Deletion

`convspec.rst` §Mechanisms §Deleting a blip. The densest paragraph in the spec,
and every clause is a decision we have to make:

> Deleting a blip involves deleting the blip, any inline replies to the blip, and
> (optionally) any non-inline replies to the blip. This mechanism deletes only
> inline replies.
>
> A blip is deleted by sending mutations that:
>
> - Delete all subordinate inline threads by:
>   - Deleting all blips in the thread
>   - Removing the thread element from the conversation manifest
> - Transform the blip's document to an empty document
> - Set the "deleted" attribute value to 'true' on the blip's conversation manifest
>   element if the blip has non-inline replies, else deletes the element entirely.
>
> After a blip is deleted, non-inline replies to that blip are still nested within
> their parent in the conversation manifest. They may be rendered as children of a
> deleted blip. Future restructure operations may allow the children to be
> re-parented. If a deleted blip has no remaining replies then the blip entry should
> be deleted from the conversation manifest document. If the deleted blip was the
> last in a thread then the thread entry should be removed from the manifest
> document.
>
> Edits that occur concurrently with a blip deletion are nullified in transform.
> Concurrently created replies to a deleted blip are deleted if the blip has no
> replies, but survive if the blip element remains (with "deleted" set to "true").

- **A cascade of at least four operations across at least two documents**, with no
  cascade primitive.
- **The manifest element is *conditionally* retained** — `deleted="true"` survives
  only if the blip has non-inline replies whose nesting depends on it; otherwise the
  element is removed outright. So `deleted` is not a tombstone marker, it is a
  re-parenting anchor, and that is the only reason it exists.
- **The blip's *document* is emptied, not removed** — and per §Display "Blip
  documents in a wavelet that are not referenced in the conversation manifest
  should not be displayed", while §Model says "Documents not referenced by the
  conversation manifest are data documents and are not part of the conversation
  content." So **deleting a message converts its document into a data document.** It
  stays in the wavelet, addressable by anyone holding the id, subject to schema
  validation, and stops being rendered. Wave never specified garbage collection of
  blip documents, because no operation could express it — there is no
  `delete_document`.
- **Concurrent edits are nullified in transform** — the delete wins and the operation
  vanishes rather than becoming a no-op or an error. That is the OT-native answer and
  it is a good one.
- **Concurrent replies are conditionally nullified** — deleted if the blip ended up
  with no replies, **surviving** if the manifest element is still there. The outcome
  depends on whether some unrelated condition happened to hold, and the spec is
  candid enough to say so.

`[correction]` `wave-model.md` §3 says "`<blip deleted="true">` is a soft delete.
The blip stays in the manifest so that replies anchored to it survive." Right about
inline replies being destroyed by the same action; wrong about the mechanism — the
element survives only for *non-inline* replies. Soft delete is not a general
tombstone policy, it is a narrow conditional retention rule.

**[ours] Our delete should be one event, not four operations in two documents.**
And it should record the removed body in the log — which it will, because the log is
append-only — so undo is a re-append rather than a re-fetch. Whether we keep a
tombstone row or hard-delete is a stage-0 decision, and the honest answer is keep
the row, mark it deleted, keep the body: deletion is a derived view, never a loss.

## 6. Conversation structure operations

Everything here is a document operation on the document whose id is literally
`conversation`. There are no named operations. Mapping the names you asked about
onto what the corpus contains:

| Asked about | What actually exists | Where |
|---|---|---|
| `AppendBlip` | `elementStart(blip, {id})` … `elementEnd` at a position in the manifest | §Creating a new blip |
| `DeleteBlip` | not one thing: empty the document, delete or flag the manifest element, cascade inline replies | §Deleting a blip |
| `SetBlipDeleted` | `updateAttributes(blip → deleted="true")`, conditional on having non-inline replies | §Deleting a blip |
| `MoveBlip` | **nothing.** Ordering is document position; "moving" is a document operation that relocates the element. No operation, no spec | §Mechanisms preamble |
| `SetConversationProperties` | nothing named; `<conversation>`'s attributes (`sort` + five `anchor*`) mutate with `updateAttributes` like any other | §conversation |
| `SetAcknowledged` | **nothing in the protocol.** Read state is a *document*. See §9 | — |
| `AddThread` / `SetThreadDwell` | `elementStart(thread, {id, inline})` … `elementEnd`; "dwell" appears nowhere in the corpus | §Creating a reply thread |

The section's preamble is the spec admitting the gap:

> This section describes some mechanisms for changing the conversation structure.
> Additional mechanisms remain to be defined. In addition, the interactions of
> concurrent modifications have yet to be detailed.

So: no move, no reorder, no re-parent, no merge, no draft/submitted state. Create,
reply, delete — genuinely all of it. §Roadmap lists what was promised and never
delivered: "A mechanism for signalling blip submission", "A mechanism for
signalling relevance of changes", "Modification timestamps", "Cursors and
selections".

### Ordering: what the `sort` attribute actually does

This is the one place `wave-model.md` is flatly wrong and the spec is unambiguous.

`[correction]` `wave-model.md` §3 says:

> **Thread ids carry no meaning.** They are identity, not ordering. Ordering is
> the `sort` attribute on `<conversation>`, compared lexicographically.

Two orderings, one sentence; only the first half is right. **Blip ordering is
document position** — §Display: "Blips are displayed in the order that they appear
in the conversation manifest, going from top to bottom." Thread ids are "unique
within the conversation" and "have no semantic meaning", and the reason is that a
thread's position is its sibling index among its parent's blips, which is document
order.

**The `sort` attribute orders *wavelets*, not blips.** §conversation: "The value of
the sort attribute is used to determine the order of peer conversation elements by
sorting on sort values lexicographically." And §Private Replies §Examples: "The
sort attribute determines sibling wavelet sort order by lexicographic value
order." `<conversation sort="…">` lives on the manifest of a *sub-conversation
wavelet*, where the parent's job is only to say where that restricted wavelet
appears. So `sort` is a peer-wavelet z-order key, it exists only for private
replies, and the meaning of its *values* is never specified — the examples use
`"m"`, `"p"` and `"r"`. Nothing anywhere uses `sort` for read state.

### The manifest grammar, complete

Three elements, four attributes (`convspec.rst` §Conversation Manifest Document,
§Elements):

- `<conversation>` — children: zero or more `blip`. Attributes: `sort`,
  `anchorWavelet`, `anchorManifestOffset`, `anchorVersion`, `anchorBlip`,
  `anchorOffset`.
- `<blip id="b+…">` — required `id`, optional `deleted`; children: zero or more
  `thread` and `peer`.
- `<thread id="x…" [inline="true"]>` — required `id`, optional boolean `inline`;
  children: zero or more `blip`.
- `<peer id="…">` — `id` of a data document that is neither a blip nor the manifest.

> Blip elements are wrapped in a grouping element 'thread', except for top-level
> blips which belong to an implicit root thread. A blip may have multiple child
> 'thread' elements representing replies.

> The "inline" attribute determines whether the thread is anchored inline in the
> parent blip. The default value for "inline" if false, that is, the inline
> attribute not being present is the same thing as inline=false.

> All sibling blips in a thread element are considered a reply to the parent blip
> element.

That last one: **a thread's blips are all siblings and all replies to the same
parent.** There is no reply-to relationship *within* a thread; the first blip is not
"the" reply. Threading is one level deep from the parent's point of view. How this
grammar becomes pixels is §7.

`[correction]` On `<peer>`: `wave-model.md` §3 calls it "Wave's 'consistency'
mechanism for non-conversational shared state". The word "consistency" appears
exactly once in the entire corpus, in an HTML comment inside an example
(`<!-- consistency peer id -->`). The spec text says only that a `peer` element's
id names a data document that is not a blip or manifest, and specifies no semantics
at all. Whether it was a consistency hint or a leftover is not recoverable from what
we have. **[ours] Do not build anything on `<peer>`.** If we want "this blip is
attached to that shared data document", it is a column.

## 7. Display semantics

`convspec.rst` §Display, in full, minus the parts covered above. It opens by
disclaiming any authority, which is worth quoting because everything below is
guidance rather than specification:

> The below isn't meant to constrain client implementations, but to give guidance
> on providing a consistent user experience.

**What belongs in a conversation view.** Membership of a view is determined by the
wavelet id and by permission — not by a flag:

> A conversation should be displayed as a single unit and may reference more than
> one wavelet. A wavelet is considered to be in a conversation view if it has a
> wavelet id in the "conv" namespace and the user has permission to access the
> wavelet. Wavelets other than the root in a conversation view should reference
> another via an anchorWavelet attribute.

So `conv+` in the id is what makes a wavelet conversational, exactly as `b+` makes
a document a blip (§4). Conversation-ness is a property of the id namespace.
**[ours] Worth copying as a convention: `conversation` and `blip` are types you can
read off an id without a lookup.**

**Blip order and the root thread.** "Blips are displayed in the order that they
appear in the conversation manifest, going from top to bottom." Top-level blips
belong to an implicit root thread (§6). There is no root element and no root thread
in the document; both are implied by the absence of a parent.

**Non-inline threads indent:**

> Threads are indented from the content of their parent blip unless they have a
> property value of inline=true.

That is the entire difference between the two thread kinds as far as layout is
concerned: indentation, or attachment at a position in the parent's body. There is
no third kind, no "collapsed" thread, no depth limit, and no rule for what happens
when indentation gets deep.

**Inline threads attach by id to a `<reply>` marker in the parent's body**, which
is where the position actually comes from — see §8. From §Display: "The location of
non-private inline replies is denoted with a reply element in the thread and should
be displayed indented at that location." The manifest thread's `inline="true"` is
what distinguishes it from a `thread` sibling; the `id` is what finds the position.
**Two attributes with two different jobs, in two different documents.** The manifest
says *how to render* (indent vs attach); the marker says *where*.

**Sub-conversations are positioned by the anchor attributes** listed in §6, and the
display rule is where Wave's offset problem bites:

> Note that the anchor position is given for version at which the private reply was
> created, and is recorded in the "anchorVersion" attribute. The proper display
> location for the private reply will depend upon keeping track of how that
> historical position moves as documents are mutated.

"The proper display location … will depend upon keeping track of how that historical
position moves" — that is the whole cost of cross-wavelet anchoring, stated as a
client obligation with no mechanism attached.

**Private inline replies must be visibly private:** "The display of private inline
replies should include an indication that it is private, such as displaying the
participants for that wavelet, along with the content of the sub-conversation." Note
that the client is told to *label* it, not to *hide* it — because the server already
never sent it. The security property is inherited from the object boundary
(§11), and the label is disclosure to someone who is already entitled.

**Ordering of sub-conversations** is by `sort`, lexicographically — see §6. Nothing
else in the display rules mentions `sort`, and nothing anywhere uses it for anything
but ordering peer wavelets.

**What the display section does not say:** how a blip renders (fonts, timestamps,
avatars), how draft state looks, how a deleted blip renders, what happens when a
thread's parent is deleted beyond the one sentence about nested replies (§5), or
how indentation is bounded. The display model is genuinely thin — five rules and a
couple of SHOULD-style clauses. That thinness is itself informative: Wave's
complexity was in the data model, not the rendering.

## 8. Anchors, properly

`wave-model.md` §4 says Wave anchored inline replies with an integer offset plus a
version, and that this forced a server round-trip. **[correction]** That is half
true, and the half that is true is the half we do not copy. There are two
completely different anchoring mechanisms and they are not comparable.

**Same-wavelet inline replies were anchored by id to a marker element in the
content.** The blip document contains `<reply id="t1"/>` at the anchor position; the
manifest contains `<thread inline="true" id="t1">`; they are matched by id. The
anchor's position is wherever the `<reply>` element happens to be after OT —
resolved locally, by the same transform that moves the text around it, with no
version, no offset and no server involvement.

**Cross-wavelet (private) replies were anchored by offset plus version.** The
sub-conversation's manifest carries:

> `anchorWavelet` — The id of the wavelet that this conversation is a reply to.
> `anchorManifestOffset` — An integer offset into the document sequence for the
> parent's conversation manifest.
> `anchorVersion` — The version of the parent wavelet when the private reply was
> created.
> `anchorBlip` — The id of the blip document in the parent wavelet that anchors the
> reply.
> `anchorOffset` — An integer offset into the replied-to blip document that anchors
> the private reply.

Two offsets, not one: `anchorManifestOffset` is into the *manifest's item sequence*
(where in the parent's ordering the sub-conversation belongs) and `anchorOffset` is
into the *blip's item sequence* (the inline position). And:

> The location and version attributes refer to the corresponding blip element in the
> replied-to conversation's manifest document at some previous version. This ensures
> the information is still present if the parent blip is deleted.

The offset-plus-version dance exists because **the two wavelets have separate
operation streams and separate versions.** There is no shared transform to move the
anchor, so the only way to express a cross-stream position is to record where it was
and ask the owner to re-derive it. Hence "A forthcoming mechanism will allow
clients to request a server to transform a location to the current version for
rendering." That forthcoming mechanism is the smoking gun, and it is only
load-bearing for private replies.

**[ours] This is the strongest argument in the corpus for our anchoring rule, and
it is stronger than `wave-model.md` makes it.** `AGENTS.md` says "Anchors are
block ids, then relative positions. Never integer character offsets." Our block-id
anchor is *closer to what Wave actually did for inline replies* than the offset
tuple is. Wave's offset anchors are not an alternative we rejected on ergonomic
grounds; they are a workaround for a boundary — the wavelet boundary — that we do
not have until stage 6. When stage 6 arrives and a `SubConversation` anchors into
its parent, the cross-stream problem is real again and the honest move is to
re-derive it then, with whatever mechanism stage 4 gives us. Block ids are right
for stage 1 precisely because they are the answer Wave arrived at for the
same-wavelet case.

## 9. Read state and acknowledgements

**There is no acknowledgement in the Wave protocol** — not in
`ProtocolWaveletOperation`, not in the manifest grammar, not anywhere. Read state
is a **document in a user-data wavelet**, mutated with `mutate_document`, like
everything else.

`wavespec.rst` §Wavelets, verbatim:

> For example, per-user data for a user in a wave, such as the user's read/unread
> state for the wave, is stored in a user-data wavelet in the wave with the user as
> the only participant. The user-data wavelet only appears in this user's wave view.

and, on why it is exempt:

> For example, a user-data wavelet is always hosted by the user's wave provider,
> regardless of where the rest of the wave is hosted. Indeed, user-data is not
> federated, i.e., not shared with other wave providers.

So the full mechanism is: a second wavelet, with a second participant list of
length one, with its own host, on its own provider, holding a document, holding an
attribute, mutated by the same operation algebra. **One integer of user state cost
an entire nested object with its own identity, hosting relationship, replication
rules and federation exemption** — and the exemption is not a property of the data,
it is a rule the host has to remember to apply.

**[ours]** `wave-model.md` §2 and ADR 0001 already say read state should be
`last_seen_event_seq` per `(user_id, conversation_id)`. The corpus is not merely
indifferent to that choice; it is a case study in what happens when you have only
`mutate_document`. Wave's read state is the argument for ADR 0001, and it is a much
stronger argument than the one currently written down. Two properties follow for
free and are worth writing into the stage-0 spec:

- **Read state is replayable and auditable**, because it is in the log. Wave's was
  not — it was in a document, so "when did Alice last read this" was answerable
  only by replaying the user-data wavelet.
- **It costs no operation type.** It is a field on an existing event, or one
  dedicated `MarkRead(user, seq)` event. Given §2, adding one honest operation is
  cheaper than Wave's answer by an order of magnitude.

## 10. Wavelet updates: what the wire carries

`wavespec.rst` §Wavelet Update and Appendix B. The stanza is thin; the payload is
everything.

**Stanza.** A `<message>` carrying a PubSub event whose item contains
`<wavelet-update wavelet-name="…">` with zero or more `<applied-delta>` children and
an optional `<commit-notice>`. `waveschema.rnc` confirms that shape and that nothing
else is permitted inside `wavelet-update`. `wavelet-name` is a URI —
`wave://initech-corp.com/acmewave.com$w+4Kl2/conv+3sG7` — whose host part is the
*hosting* provider, first path element is the wave, last is the wavelet.

**Delta and applied delta.** `ProtocolSignedDelta` is `{ required bytes delta = 1;
repeated ProtocolSignature signature = 2; }`. `ProtocolAppliedWaveletDelta`:

> ```
> required ProtocolSignedDelta signed_original_delta = 1;
> optional ProtocolHashedVersion hashed_version_applied_at = 2;
> required int32 operations_applied = 3;
> required int64 application_timestamp = 4;
> ```

Three properties worth having. **The submitted bytes are never rewritten** — a host
relays `signed_original_delta` untouched and records the transform result separately
as `hashed_version_applied_at`. This is what `google-wave-architecture.rst` §Protocol
buys with signatures ("These signatures travel with the operations and evil.com must
host the signatures together with the operations"), and it works *because* the relay
cannot alter the signed payload. Every hop adds a wrapper, never an edit. **Intended
version and applied version are both on the wire** —
`ProtocolWaveletDelta.hashed_version` is where the submitter meant it to go,
`hashed_version_applied_at` is where it ended up, and the difference is what
`operational-transform.rst` calls "the
   inferred server path". **Every applied delta is timestamped**, and
`application_timestamp` is `required` — timestamps are a property of the transport
envelope, not something an operation carries. §Roadmap lists "Modification
timestamps" as undelivered; they were delivered here, in the wrong layer, where
nobody can use them for ordering because they are not part of the transform.

**Authorisation lives on the delta envelope, not on operations:**

> ```
> message ProtocolWaveletDelta {
>   required ProtocolHashedVersion hashed_version = 1;
>   required string author = 2;
>   repeated ProtocolWaveletOperation operation = 3;
>   repeated string address_path = 4;
> }
> ```
>
> Wave address of the contributor. Must be an explicit wavelet participant, and may
> be different from the originator of this delta.

One author, one authorisation path, for the whole delta. `address_path` is the
delegated path: "The nodes on the 'overt' path from the originator through the
address access graph leading up to (but excluding) the author. The path excludes any
initial segments of the complete path which come before a WRITE edge in the graph."

   Note "Must be an explicit wavelet participant". **The server's authorisation check
   is a membership check, and it happens on the delta envelope.** There is no
   per-operation authorisation and no per-operation identity. That is a clean design
   and it is the direct ancestor of our "the server is responsible for membership"
   rule.

**History and the rolling hash.** `<delta-history>` carries `wavelet-name`,
`start-version`, `start-version-hash`, `end-version`, `end-version-hash` and an
advisory `response-length-limit`; versions must fall on delta boundaries. Responses
carry zero or more `<applied-delta>`, plus `<commit-notice>` and optionally
`<history-truncated>`. The hash:

> The initial hash value H(0) is the wavelet-name. The hash value H(n) is computed as
> SHA256( H(n-1) + delta )[0..20]. The '+' operator means that the hash and the delta
> are concatenated.

21 bytes, chained over the whole history, and every history request must quote the
hash at *both* endpoints. So a receiver can detect a fork or a corrupted gap without
a round trip and without trusting the sender's version numbers.

**`commit-notice` versus `applied-delta`** is a distinction the federation protocol
needed and no single-server protocol thinks about: "`commit-notice` — OPTIONAL
element indicating that some range of the returned deltas has not been committed to
persistent storage by the hosting wave server." **Applied and committed are
different states**, and a receiver that conflates them will serve reads from data a
crash can erase. Stage 5 (snapshots plus an outbox) has the identical hazard and
the identical fix. Two lines of design, free by reading the spec.

**Gap detection** is by consecutive version numbers — "This condition is easily
verified because applied operations carry consecutive version numbers." The worked
case is the failure mode we will hit at stage 7:

> One way that a wave server can develop such a gap in the operation history for a
> remove wavelet is when no participant from its domain participates in the wavelet,
> at time t1, and then later, at time t2, a participant from its domain is added to
> the wavelet. The host federation gateway responds by sending the new
> AddParticipant operation forwarding all ensuing new operations to the federation
> proxy, but the latter must itself turn around and request the prior operations.

**Reliability and signing.** A persistent per-remote-domain queue of outgoing
operations, held until receipt is acknowledged, with exponential-backoff
reconnection, sent "in order". `<signer-request>` fetches the certificate chain for a
wavelet whose signer is unknown; the chain is base64 DER, "almost as in PEM",
target-certificate-first. Note `ProtocolSignature.SignatureAlgorithm` is
`SHA1_RSA = 1` — SHA-1, in a protocol whose history hash is SHA-256, written in
2009.

**Client/server** (`client-server-protocol.rst`, v2.0, mostly `TBD`).
`ProtocolOpenRequest` names a wave id and a `wavelet_id_prefix` where "the empty
string matching all wavelets in the given wave"; the client "MUST NOT send mutations
for a wave id that it has not issued a ProtocolOpenRequest for"; "Only one submit per
wavelet may be outstanding at any one time"; deltas apply atomically. And §Appendix A:
the open-source server's wave list *was* a wave — `"indexwave!indexwave"`. We should
not do that.

## 11. Access control

`access-control.rst` is a whitepaper by Jon Tirsen, and it is **not about roles**.

`[correction]` `wave-model.md` §8 says "Wave wavelet roles are `BOTH` (edit),
`EDIT`, `READ`, `DENY`, with `DENY` winning", citing this file. **Those four names
appear nowhere in the fetched corpus.** What the corpus says:

`faq.html`, §Protocol & Data Models:

> As of right now the Access Control to a wavelet is simply boolean, that is, you
> either have full read-write access to a wavelet, or you have no access to a wave-
> let. There have been recurring questions about finer grained controls, and while
> ACLs are currently under discussion, at this point we don't have anything solid
> enough to put forward as a proposal.

`access-control.rst` §Executive summary: "Different levels of access to a wavelet is
still to be defined." And §Per-wavelet access control, the entire section:

> Google Wave will eventually support some level of access control on a wavelets but
> requirements and implementation plans have yet to be determined. For example:
>
> - A "commenter" role whereby a user can only create new blips and edit their own
>   blips.
> - A "confidential" mode (on the whole wavelet) or role (on a participant) where
>   participants can't add new participants.

So the `BOTH`/`EDIT`/`READ`/`DENY` enum existed in Google's internal client model
and was never specified. Recommendation: **mark it `[unverified]` in
`wave-model.md` §8** and cite §Per-wavelet access control for what *is* specified.
`commenter` and `confidential` are better-founded starting points for stage 6
anyway, being stated as intent rather than as a shipped enum. Note also that
`commenter` implies an authorship field the protocol cannot enforce (§5) — a direct
contradiction inside Wave's own design.

What the whitepaper does specify is a three-level model —
individual → account → address → wavelet — with the middle two collapsed into a
directed graph of address-to-address edges:

> Wave access control is defined as:
>
> - which individual or robot has access to a specific account,
> - what access an account has to an address,
> - and finally what access an address has to a wavelet

> * **Indexed to (INDEX)** - wavelets addressed to address B will be written into
>   the index of the account associated with address A (transitively).
> * **Add (ADD)** - address A can add address B to wavelets.
> * **Add myself as (ADD_ME)** - address A can add address A to wavelets as address B.
> * **Read (READ)** - address A can read wavelets addressed to address B.
> * **Write (WRITE)** - address A can do anything as address B. This could also be
>   called "act as".
> * **Grant (GRANT)** - address A can grant additional access edges to address B.

An edge is a document element in a data document in a wavelet:

> ```
> <grant from="a@example.com" to="b@example.com" until="2009-06-14T13:31Z">
>   <access>INDEX</access>
>   <access>READ</access>
> </grant>
> ```

Every account has an **access wave**, identified by its canonical address,
containing the reachable sub-graph; the provider maintains it by copying authorised
edges it encounters while indexing waves. Federated edges carry a `until` and "have
to be refreshed within that time period or they are no longer valid".

Groups are `ADD_ME` edges, and the distinction is load-bearing: "an important
detail of groups in wave is that being a member of a group does not allow you to
directly write into a wave which that group is addressed to. Instead it lets you
add yourself as a direct participant to that wave." Delegation (`WRITE`) is how
Spelly and robots act on a user's behalf, and it is how `ProtocolWaveletDelta.author`
can differ from the delta's originator.

Authorisation is a **chained signature walk**, and this is the part to read twice:

> An operation always contains the path of authorization from the canonical address
> to the address the account wants to perform an operation as excluding any initial
> WRITE edges. Using the information available in the access wave the client builds
> the path and inserts it into the operation that it sends to its wave provider.
> After it has optimistically applied the operation to the wave in the client it
> sends it to its wave provider who then signs and forwards the operation to the
> next wave provider in the path. Every wave provider on the path will validate and
> sign the operation before it is finally forwarded and applied at the wave provider
> that owns the wavelet.

And the cost of that, stated plainly:

> If an authorization fails, the client has typically already optimistically applied
> the operation to the wave so will either need to reverse those operations or
> indicate an error to the user.

Wave accepted that **an unauthorised operation reaches the user optimistically and
then has to be taken back.** Also: "This is typically used for READ authorization
when opening of a wavelet is not validated at the owning wave provider."

**[ours] Take:** the three-level separation (identity / address / membership);
`address_path`-style delegation as an explicit field rather than an implicit one;
the additive edge model with TTL for federation; `commenter` + `confidential` as the
two roles worth having at stage 6.

**Leave:** access edges as documents in waves. We have a relational server and a
schema; a permission model that must be OT-transformed, schema-validated,
federated and garbage-collected by the same machinery as message text is a category
error Wave walked into because `mutate_document` was the only tool it had. Also
leave the optimistic-authorisation failure mode. Optimistic UI applies to *edits*,
where rollback is local and nobody is harmed; it must not apply to *membership*,
where the client's guess was the whole security decision. Stage 6's rule: **an
authorisation failure must be a refusal, never a reversal.**

## 12. Service architecture, mapped onto stage 1

Google's layering, from `wavespec.rst` §Wave Service Architecture and
`google-wave-architecture.rst`:

```
federation gateway  ──push──▶  federation proxy
        ▲                              │
        └──── pull / submit ───────────┘

  wave service frontend  ──▶  wave server  ──▶  wave store
   (client-facing)          (OT, validate,   (persistent ops)
                             apply, broadcast)
```

The load-bearing sentences:

> The wave server performs concurrency control by ordering the submitted wavelet
> operations relative to each other using operational transformation. It also
> validates the operations before applying them to a local wavelet.

**Validate before apply**, in that order, in one place. And:

> **Read access to local participants is done from the cached copy without a round
> trip to the hosting wave provider.**

A single authoritative host per wavelet, cached replicas everywhere, reads that
never leave the process. "Amongst these wave providers, there is a designated wave
provider that has the definitive copy of that wavelet."

The Apache code layering (`model-code-walk.html`) is orthogonal and more useful to
us — the same decomposition we arrived at independently, in the same order:
`model.operation.*` (generic ops, then `model.operation.core` ops over
`model.wave.data.core`), `model.document.*` (`Document`, and `ObservableDocument`
which "extends Document to provide events"), `model.wave.*`
(`opbased` — "performs mutations by generating and applying operations"; plus
`model.wave.undo` — "utilities for reversing wavelet operations"), `model.id`,
`model.adt.*`, `model.schema.*`, `model.conversation`, `model.testing`.

Three of those are decisions to adopt verbatim:

- **`ObservableDocument`** — the document interface exposes events. That is our
  `Document` interface's job and stage 1's UI depends on it.
- **`model.adt` is the foundation for application models** — "abstract concurrent
  data types on wave documents, including lists, sets, maps and monotonic values…
  guaranteeing convergence when used correctly. **These data types are the foundation
  for all concurrent application models built on waves.**" That is exactly the claim
  ADR 0003 makes for `~/dev/collabtext`, reached from the other direction.
- **Schema validity must be preserved under transform** — "a change which is valid at
  a client remains valid at the server and all other clients, regardless of the
  concurrent operations against which the change is transformed." Stronger and more
  useful than "the server validates", and it is the property that makes server-side
  validation safe to rely on.

And two legacy notes are the most valuable lines in the whole wiki page — Google
marking its own mistakes:

> Legacy note: The operations in `model.operation.core` represent our ideal minimum
> set of operations. The `model.operation.wave` package contains some legacy
> operations and concepts. In particular, the concept of a "blip" (a conversational
> message) and the operations targeting it do not belong at this low level of
> abstraction.

**"The concept of a blip does not belong at this low level of abstraction"** — said
by the authors of the blip model, about their own blip model. Our `Conversation`
**[ours]** belongs above the `Document` interface for the same reason, and
`AGENTS.md`'s "the interfaces are the product" is this rule restated.

### The mapping onto our components

| Google | Ours | Stage | Note |
|---|---|---|---|
| wave store | SQLite: `events` + snapshots | 0 | ours also caches, theirs was canonical |
| wave server | `EventLog::apply` / replay | 1 | one writer, so no ordering layer needed at all |
| wave service frontend | `WaveTransport` **[ours]** | 1 (trivial local) | the boundary that must not leak |
| federation gateway / proxy | `FederationAdapter` **[ours]** | 7 | one component on our side, two on theirs |
| local vs remote wavelet | local vs `SubConversation` | 6 | same words, different axis — theirs is by provider, ours is by ACL |
| `model.document` + `model.adt` | `Document` **[ours]** | 0, swapped at 4 | the substitution is `collabtext` for both |
| `model.schema` | stage-0 schema validation | 0 | "compatible with transform" is the requirement |
| `model.conversation` | `Conversation` **[ours]** | 1 | above `Document`, never inside it |
| `model.wave.undo` | invertibility verdict per operation | 0 | §3 |

**Where the mapping fails, instructively.** Google's layering is drawn along
*synchronisation* concerns — who orders, who stores, who federates. Ours is drawn
along *substitutability* concerns — what can be replaced. Different cuts of one
system, with a concrete consequence: **Google has exactly one place where
operations are ordered and validated, the wave server.** A remote replica's gateway
submits to the host; a local client submits to the host; nobody applies anything
anywhere else. One writer per wavelet, and the architecture is built around that
single fact.

Stage 1 inherits it for free and should say so: there is exactly one writer, so
**no validation layer is needed at all** — client and server are the same process
and the client is trusted. The first validation layer arrives at stage 2, and it
must arrive at the `WaveTransport` boundary, in the server, on the way in, never
inside `Conversation`. If `Conversation` grows a `validate()` that the transport
calls, the boundary has already rotted.

The second failure is the cache. Google's wave server keeps a **cached copy of
every remote wavelet** and serves reads from it without a round trip. That is a
large, load-bearing piece of infrastructure whose entire purpose is to hide latency
from an operation stream that *requires* a round trip. Our stage 7 deliberately does
not require one (ADR 0003; `ROADMAP.md` stage 7's "XMPP messages used only as
invalidation notices"). **We therefore do not need the cache and should not build
one.** The clearest case in the corpus of Google paying for a decision we have
already declined to make.

## 13. Corrections to `wave-model.md`

All are corrections of emphasis or attribution, not of decisions — every decision
in `wave-model.md` survives.

| Where | Claim | Correction |
|---|---|---|
| §3 | "Ordering is the `sort` attribute on `<conversation>`" | `sort` orders peer *wavelets*; blip ordering is document position (§6) |
| §3 | `<peer>` is "Wave's 'consistency' mechanism" | Sourced to an HTML comment in an example; the spec specifies nothing (§6) |
| §3 | `deleted="true"` is a soft delete keeping replies anchored | Set only when the blip has non-inline replies; inline replies are destroyed by the same action (§5) |
| §4 | Wave anchored inline replies with offset + version | True only of *private* replies; same-wavelet inline replies were id-anchored to a `<reply>` marker and resolved by transform (§8) |
| §6 | HTML nests badly under concurrency | Narrower and stronger: Wave's own paragraph structure is flat void markers. There are no containers to interleave (§4) |
| §9 | Roles are `BOTH`/`EDIT`/`READ`/`DENY`, `DENY` wins | Not in any fetched source; the corpus specifies *boolean* access with `commenter` and `confidential` as undelivered plans (§11) |

None of these change a stage-0 decision. #4 strengthens one, #6 requires a citation
to be fixed, the rest are accuracy.

## 14. What we take, what we leave

**Take, and why each earns its place:**

| Take | From | Why |
|---|---|---|
| `namespace+local` document ids | §Document namespace | Type tag in the id, free to carry, stage-0 schema |
| Flat void markers with attributes, no containers | §`line` | The reason markup behaves under concurrency — already what a flat block list is |
| Whole-body replacement as one closed-form operation | §3 | Expressible, invertible, derivable from the operation alone |
| Deletes carry the deleted value | `deleteCharacters` | The precondition for invertibility without the log |
| Explicit annotation-boundary state in operations | §3 | Formatting as markers, not nesting — one level coarser for us: per-block attributes |
| `commit-notice` vs applied | §10 | Applied ≠ committed. Stage 5 has this hazard already |
| Rolling hash over the event log | §10 | Makes "give me events after version N" self-verifying, no round trip |
| Relays wrap, never rewrite | `signed_original_delta` | Any stage-7 signature scheme depends on this invariant |
| One authorisation path per submission; server-enforced membership | §10, §11 | Direct ancestor of "the server is responsible for membership" |
| `commenter` + `confidential` as the two roles | §Per-wavelet access control | The only two Google actually specified |
| Group membership ≠ write access (`ADD_ME`) | §11 | Membership must be explicit and its own object |
| Validate before apply, in one place | §Wave Service Architecture | Names where the stage-2 validation layer goes |
| Schema validity preserved under transform | `model-code-walk.html` | The requirement that makes server validation safe |
| Blip does not belong below the document layer | `model-code-walk.html` legacy note | Google's own correction; it is our `Conversation`-above-`Document` rule |

**Leave, and why:**

| Leave | Why |
|---|---|
| XML, a root element, self-closing tags | A document is a token stream; ours is a typed block list. Forest either way |
| Offsets in anchors, `anchorVersion` | A workaround for the wavelet boundary. Real again at stage 6 — build it there |
| Metadata in documents (contributors, timestamps, structure) | Forced by `mutate_document` being the only primitive. We have columns |
| `<contributor>` self-declaration | Unvalidatable, OT-order-dependent for duplicates, editable by anyone. Authorship is a column |
| Soft delete as the general policy | `deleted="true"` is a re-parenting anchor, not a tombstone. Our log retains everything |
| A user-data wavelet for read state | One integer of state, one extra nested object with its own host and federation exemption. A column, per ADR 0001 |
| `AppendBlip`, `DeleteBlip`, `MoveBlip`, `SetAcknowledged`, `SetThreadDwell`, … | Not protocol operations — client-side Java method names. Design ours from first principles |
| Role enum `BOTH`/`EDIT`/`READ`/`DENY` | Unsourced. Start from `commenter`/`confidential` |
| Access edges as documents in waves | A permission model that must be OT-transformed and schema-validated is a category error |
| Optimistic authorisation with client rollback | Unauthorised must be refused, not applied then reversed |
| Cached replicas of remote wavelets | Exists only to hide the round trip our design does not require |
| Gateway/proxy split | Two components because they have two jobs (push vs pull). We have one adapter |
| `SHA1_RSA` for signatures | 2009. Use whatever the Qt/KDE stack has |
| Speaking the original federation protocol | Already `ROADMAP.md` §Explicitly not planned. Its id grammar is worth reading in `waveidspec.rst`; its wire is not |

**And one thing to take from what Wave left unfinished.** `convspec.rst` §Roadmap
promised blip submission signalling, relevance signalling, modification timestamps
and cursors. Google shipped cursors as federated annotations and never shipped the
other three. Our `ReplaceBody` with an `expected_revision` (`ROADMAP.md` stage 2) is
the submission signal; our `last_seen_event_seq` is the relevance signal. **Both are
things Wave's architecture could not express cheaply, and both are one field in
ours.** That is the shape of the whole argument: where Wave's single
`mutate_document` primitive forced a subsystem, one column in our log replaces it.