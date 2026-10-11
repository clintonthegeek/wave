# T-403 — admit durable text deltas

**Status:** Complete · **Date:** 2026-10-11
**Governing decisions:** ADR 0010–0013; protocol §§4.6, 4.9, 7, 9, 10.

## Objective

Admit one engine-neutral text update through the same path as every other
operation: optimistic local edit, authenticated host authorization and trial
apply, canonical event append, exact-byte relay, client cache fold and replay.
`ReplaceBody` remains a compare-and-swap operation; the host converts accepted
replacements once and stores the update bytes. Neither a deferred nor rejected
engine operation may become an accepted event.

## Implementation order

1. Add the specified `block.apply_delta` payload to the closed operation model,
   canonical codec and wire codec, preserving all existing operation bytes.
2. Carry exact `wdlt1:` bytes on accepted replacement events. Provide an
   explicit deterministic legacy path for retained replacement events without
   update bytes.
3. Trial-apply on isolated document state before append; check ACL before
   inspecting target/document details. Commit the producer claim atomically
   with the event and preserve typed failure outcomes.
4. Apply accepted deltas in server, cache, source and playback projections;
   increment revisions and contributors exactly once.
5. Connect editor local updates to the existing writer/transport path with
   immediate optimistic display and reconciliation on host outcome.
6. Add focused codec, authorization, transaction and replay tests. The
   post-cutover real-window delta path belongs to T-405.

## Scope and constraints

This task covers ordinary text deltas and host conversion of accepted
`ReplaceBody`. Atomic reply marker creation and producer-pin lifecycle belong to
T-404; formatting belongs to T-409; protocol-v2 consumer cutover belongs to
T-410; two-window delta stage gate belongs to T-405. New canonical operation
bytes must follow protocol §4.9 exactly and use only public CollabText APIs.
Pre-adoption experimental alpha data has no migration compatibility obligation.

## Verification

At minimum, canonical round-trip and wire vectors for `block.apply_delta`,
malformed/noncanonical wrapper rejection, deferred/rejected engine outcomes
not being appended, ACL refusal before payload inspection, host replacement
conversion replaying identical bytes, and cache/server/playback convergence.
Run the required dev and release gates. The current socket editor continues to
submit `ReplaceBody`; T-405 drives actual local deltas through real windows.

## Progress checkpoint

The closed operation model, canonical payload codec, submit/event wire path,
host ACL/shape checks, disposable full-prefix trial replay, exact-byte append,
and projection revision/contributor/cache/playback fold are implemented for the
ordinary `reply:null` form. Host producer claims are rebuilt from canonical
history and updated in the append transaction. Accepted `ReplaceBody` requests
are converted once on a disposable host replay, stored with their exact update
bytes, and applied from those bytes in projections. The local editor path now
creates a full-visible-text update on a disposable replay of the verified cache
prefix; the live read projection is not speculatively mutated. The socket editor
still uses the negotiated legacy operation until protocol-v2 admission is wired.

**Done 2026-10-11.** Host admission, producer identity, exact-byte replay,
cache/source reads and typed outcomes pass in `tst_collabtext_document`; socket
and existing real-window flows pass in `tst_socket` and `tst_optimistic`. The
complete dev suite passes 16/16 and release builds pass. T-410 completes the
protocol-v2 consumer cutover; T-405 owns the real-window delta gate.
