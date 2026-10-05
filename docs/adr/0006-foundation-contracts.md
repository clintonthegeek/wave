# ADR 0006 — Foundation contracts before stage 1

**Status:** accepted · **Date:** 2026-10-05 · **Task:** T-008
**Affects:** protocol 0.1, storage, Document, reconciliation, stage-4 integration
**Amends:** the stage-0 seam/evolution contracts; retains ADRs 0001, 0002 and 0005.

## Context

A fresh review reproduced root-thread collisions, destructive per-conversation
rebuilds, submission-id collisions across processes, incorrect inverses and
re-evaluation of rejected batches. It also found that the protocol assigned order
to Document while Document explicitly excluded it. The user authorized repairing
these foundations before stage 1. Existing event bytes and history must survive.

## Decision

- The conversation manifest/projection owns threading and intra-thread order.
  Document owns bodies and positions within a block. Host-resolved ordering intents
  remain canonical structural events. Stage 4 need not use IdList for structure;
  introducing concurrent structural ordering requires a separately specified
  ordering adapter and compatibility tests, never engine types in UI/model code.
- A submission has a client-generated UUIDv4 id, persisted with pending work and
  reused for retries. Content identity and submission identity are separate.
- Batch validation runs in order against a working state; only validated siblings
  affect that state. Commit is all-or-nothing. Successful validation in an aborted
  batch produces Rejected(BatchAborted), never Applied(0). Multiple failures are
  legal. If any operation is refused, every outcome is the constant refusal.
  Final outcomes (including rejection/refusal) are retained per actor/submission.
- Inverses restore prior visible values, not blindly negate setters. An inverse
  whose structural neighbour or target has since changed reports Conflict.
  Reconciliation distinguishes Accept, Retry, Rollback, Discard and Conflict;
  neither a host error nor a conflicting inverse triggers automatic rollback.
- Thread keys are conversation-scoped. Per-conversation projection rebuild is
  scoped and transactional; startup repairs projections from the durable log.
  SQL failures are surfaced. Committed history is derived from durable event rows,
  never dependent on whether its disposable projection survives.
- Unknown nonempty position tokens remain intact and resolve as Stale; only
  absent/empty denotes whole-block. This preserves history and prevents silent
  detachment on encoding upgrades.
- Stage-4 support requires versioned delta semantics, position compatibility,
  deterministic replay and an explicit fallback reader. Opaque types alone prove
  none of these. The seams may gain engine-neutral capabilities through an ADR
  before consumers depend on them; engine substitution does not rewrite the UI.

## Consequences

Storage version 2 repairs legacy projections by replay and adds retained batch
results. Event rows, identities and hashes are not rewritten. Startup replay is a
correctness baseline; optimizing it with verified caches is later work.

collabtext reliability-v2 is actively delivering the requested fixes (user update
2026-10-04). It remains the preferred gated candidate. Its acceptance is based on
integration tests against a pinned delivered revision, not historical defects.

## Alternatives rejected

- Freeze contradictory interfaces: pushes a known rewrite into stage 4.
- Retain per-process counters: persistent deduplication makes restart collisions
  silently drop legitimate actions.
- Applied(0) for aborted siblings: falsely acknowledges edits never written.
- Rebuild all shared tables for one conversation: destroys unrelated caches.
- Promise CRDT fallback merely because bytes are opaque: old readers still need
  documented semantics for new events.
