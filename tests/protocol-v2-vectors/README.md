# Stage-4 protocol vectors

Run `python3 tests/protocol-v2-vectors/verify.py` from the repository root.
The script independently implements CE-1 event canonicalization in Python and
locks a pre-amendment `block.replace_body` event (including its event ID and
history hash), a regular `block.apply_delta`, and a first-reply delta event.
The vectors include a frozen v1 conversation/block-insert history, a literal
CTBO/0002 edit, then a CTBO/0003 marker with `reply.action=create` and its CTPT/2
token. The installed public-API consumer in `tests/collabtext-adoption/` checks
the chained event IDs and history hashes, decodes each update and replays the
full mixed history on two fresh scoped replicas.

The Python and installed C++ consumers are independent protocol implementations
for the event envelope; the C++ consumer delegates only the opaque operation
encoding and document semantics to collabtext's public API. They verify that
the marker token does not resolve before the first-reply event and resolves at
the expected UTF-8 byte boundary after it. They do not exercise host admission,
durable thread projection/pinning or producer persistence; these remain
explicit T-406/T-408 gates. There is no migration contract for pre-adoption
alpha stores; later candidate releases must replay the adopted literal fixtures
before the pin changes.
