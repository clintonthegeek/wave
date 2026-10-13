# ADR 0018: Private sub-conversations are independent ACL scopes

**Status:** Accepted · **Date:** 2026-10-13 · **Task:** T-600
**Amends:** stage-6 anchor semantics in protocol §4.1.1 and the stage-6 contract
in `docs/plans/2026-10-10-stages5-8-sequencing.md`.

## Context

ADR 0001 deliberately deferred Wave's wavelet split until there was a concrete
need for a restricted participant set. The protocol already reserves the
optional `conversation.create.anchor` payload, but it says too little about
atomic invitations, who learns that a child exists, the relation between parent
and child access, or what happens when the anchor or a participant is removed.
Those omissions make it possible to implement a visually hidden block while
still leaking the child's id, history or live drafts over the wire.

## Decision

- A sub-conversation is an independent conversation id, participant set,
  canonical event log, sequence/hash chain, read state, snapshot and outgoing
  queue. The parent has no child-id event or child-content projection.
- A sub-conversation is one level deep and is hosted by the same authority as
  its parent. Its anchor names a root conversation, an existing live block id,
  and an optional identity position inside that block. A parent that is itself
  a sub-conversation cannot receive another child at this stage.
- Creation requires the actor to be an `owner` or `participant` in the parent
  and the anchor block to be live there. A `reader` cannot create a child.
  The creator becomes an owner of the child. Invitees may be outside the parent
  participant set. The create operation followed by its initial
  `conversation.add_participant` operations is one all-or-nothing batch in the
  child log; no partially invited child is visible.
- Parent and child membership are independent. Parent access never grants child
  access, and child access never grants parent access. A child member who is not
  a parent member may read the child's anchor metadata but cannot fetch, search,
  replay, subscribe to, or receive drafts from the parent. A parent-only member
  does not learn that the child exists.
- Only a current child member receives the child id in `membership`, its create
  event and metadata, history, live events, drafts, search results, unread state
  or playback. A guessed id for an unknown child and one for a child the actor
  cannot read receive the same constant `refused` response. Authorization is
  checked before history hashes, blocks, titles or participant details are
  disclosed.
- The child anchor is stored only in the child's `conversation.create` event.
  A parent view may render the child link only for an actor currently authorized
  for both conversations. This is a presentation over two independently
  authorized objects; it does not create a parent event or grant either ACL.
- `conversation.create` remains terminal and non-invertible. The child is not
  deleted when its creator leaves or its anchor block is tombstoned. The current
  operation set has no conversation-delete operation, so neither parent nor
  child can be deleted in this stage. Existing owner invariants and participant
  add/remove inversions apply independently to the child.
- The anchor block must be live at creation. A later move carries the anchor
  with the block. If its position identity disappears, ADR 0009 rehomes the
  anchor to the whole block without changing the child or its log. If the block
  is later tombstoned, it and the child link remain visible as a tombstone.
- Revocation ends future server disclosure on every route. On reconnect the
  latest membership set is applied before history, subscription, draft or queue
  work; a removed child is hidden from the active list and no new bytes are
  sent. Bytes already downloaded cannot be recalled or erased from a device.
  An offline cache may therefore display content previously authorized on that
  device until it learns of revocation; this is not an authorization grant.
- No new operation type or alpha-data migration is required. There is no
  installed userbase to preserve; consumers adopt this reserved field and its
  enforcement together. Existing canonical bytes and accepted event identities
  remain immutable.

## Consequences

- T-601 implements the child object, atomic invite batch and server ACL.
- T-602 renders the anchor only when both independent ACLs authorize the actor.
- T-603 proves participant-set divergence through reconnect and playback, using
  actual wire captures to prove a parent-only actor receives no child id or
  content.
- Search, unread, local snapshots and drafts must all use the same per-object
  visibility boundary. A client-side hidden flag does not satisfy this ADR.

## Alternatives rejected

- **Put private content in a hidden parent block.** The host would deliver it to
  parent-only readers, violating the server-side authorization rule.
- **Write a child id or placeholder event into the parent log.** That proves
  the child's existence to actors who are not members.
- **Infer access from the anchor.** The reference identifies a location; it is
  not an ACL grant in either direction.
- **Delete the child when its anchor or creator disappears.** The current
  operation set cannot invert or replay that implicit cascade, and it would
  destroy independently shared history.
- **Claim revocation erases offline data.** A host cannot recall bytes already
  delivered to an authorized device.
- **Allow nested private objects immediately.** Recursion multiplies parent
  visibility, lifecycle and anchor checks without a stage-6 use case; a later
  ADR can add it if a concrete experience requires it.
