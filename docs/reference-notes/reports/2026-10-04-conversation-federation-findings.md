# Report — findings from the `convspec.rst` / `wavespec.rst` digest

**Date:** 2026-10-04 · **Author:** research pass for T-007 · **Digest written:**
`docs/reference-notes/conversation-and-federation.md` (1092 lines, 61 KB)

This is the report *about* that digest. The digest itself is the deliverable;
this file records what an implementer most needs to know that was not already in
`wave-model.md`.

---

## 0. The most consequential discovery

**`reference/wave-specs/wavespec.html` contains Appendix B — the
`federation.protodevel` protocol-buffer definitions.** `wavespec.rst` only
`include::`s them, so the `.rst` we fetched has **no wire format at all**. The
HTML render does.

Anyone designing a stage-7 protocol should read Appendix B. Our fetch script
takes the `.rst` for readability, which is why this was missed; the HTML is
already fetched alongside it.

## 1. Corrections to `wave-model.md`

Four, and they matter. `wave-model.md` has been amended in place with a
corrections register; this report is the evidence.

### 1.1 `sort` does not order blips

`wave-model.md` §3 said `sort` determines blip order. **It does not.** `sort`
orders **peer wavelets** — sub-conversation manifests — lexicographically. Blip
ordering is *document position*, i.e. it falls out of the document sequence the
way everything else in Wave does.

### 1.2 The `BOTH`/`EDIT`/`READ`/`DENY` enum is not in any fetched source

`wave-model.md` §8 cited `access-control.rst` for it. **`access-control.rst`
never mentions it.** `faq.html` says wavelet access is *boolean*;
`access-control.rst` says "Different levels of access to a wavelet is still to be
defined" and names only `commenter` and `confidential` as undelivered plans.

This was my error — an unverified citation presented as sourced. §8 now carries
an `[unverified]` marker.

### 1.3 §4 had the anchoring story backwards

`wave-model.md` §4 said Wave anchored inline replies by integer offset plus
version. **Wrong, or at least wrong for the case that matters.** For *same-wavelet*
inline replies, Wave anchored by **id** to a `<reply id=…/>` marker element
inserted in the blip body, resolved by ordinary transform, with **zero round
trips**.

The offset-plus-version tuple is **only** for *cross-wavelet private replies*,
where separate operation streams make it unavoidable.

So our "anchors are block ids, not character offsets" rule is **closer to what
Wave actually shipped** than the thing we rejected. The offset pathology is real;
it just lives in private replies, which for us is stage 6, not stage 1.

### 1.4 Invertibility has a specific mechanism

`wave-model.md` §7 implied document operations are invertible as a general
property. The mechanism is specific: **`deleteCharacters` carries the deleted
characters and validates them against the input.** That is what makes the strong
invertibility claim hold — the inverse is derivable from the operation alone,
with no access to state A or B.

Our `ReplaceBody` is invertible only because the log retains the prior body, and
**that does not survive transport**. Worth knowing when we design the wire format.

## 2. The guessed operation names are all wrong

`AppendBlip`, `DeleteBlip`, `MoveBlip`, `SetBlipDeleted`, `SetAcknowledged`,
`SetConversationProperties`, `AddThread`, `SetThreadDwell`,
`BlipSubmissionChange`: **zero hits across the entire corpus.** They are
Google-internal *Java model method* names, not protocol operations. `MoveBlip`
has no counterpart of any kind.

**`ProtocolWaveletOperation` has exactly four fields:** `add_participant`,
`remove_participant`, `mutate_document`, `no_op`. One of them touches content.
Everything conversation-shaped is `mutate_document` on the manifest or a user-data
document.

**The protocol has no idea what a blip is.** The entire conversation model is a
convention layered on a document-mutation primitive — which is precisely the
temptation we are trying to avoid by designing our operation set with the
conversation in mind from the start.

## 3. Read state was a whole wavelet, and that is a strong argument for us

There is no `SetAcknowledged` operation **because read state is a document.** One
integer of user state cost a second wavelet with its own participant list, its
own host, its own provider, and a federation exemption the host must remember to
apply.

This is a far stronger argument for our ADR 0001 (collapse the wavelet split, put
read state in a column) than the one currently written down. Worth strengthening
that ADR with this citation.

## 4. Structural findings

- **A Wave document is a forest, not a tree.** "There is no root element… it can
  have multiple elements and characters at the top level." That is why a blip
  document is three sibling elements with no wrapper — and it is the same
  structural fact as our "never one tree" rule.
- **Wave's paragraph structure is flat.** `<line>` is a **void marker element
  that precedes its text**, with heading/list/indent as attributes. There are no
  containers to interleave under concurrency. The "structured HTML nests badly"
  explanation is right but *narrower* than usually stated — the real cause is
  that Wave deliberately had no nesting.
- **Deletes carry the deleted text** (§1.4).
- **Whole-body replacement is one closed-form operation**: `deleteCharacters(all)`
  then `elementStart`/`characters`/`elementEnd`. Its inverse is the same shape
  with the strings swapped. There is no "replace body" concept at the algebra
  level.
- **Deleting a message converts its blip document into a data document.** It is
  emptied, not removed; it stays addressable by anyone holding the id and stays
  schema-validated. **No `delete_document` operation exists**, so garbage
  collection was never specifiable.
- **`deleted="true"` is set *only* if the blip has non-inline replies.** It is a
  re-parenting anchor, not a tombstone — and inline replies are destroyed by the
  same action.
- **Reply creation is a two-document mutation the spec never says is atomic.**
  `<reply id=t/>` into the blip body, then `<thread inline=t>` into the manifest.
  They transform independently, and both halves are schema-valid when orphaned.
  **Our atomicity unit must be the event, not the operation** — a design input for
  T-001.
- **There is no author field.** `<contributor>` is self-declared document content;
  duplicates resolve first-wins by OT-determined document order; "trivial
  contributors may omit themselves". Wave's own words: *"the document is not the
  record of authorship; the log is."* We get this right by construction.

## 5. The one sentence that explains everything

The design principle behind all of §4 (convspec §Documents):

> "metadata is embedded in documents where it can be manipulated by operations."

Metadata is in the document **because `mutate_document` was the only mutation
primitive**. Every bad consequence above follows from that constraint. **We do
not have the constraint**, so we should not accept its consequences.

And Google said so themselves (wavespec.rst):

> "the concept of a 'blip'… does not belong at this low level of abstraction."

Our `Conversation` belongs above `Document` for exactly the same reason.

## 6. Steals worth taking

- **`commit-notice` vs `applied-delta`.** Applied and committed are different
  states, and a receiver conflating them serves reads from data a crash can
  erase. Stage 5 has the identical hazard; this is a two-line fix taken free.
- **Relays wrap, never rewrite.** `ProtocolAppliedWaveletDelta` carries
  `signed_original_delta` untouched plus `hashed_version_applied_at` recording
  where the transform landed. That is what makes third-party signature
  verification possible at all. Any stage-7 signing scheme depends on it.
- **Authorisation is per-delta, not per-operation.** `ProtocolWaveletDelta.author`
  — "Must be an explicit wavelet participant" — plus `address_path` for
  delegation. Direct ancestor of "the server is responsible for membership".
- **Self-verifying history.** 21-byte rolling hash
  `SHA256(H(n-1) + delta)[0..20]`, with both endpoint hashes quoted on every
  history request. A bare cursor cannot detect that two ends disagree about the
  past. Nearly free at stage 0; expensive later. **This is an input to T-001.**
- **Gap detection by consecutive version numbers.**

## 7. Optimistic-UI caveat we should adopt deliberately

Wave accepted that unauthorised operations apply optimistically and must then be
reversed — *"the client has typically already optimistically applied the
operation… will either need to reverse those operations or indicate an error."*

Fine for edits. **Unacceptable for membership.** Stage 6's rule should be:
authorisation failure is a **refusal, never a reversal** — because a reversal
means the content was already disclosed.

## 8. Do not build this

**Wave's cached-replica infrastructure exists only to hide a round trip our design
does not require.** Google cut their layering along synchronisation concerns; we
cut ours along substitutability. The difference is the whole argument for our
component architecture.