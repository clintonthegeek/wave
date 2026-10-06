# ADR 0009 — A within-block anchor is an identity; losing it rehomes the reply onto the block

**Status:** accepted · **Date:** 2026-10-06 · **Decides:** T-301 · **Affects:**
stage 4, T-305, T-401, T-406 · **Binds:** §5.2 of
[`../specs/0001-wave-0.1-protocol.md`](../specs/0001-wave-0.1-protocol.md)

ADR 0005 left this choice open on purpose, so it would not be made under
stage-4 pressure. This record makes it. It does not choose an engine, and it
does not reopen CRDT-not-OT.

## Context

ADR 0005 measured four engines and found the same gap: a position token built
for a caret sticks to the nearest surviving character, and none of them can both
honour affinity and fail loudly when the address is gone. Those probes are still
the evidence. What they do not describe is the address Wave's own client used
for a same-wavelet inline reply.

That address is a void `<reply id="…"/>` element in the blip body
(`WaveletBasedConversationBlip`, Apache Wave). The manifest holds the thread.
The element is only the place. `locateReplyThreads()` walks the document on
every call and returns the element's current location, so inserting text before
it moves the reply by the same operations that move the characters
(`ConversationTestBase.testInlineReplyPointUpdatesWithDocContent`). There is no
stored offset, no affinity bit, and no re-anchor round trip.

Deleting the element does not delete the thread. The model reports
`INVALID_INLINE_LOCATION` (`-1`), and `ReplyManager.onAnchorRemoved` detaches
the thread view from the inline slot and attaches it to the blip's default
anchor. Backspace and forward-delete beside the element are swallowed; a range
delete can remove it. The client stores no "reply detached" event and shows no
badge. The visible fact is that the thread now sits on the blip.

Two other Wave mechanisms are different things, and this decision does not
inherit them.

- Private replies in that client are a wavelet id plus a blip id (`AnchorData`).
  The schema still allows `anchorOffset` and `anchorVersion`. `setAnchor` does
  not write them, and the specified server transform is not in the tree. An
  offset hint beside a block id is the value that goes stale.
- Annotations are offset ranges. They shrink when the text under them is
  deleted. They were not reply addresses.

Our protocol already has the structural half. One reply thread per block, the
id derived from the block id, and the thread survives deletion of that block
(§1.1, §4.4, §4.5.1). A null position means the whole block. §5.2 already
forbids reporting failure as an offset, which is what `-1` was.

## Decision

**A within-block position names an anchor node: a typed void identity inside
the block body.** The thread stays in the conversation structure. The node is
content the engine moves. It is not a nested reply, not an integer offset, and
not an offset stored beside the block id.

**Resolution has four answers, and they are not interchangeable.**

| Answer | When | What the reader does |
|---|---|---|
| `ResolvedOffset` | The named node is in the block, or the position is null | Draw at that offset. A null position is offset 0 and means the whole block on purpose. A shift that keeps the same identity is still resolved. |
| `Detached` | The block is present, this adapter understands the token, and the node is gone | Draw the thread on the block, in the same place a null position draws it. Keep the thread. Keep the stored token. Do not rewrite it to null. |
| `Stale` | This adapter cannot interpret the token | Report it. Keep the bytes. Do not draw it as a successful whole-block anchor. |
| `Gone` | The block is not in this document | The block is absent. A tombstone that still holds its body is not this answer. |

`AnchorStatus::Resolved` names the success class. An adapter reports a located
anchor as `ResolvedOffset`, never as that enumerator, so a success always
carries its offset and a failure never does.

**No new operation.** Creating the reply stays one event. Wave's two writes —
the element, then the manifest thread — can each exist without the other, and
we do not copy that. Removing the node is a content change under the body
operation that already owns the block. The manifest thread is not edited to
record the loss.

**One thread per block stays.** The node places that thread inside the
paragraph. Several reply points on one paragraph remain several blocks
(§4.5.1). This ADR does not authorise a second thread on one block.

**The editor must not offer the node to a caret.** Backspace and delete beside
it do not remove it. A range delete that covers it may, and that delete is the
transition to `Detached`.

**Affinity stays a required argument of `anchorAt`.** It is how the caret that
creates the node chooses a side. The node, once created, moves because it is an
identity in the text, not because a bias field is consulted again. An engine
that ignores affinity while placing the node still fails the rule in ADR 0004.

**Until stage 4, `WholeDocumentDocument` has no node to lose.** A null position
on a block it holds is `ResolvedOffset{0}`. Any nonempty token is `Stale`. A
missing block is `Gone`. It must not return `Detached`: reporting detachment
for a token it cannot read would rehome an address onto the block, which is
the silent relocation §5.2 forbids.

## Consequences

Stage 4's engine has to host an identity the adapter can find again, or expose
a position token from which the adapter can tell "the same item moved" from
"the nearest survivor." A neighbour offset returned as `ResolvedOffset` is a
violation of this ADR, not a successful resolve. T-305 probes that, against a
pinned revision: delete the anchored item and expect `Detached`; insert before
it and expect `ResolvedOffset` on the same identity. An engine that can only
snap to a neighbour cannot implement this policy. That probe replaces "does
`PosQueryResult::update` fire," which also fires when someone types in front
of a reply.

`Detached` and a null position look the same on screen. They are not the same
fact. Null was chosen. Detached is a precise address that has been lost. The
log keeps the token so playback of an earlier sequence can still find the node.

The formatting layer is still ours (ADR 0005). An anchor node is one typed
node. Style ranges are not anchors, and they may shrink. Mixing the two is how
a reply would start behaving like a caret.

`WholeDocumentDocument` does not grow a fake node to make `Detached` observable
in stage 3. The arm exists so stage 4 has a legal answer. A test that the
whole-block adapter never uses it is the stage-3 check.

## Alternatives rejected

- **Surface every engine update as a relocation.** That marks a reply detached
  when text is inserted before it. Wave moved the reply and kept it inline.
  Only the loss of the identity changes how the thread is drawn.
- **Persist an offset hint beside the block id** (T-301's option 2, and the
  private-reply attributes Wave's schema allowed and its client did not write).
  The hint is stale as soon as the paragraph is edited, and the transform that
  would refresh it is the round trip this project already refused.
- **Rewrite a detached position to null.** The event log would no longer say
  where the reply was attached. Playback and a later undo both need the token.
- **Delete the thread when the node is deleted.** The Apache client's
  `deleteBlip` does destroy replies, and our tombstone rule does the opposite
  for the block itself (§4.5.1). Losing a point inside a paragraph is not
  deleting the paragraph. The thread stays.
- **Report the loss as `-1` or as offset 0.** That is the sentinel §5.2 exists
  to forbid. `Detached` is the typed form of Wave's invalid location.
- **Put the thread inside the paragraph as markup.** The node is a void
  identity. The reply's blocks stay in the manifest. Structure and content
  stay separate.
- **A second thread per block, addressed by the node.** Not required to place
  the one thread we already derive, and it would change `thread_id`. A later
  ADR can propose it. This one does not.
