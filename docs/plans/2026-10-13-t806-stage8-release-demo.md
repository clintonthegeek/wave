# T-806 — Coordinated Stage-8 protocol-3 release and demo

## Finding

All five feature-specific gates pass, but the default client and server still
negotiate protocol 2. The Stage-8 behavior is therefore unavailable to normal
consumers, and ROADMAP's shared-document gate has no task-list entry. T-806
closes both gaps under the coordinated release boundary already accepted by
[ADR 0020](../adr/0020-stage8-typed-extension-boundaries.md) and
[spec 0005 §2.3](../specs/0005-stage8-typed-extensions.md#23-versioning-and-reader-boundary).

## Implementation route

1. Update the client offer and server selection to protocol 3 only. Keep the
   server's unsupported-version response before welcome/membership so a
   protocol-2-only peer learns no conversation data.
2. Require `X-Wave-Protocol: 3` on the provider mTLS service, rejecting missing
   or old markers before route data is processed. Bind this change in
   [ADR 0026](../adr/0026-provider-service-requires-protocol-3.md).
3. Make production Stage-8 feature paths available to negotiated protocol-3
   clients and version-3 provider requests. Remove feature-only test-mode
   blockers and exercise robots/attachments without enabling them.
4. Extend the live attachment consumer test into a named shared-demo gate. In
   one protocol-3 conversation it composes upload/download/replay, current and
   history search, a revision-checked checklist update, scoped robot
   contribution, semantic navigation and private-child authorization. Keep
   restart verification in the existing durable attachment replay test, which
   closes and reopens the canonical store and blob store.
5. Update protocol-version expectations and run the full dev and release gates.

## Demo scenario

Alice and Bob share one conversation. Alice adds a typed attachment and a
checklist; Bob verifies the exact bytes, checks an item, searches a historical
phrase, and uses each semantic navigation control. A scoped robot contributes
under its credential actor. Alice creates an anchored private child for Bob;
Carol remains a parent-only participant and receives no child identity,
search result, bytes or event metadata. Restart reconstructs the accepted shared
document and authorized feature reads. A version-2-only probe receives the
unsupported-version response without membership or content.

## Done when

- The default client/server path negotiates protocol 3; a version-2-only peer
  receives no welcome or membership.
- Stage-8 robot authentication works without the test-mode override.
- The shared demo is executable and its parent-only search assertion passes;
  the durable replay test confirms the same attachment contract after restart.
- The full dev CTest suite and release build pass; state/archive and task
  evidence are current, and the task commit is pushed.

## Result

The live workflow is `AttachmentTests::protocolThreeStageEightSharedConsumerWorkflow`
in `tst_attachments`. It verifies both clients negotiate the shipped protocol
through their authenticated sockets and composes the Stage-8 feature paths in
one conversation. `eventReplayRetainsBytesAcrossRestartAndDeletion` closes and
reopens both canonical stores and verifies the same attachment reference and
bytes remain available. The full dev suite passes 25/25 and the release build
passes.
