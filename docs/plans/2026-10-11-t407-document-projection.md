# T-407 — route production bodies through `Document`

**Status:** complete. **Depends on:** completed T-406. **Blocks:** T-401.

## Objective

Use the neutral `Wave::Document` seam for body materialization in the server
projection, client `LogCache`, verified rebuild, and historical playback. Keep
`fold(state, event)` deterministic and side-effect free; structural ordering,
threading, membership, deletion and revision metadata remain in the manifest
projection. The existing body fields in `ProjectionState` and the SQL `block`
row remain compatibility/cache materialization during this transition, but
conversation reads must get displayed body text from `Document`.

## Implementation

`ConversationProjection` owns one `Document`, defaulting to
`WholeDocumentDocument` for stages 1–3 and accepting an injected implementation
for tests and the later engine adapter. An inserted block calls `createBlock`;
an accepted `block.replace_body` calls `setBody` with the prior projected
revision. A document refusal for an accepted event is an integrity failure.
Moves and tombstones remain structural operations and do not alter document
content.

Both live and throwaway projections use the same event-to-document path. A
verified rebuild clears and replays the document beside the SQL projection. If
SQL materialization fails, the projection restores both its prior structural
state and document state. `StoreConversationSource` reads manifest rows for
structure and asks the corresponding live or throwaway `Document` for bodies.
Playback owns a fresh throwaway projection and cannot mutate the live document.

## Verification

- Existing server/client optimistic two-client path (`tst_socket`,
  `tst_optimistic`).
- Existing verified old-log replay and rebuild byte-equivalence (`tst_eventlog`,
  `tst_foundation`).
- Historical cuts before/after body replacement plus playback isolation
  (`tst_store_source`).
- An injected counting `Document` proves accepted insert/replacement events
  pass through the neutral seam; source materialization fails if a document
  projection lacks a block.
- Full dev build and CTest suite; real-window gate remains part of stage 4's
  later integration gate, not a substitute for this seam-level task.

Completed evidence: the dev build passed; all 13 CTest targets passed, including
the socket and optimistic two-client suites with loopback enabled. The targeted
event-log, foundation and source suites passed independently as well.

## Limits

This task intentionally leaves operation admission, typed delta outcomes,
durable producer allocation, inline marker pinning, and typed formatting to
T-408/T-401/T-403/T-404/T-409. SQL body columns remain derived cache data while
older projection and conformance checks still compare them. No log or wire
encoding changes.
