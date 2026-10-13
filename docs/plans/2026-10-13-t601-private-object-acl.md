# T-601: private object and server ACL

**Status:** complete · **Task:** T-601 · **Governing:** ADR 0018,
protocol §4.1.1 and §7, and the [T-600 contract](2026-10-13-t600-private-object-lifecycle.md).

## Scope

Use the existing conversation id, event log and participant projection for the
child object. Enforce anchored creation at host admission: require current
parent writer membership, same host, root parent, a live anchor block and a
resolvable optional position. Keep create and initial invitations in the
existing atomic batch. All existing per-conversation read, subscribe, draft,
membership and delivery checks must protect the child without consulting the
parent ACL.

## Evidence

The socket test must create an anchored child with an initial invite, then
capture a parent-only client's actual membership, guessed history request,
subscribe, draft and submission traffic. It must receive no child id or child
payload and only the constant refusal where the protocol answers. Also prove an
invalid initial invite aborts child creation and that child-only membership
does not grant parent reads.

Evidence: the raw-socket test verifies membership and ID-free refusal bytes on
history, subscribe, draft and submit routes; it also proves atomic invitation
failure and independent parent/child membership. `tst_socket` passed 26/26,
full offscreen dev CTest passed 17/17, release configure/build passed, and
`git diff --check` passed.
