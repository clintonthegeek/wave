# ADR 0024 — Robots authenticate through scoped service credentials

**Status:** accepted · **Date:** 2026-10-13 · **Task:** T-803
**Amends:** [ADR 0020](0020-stage8-typed-extension-boundaries.md) and
[spec 0005 §5](../specs/0005-stage8-typed-extensions.md#5-t-803--robots)

## Context

The event envelope already authenticates an actor through a server session, and
the operation validator already enforces membership and role. A robot must use
those same paths while proving a service identity and carrying narrower
conversation and operation scopes. Reusing human passwords, accepting an actor
field on each submission, or adding a robot owner shortcut would bypass one of
those guarantees.

## Decision

- A provider provisions a credential id and a random 256-bit secret for a
  canonical robot actor. The secret is returned only at issue/rotation and only
  its SHA-256 digest is stored in `server.db`.
- Robots begin a connection with a distinct `robot_hello` frame. The host
  resolves actor identity from the credential, returns the ordinary welcome
  with an empty bearer token, and announces only that actor's current readable
  conversations. Reconnects authenticate the secret again.
- Each credential has non-empty conversation and operation allowlists. Before
  forwarding or applying each batch, the host rechecks that the credential is
  active, the conversation is in scope, every operation is in scope, and the
  robot's current conversation role permits it. These checks are conjunctive.
- Rotation replaces the secret digest without changing actor or scope;
  revocation disables the credential immediately, including on existing
  sockets. Credential administration is local authentication policy and adds
  no conversation event.
- `WebSocketTransport` exposes the same `WaveTransport` API for robot clients.
  Actor identity and scope stay on the authenticated host side; the client
  cannot submit an actor override.
- Production `robot_hello` is gated on protocol 3. The existing Stage-8 test
  mode may exercise it before the coordinated Stage-8 release.

## Consequences

- `UserStore` becomes the owner of robot credential, scope and security-audit
  rows in `server.db`, with a versioned schema migration.
- The socket peer retains only the credential id and actor, never the secret.
  Every submission resolves current credential status and scope from the store.
- Human login, bearer-token renewal, provider mTLS, event encoding and the
  operation registry remain separate paths. A robot's admitted actions are
  ordinary canonical events attributed to its credential's actor.
- Tests must cover a stale live socket after revocation as well as a fresh
  connection, and must inspect canonical events to prove that no credential
  material entered the log.

## Alternatives rejected

- **Use a human password as the robot secret.** This blurs human and service
  principals and couples robot lifecycle to interactive account rules.
- **Trust the actor named in `submit`.** A client could then act as any
  participant, so identity must be derived from the credential session.
- **Encode scopes in a signed self-contained token.** Revocation and scope
  changes would remain stale until token expiry, contradicting immediate
  enforcement on every submission.
- **Give robots a special membership or owner role.** The ordinary event log
  and existing role validator already express admission and authority.
