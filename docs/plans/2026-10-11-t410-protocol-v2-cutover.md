# T-410 — cut shipped consumers over to protocol 2

## Decision

Wave has no deployed users or adopted data, so every shipped consumer moves to
protocol 2 together. The app and server use the pinned CollabText document by
default. An authenticated handshake must offer protocol 2 plus `wdlt1` and
`wpos2`; the server selects v2 and `wdlt1` before exposing membership. There is
no v1 retry, mixed-version history projection or pre-adoption alpha-store
migration contract. `ReplaceBody` remains a current operation, and adopted
CollabText readers remain required as ADR 0014 specifies.

## Implementation and evidence

- Make the pinned CollabText adapter a required app/server dependency; remove
  the obsolete opt-out so consumers cannot build a v2 shell without its reader.
- Make the WebSocket client offer only protocol 2 and both reader capabilities,
  and reject a server welcome that does not select v2/`wdlt1`.
- Make the host advertise only protocol 2 and reject missing or incomplete
  offers on login and token reauthentication.
- Exercise default client negotiation, adapter selection, incomplete-offer
  rejection, and reconnect negotiation in `tst_socket`.
- Configure/build dev and release with the pinned package, then run full CTest.
- Verify an edit traverses the real network and a fresh client replays canonical
  history with unchanged event ids and hashes. The full simultaneous delta and
  restart convergence gate remains T-405.

## Completion record

**Done 2026-10-11.** `tst_socket` verifies v2 selection with `wdlt1`, v2
reconnect negotiation and rejection of a capability offer missing `wpos2`.
`tst_optimistic` verifies accepted edits over real sockets, fresh-client replay,
and equality of host/cache event IDs and history hashes. Full dev CTest passes
16/16; release configure and build pass against the pinned package. The real
two-window simultaneous delta convergence gate remains T-405.
