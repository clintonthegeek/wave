# T-1006 — Create a private reply from the conversation window

**Status:** Complete · **Date:** 2026-10-14
**Governing:** [ADR 0018](../adr/0018-private-subconversations-are-independent-acl-scopes.md),
protocol §4.1.1, provider federation spec §3/§6, and T-601–T-603.

## Objective

Let an owner or participant create a one-level private child from a live root
block, select the child audience explicitly, and invite them atomically. The
child belongs to the parent home even if the user is connected through a
replica. A parent-only member must receive no child id, title, count, link or
content. A child-only member must not receive parent content.

## Existing behavior and capability gap

- The source already derives parent links only when the actor has current
  membership in both objects (`StoreConversationSource`); the body follows an
  authorized link through `MainWindow`.
- `ConversationWriter::createConversation` creates only a root. It cannot
  assemble `CreateConversation(anchor=...)` followed by invite operations as a
  single child batch. Add a neutral writer method for this existing operation
  sequence; do not add a wire operation.
- A child id is home-domain-qualified by the parent id. A local direct home
  connection can submit the batch, but a provider replica currently refuses
  it because the child is not yet in its replication inventory. The provider
  service also refuses batches when the actor is not already a child member.
  The exact path must be specified before changing these authorization checks.
- The bounded forwarding path should recognize only a new anchored child whose
  parent is a currently entitled root conversation at that same home. The home
  rechecks exact actor membership/role, anchor liveness, child nonexistence,
  invitee trust and all-or-nothing batch validation. No replica accepts or
  sequences the child log.
- The task changes provider-to-provider admission semantics while retaining
  protocol operation bytes. Record this narrow exception in provider spec 0004
  and a new ADR before implementation; leave all other ACL rules unchanged.

## Implementation path

1. Write the ADR and amend spec 0004 §3/§6: an authenticated replica may forward
   an anchored create to the parent home only when it is entitled to replicate
   that parent; the home authorizes the actor against the parent and commits
   the child create plus initial adds atomically. Duplicate/unknown/ineligible
   child routes receive the existing constant refusal. Do not expose a new
   endpoint, event or XMPP payload.
2. Implement `ConversationWriter::createSubConversation(home, parent, anchor,
   title, invitees)` that generates the child id at the parent's home and sends
   one batch containing create then ordered `AddParticipant`s. Keep host,
   Qt widgets and provider-routing details out of the model value types.
3. In `ProviderReplicaSync` and `SocketServer`, allow only the anchored-create
   shape to route via the parent entitlement. In `ProviderServiceServer`, allow
   the new child submission through only when the actor is a current parent
   member, parent and child homes agree, child does not exist, and every
   remaining operation is an allowed initial add. Let ordinary home admission
   validate and append; preserve durable batch receipt behavior.
4. Add an explicit private-reply control to live root blocks. The native dialog
   names the anchor, states the creator is always included and lists the exact
   selected invitees; checking a parent member does not imply other parent
   members join. Restrict child nesting and keep deleted blocks/read-only
   history unavailable. Submit through the writer and show pending/refused
   status without adding a parent placeholder.
5. Extend provider and socket tests for home/direct and replica-routed child
   creation, atomic invite refusal, nonmember/reader refusal, duplicate child,
   and constant refusal. Extend the real-window test so Alice invites Bob from
   a selected root block; Carol sees no child identifier or affordance, Bob
   gets the child but not parent content, and removal/reconnect/replay keep the
   current scopes.
6. Verify the create dialog through a real-window test, replica forwarding through
   the two-provider test, revocation and reconnect visibility, and the full socket-
   enabled suite. Update the queue, state and archive after the gate passes.

## Completion evidence

- `tst_optimistic::privateChildLinksRequireBothMembershipsAndOpenTheChild` creates
  Alice's child through the visible block action, enters Bob as an outside-parent
  invitee, follows the authorized link, checks Carol receives no child id/link,
  proves Bob cannot open parent content, prevents nesting and refuses removal of
  the last owner. Removing Bob drops the child from his current source and it
  remains absent after reconnect.
- `tst_provider_federation` submits the anchored create through Bob's beta socket.
  Alpha accepts the atomic create/invite at the home, beta replicates it, a
  parent-only owner remains excluded, the child-only invitee remains excluded
  from the parent, and an untrusted third provider receives no child history.
- The removal test exposed stale cached membership after revocation. `LogCache`
  now retains the latest authoritative membership set separately from watched
  ids, and `StoreConversationSource` applies it before returning conversation
  views or deriving child links. Membership changes refresh the open window.
- Dev and release builds pass. Full socket-enabled CTest passes 25/25.

## Contract boundary and escalation

No new conversation operation or parent-side placeholder is allowed. Stop if
implementation requires accepting a child before the parent home validates its
actor/anchor, returning a child id on refusal, creating across homes, nested
children or changing private-child membership policy. Those changes need a new
user-approved ADR.
