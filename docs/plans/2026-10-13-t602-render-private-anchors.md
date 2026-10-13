# T-602: render private child anchors in the parent

**Status:** complete · **Task:** T-602 · **Governing:** ADR 0018,
protocol §4.1.1 and §9, and [T-600](2026-10-13-t600-private-object-lifecycle.md).

## Scope

Derive parent links only from child conversations in the current actor's
authorized membership set. Attach each link to its parent block, retain links
for authorized children when the anchor block is tombstoned, and let the user
open the child from the parent view. Parent-only readers receive no link or
child id. Keep links out of the parent event log and treat them as a visibility
projection, not snapshot content.

## Evidence

Use the real `StoreConversationSource` and `MainWindow`: an actor authorized for
both objects sees a link on the anchored block and opens the child from it; a
parent-only reader sees neither a link nor the child id/title/content in their
view. Also verify a cached parent snapshot is re-decorated from current
membership, and block tombstoning does not erase the child link.

Evidence: `tst_store_source::childLinksAreDerivedFromCurrentMembershipNotParentSnapshots`
proves a parent snapshot is re-decorated from current authorized membership,
parent-only readers receive no child id, and the link survives anchor
tombstoning. `tst_optimistic::privateChildLinksRequireBothMembershipsAndOpenTheChild`
uses real socket clients and windows to prove Alice can follow the link while
Carol receives no child membership, link or content. The existing offline
optimism test now waits for the target conversation's accepted prefix before
sending, removing an order-dependent race. Full dev CTest passed 17/17, release
configure/build passed, and `git diff --check` passed.
