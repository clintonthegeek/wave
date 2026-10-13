# T-603: prove private participant-set divergence

**Status:** complete · **Task:** T-603 · **Governing:** ADR 0018,
protocol §4.1.1, §9 and stage-6 gate in the [stages 5–8 plan](2026-10-10-stages5-8-sequencing.md#stage-6-private-sub-conversations-as-separate-objects).

## Scope

Use a shared parent with Alice and Carol, and an anchored child with Alice and
Bob. Alice and Bob may read the child; Bob may not read the parent; Carol may
read the parent but must not learn the child exists. Verify the directionality
at both the server wire boundary and the real window's parent playback view.

## Evidence

- Raw WebSocket capture: Carol's initial membership, parent history/subscription,
  and token-authenticated reconnect contain only parent data. Guessed child
  history, subscription and draft routes receive the same constant refusal.
- Real windows: Alice and Bob can read the child; Bob cannot read the parent;
  Carol's head and historical parent cuts render no child id, link or content.
- The host never sends child identifiers or private body/title bytes to Carol,
  including after reconnect. Playback itself is a local source read through
  the existing T-117 seam; verify the rendered cuts and the source-only path.

Search is not implemented in the current protocol or consumer; its ACL gate
belongs with the later search capability (T-802), not this task. No search
endpoint or compatibility behavior is introduced here.

Run focused socket and window integration tests, full offscreen dev CTest,
release configure/build, and `git diff --check`. Update queue, state, onboarding
and archive only after those gates pass; commit as `T-603: ...`.

Evidence: `TestSocket::privateMembershipStaysScopedAcrossReconnectAndParentHistory`
captures Carol's initial and token-reconnected sessions, parent history and
subscription, and verifies there are no child id/title/body bytes. Her guessed
child routes receive constant refusals. Bob's authenticated membership includes
the child but excludes its parent; a raw parent-history probe is refused without
parent title or content. `tst_optimistic::privateChildLinksRequireBothMembershipsAndOpenTheChild`
proves Alice and Bob read the child, Bob cannot render the parent, and Carol's
head and historical parent cuts show neither child link nor private body. Full
dev CTest passed 17/17, release configure/build passed, and `git diff --check`
passed. Search remains deferred to T-802 because no search capability exists.
