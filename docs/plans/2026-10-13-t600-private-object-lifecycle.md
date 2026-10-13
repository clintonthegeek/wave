# T-600: private-object lifecycle and visibility

**Status:** complete · **Task:** T-600 · **Governing:** ADR 0018, protocol
§§3, 4.1.1, 6, 7, 9, ADRs 0001 and 0009, and the [stage 5–8 sequencing plan](2026-10-10-stages5-8-sequencing.md#stage-6-private-sub-conversations-as-separate-objects).

## Scope

Turn the reserved `conversation.create.anchor` field into a complete contract
for T-601 through T-603. Do not add an operation type or a parent-side child
marker. Make the security property observable at the wire boundary, including
membership, history, subscriptions, submissions, drafts, reconnect and
playback.

## Decisions to bind

- One-level child object; same host as its root parent.
- Parent writer membership and a live parent block are required to create;
  invitees need not be parent participants.
- The creator owns the child. Creation and initial invites use one atomic batch.
- The child is visible only to child members. Parent access and child access do
  not imply one another. A link is rendered only for a user authorized to read
  both objects.
- No conversation-delete operation exists. A removed anchor location rehomes
  to its block under ADR 0009; a tombstoned parent block and its child reference
  persist. Revocation ends future disclosure but cannot recall cached bytes.
- The existing `conversation.create` terminal/invertibility verdict stands;
  add/remove participant inversions apply independently to each object.
- No alpha migration or old-install compatibility path is required because
  there is no installed userbase.

## Wire fixture contract

The protocol adds an executable payload round-trip in `tst_wire` and a normative
interaction vector in
[`../specs/fixtures/0001-stage6-private-subconversation.json`](../specs/fixtures/0001-stage6-private-subconversation.json).
The vector uses Alice as a member of parent and child, Bob as child-only, and
Carol as parent-only. It pins:

1. The anchored `conversation.create` payload and same-batch invite shape.
2. Membership frames: Alice and Bob receive the child id; Carol receives only
   the parent id.
3. Carol's guessed child request and Bob's parent request both receive the
   constant `{"type":"refused"}` with no conversation id or history detail.
4. No child event, draft, search result, unread entry, playback event or
   parent-log marker reaches Carol. Bob can read child history but not the
   parent.
5. After removal from the child, Bob's refreshed membership omits it and future
   history/draft delivery stops; previously delivered bytes remain on device.

## Evidence gate

- Accepted ADR and binding protocol text specify creation, anchor resolution,
  batch atomicity, lifecycle, visibility, read/cache behavior, drafts, playback,
  search, unread and invertibility.
- The canonical payload fixture round-trips with the existing wire codec.
- T-601 through T-603 have measurable, non-overlapping implementation gates.
- `tst_wire anAnchoredCreatePayloadSurvivesWireByteForByte` passes and the
  normative JSON interaction vector parses.
- Full offscreen dev CTest passed 17/17 with loopback enabled; release preset
  configure/build and `git diff --check` passed.
