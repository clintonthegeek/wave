# ADR 0015 — Inline formatting uses identity-bounded spans

**Status:** Accepted · **Date:** 2026-10-11 · **Task:** T-409
**Amends:** ADR 0010 and protocol §4.9 · **Supersedes:** none

## Context

Wave needs bold, italic and links in shared text without integer offsets,
HTML, or a tenth durable operation. Stage 4 already has `block.apply_delta`,
scoped text identities and typed document projection behind `Document`. The
missing decision is how formatting behaves when text is inserted, removed,
overlapped or undone.

## Decision

`block.apply_delta` may carry exactly one of a text `delta`, a reply mutation,
or an inline `format` mutation. A format-only event sets `delta` and `reply` to
null; it remains the same ninth operation and uses the same host authorization,
sequence, replay and canonical log path.

A formatting span has a lowercase UUID identity, one immutable kind (`bold`,
`italic`, or `link`), and two scoped CTPT/1 `TextBoundary` positions. It has no
integer offsets in canonical state. Wave writes those boundary bytes as `wpos1:`
base64url values. The start boundary has left affinity and the end boundary has
right affinity, so insertion at either edge is included. Interior insertions
are included. Text edits never rewrite span records or endpoint tokens.

Formatting supports overlap. Bold and italic are set-valued marks: each
rendered run carries the union of active marks, in the fixed order bold then
italic. Overlapping links remain separate identities; on a character covered
by more than one link, the lexicographically smallest span UUID supplies the
rendered target. Other links remain in history and become visible again if the
winning span is deleted. This rule is independent of event delivery order.

An endpoint that no longer resolves is never replaced by a numeric fallback.
The span contributes formatting only while its resolved end is greater than
its resolved start. Equal or reversed boundaries, or boundaries whose engine
resolution reports a lost referent, render no span. If a text compensation
restores the referenced identities, the same span can become visible again
without another format event.

`format.action=create` introduces one span id and immutable kind/target/endpoints.
The id must be unused in the block. `format.action=set_deleted` toggles the
existing span's tombstone and carries only its id and desired boolean. Repeating
the current state is a stale conflict. A create is inverted by setting the
same span deleted; deletion is inverted by restoring that same id. Text
compensation and span-state compensation are separate ordinary events; a
format-only undo does not invent or remove text. As with other Stage-4
identities, physical collection and epoch retirement remain disabled.

The link target is an absolute `http`, `https` or `mailto` URI, at most 2048
UTF-8 bytes, with no control characters. The shell renders it as typed link
data; opening a target remains an explicit user action.

## Consequences

- Protocol §4.9 gains strict format forms and permits a null delta only when a
  format mutation is present. A delta is required unless format is present; reply can accompany delta, and
  reply and format cannot be combined in one event.
- `Document` resolves `wpos1` endpoints against its current CRDT text and
  returns normalized typed runs. The adapter stores format records beside its
  text engine; the EventStore remains the only shared log.
- Undo, live projections, replay, restart and historical cuts use the same
  event fold. Formatting never relies on an offset table or character-offset
  cache.
- Simultaneous independent formatting and text events commute through their
  identities. Conflicting state changes to the same span id are rejected as
  stale; accepted event order remains canonical.

## Alternatives rejected

- A tenth `block.format` operation would duplicate the existing document
  mutation path and violate the Stage-4 closed operation set.
- Integer offsets would drift under concurrent edits and violate ADR 0009's
  identity rule.
- Last-writer-wins formatting by arrival order would erase an independent
  overlapping span and make replay depend on delivery order.
- HTML or markup in block bodies is untyped and fails under concurrent edits.
