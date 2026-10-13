# ADR 0025 — Semantic playback stays behind the conversation read seam

**Status:** accepted · **Date:** 2026-10-13 · **Task:** T-805
**Binds:** [spec 0005 §7](../specs/0005-stage8-typed-extensions.md#7-t-805--semantic-playback)

## Context

Stage 8 adds three semantic navigation actions over accepted history. The shell
must request a target without seeing the store or implementing event selection;
the rendered historical view must still come from the ordinary
`ConversationSource::conversation(id, upToSeq)` path. A target sequence or head
must not leak before current membership is checked.

## Decision

- `ConversationSource` exposes a read-only query for the next edit,
  contribution, or participant change after a sequence. Its result distinguishes
  an inaccessible conversation from an accessible conversation with no match;
  in the latter case it returns the authorized head and no matching sequence.
- `StoreConversationSource` verifies current authorization first, then selects
  from a rebuildable index derived solely from verified accepted events. Any
  absent or stale index is rebuilt from the canonical log. Index data never
  participates in replay or event writes.
- Private child conversations use the same independent lookup and ACL check as
  every other conversation. A parent lookup does not enumerate or disclose its
  children.
- The shell exposes the three actions as controls and routes their target back
  through the ordinary historical conversation read.
- This published C++ interface changes without a compatibility adapter. There
  are no installed consumers and protocol 3 is a coordinated release boundary;
  all in-repository implementations are updated together.

## Consequences

- Core gains only value types and a read-seam method. SQL and event-store types
  remain in `wavestore`.
- The semantic index may be dropped at any time. Failure to verify history
  produces no semantic result rather than a target selected from questionable
  rows.
- `tst_semantic_playback` must exercise the store source, shell controls,
  ordinary historical cuts, restart, and authorization changes.
