# ADR 0028: Typed-body text replacement safety

**Status:** Accepted · **Date:** 2026-10-14 · **Task:** T-1002  
**Amends:** ADR 0013's local update-result interpretation; protocol §4.6 remains unchanged.

## Context

`ConversationWriter::replaceBody` first asks the configured `Document` path to
create a shared-text delta. When that result is `Unsupported`, it has
historically fallen back to `block.replace_body` in `text/plain`. That fallback
is safe for a plain-text block when a local delta writer is unavailable, but it
destroys an accepted `application/wave-blocks+json` body containing an
attachment, checklist or unsupported historical node. A single `Unsupported`
status does not distinguish those cases.

ADR 0013 already makes unsupported outcomes observable and rejects pretending a
whole-body replacement is concurrent editing. This amendment closes the
remaining local fallback ambiguity without changing the operation set, accepted
event shape, wire encoding, body registry, CRDT or formatting semantics.

## Decision

`DocumentUpdateResult` carries a local-only `plainTextReplacementAllowed`
capability. It defaults to false. A caller may create a whole-body `text/plain`
replacement from an `Unsupported` local text update only when this capability
is true. The document implementation that owns the body format makes this
determination.

The baseline `WholeDocumentDocument` allows the fallback only for an existing
`text/plain` body. `CollabTextDocument` allows it for a text-only body when it
has no durable local writer identity. It never allows the fallback for a
structured body. Other unsupported results do not grant permission by default.
Callers without a text-update factory retain the pre-Stage-4 whole-body path.

If replacement is not allowed, the writer refuses locally before submission.
The shell restores the attempted text into the same editor and explains the
preservation limit. No operation is appended and the accepted typed body stays
exactly as logged. The body remains available to typed renderers and the
unsupported-node fallback remains selectable as literal canonical JSON.

## Compatibility and verification

The new field is an in-process C++ seam result and is not serialized. All
consumers rebuild against it. No event, migration, protocol negotiation or
retained-history compatibility change is required. Accepted event bytes remain
immutable. The disposable local conversation snapshot now carries every typed
summary field; its codec version advances, so an older incomplete snapshot is
ignored and rebuilt from the accepted log. This does not migrate or alter
canonical history. Tests must prove that a plain-text unsupported fallback
still works, that structured bodies cannot reach the host through the fallback,
that snapshots preserve typed nodes, and that concurrent shared-text edits
preserve identity-bounded formatting through replay.

## Alternatives rejected

- **Treat every `Unsupported` as safe:** reproduces the silent attachment,
  checklist and historical-node loss.
- **Treat every `Unsupported` as unsafe:** would remove the existing compatible
  text-only whole-body path when a local delta writer is unavailable.
- **Compare error strings in the writer or shell:** couples behavior to
  diagnostics and allows a changed message to turn into data loss.
- **Add a typed-text delta encoding or new operation:** outside T-1002 and
  unnecessary for safely refusing edits the current editor cannot represent.
