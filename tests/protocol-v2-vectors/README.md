# Stage-4 protocol vectors

Run `python3 tests/protocol-v2-vectors/verify.py` from the repository root.
The script independently implements CE-1 event canonicalization in Python and
locks a pre-amendment `block.replace_body` event (including its event ID and
history hash) beside a `block.apply_delta` envelope vector. The latter is a
literal CTBO/0002 update produced by the pinned `collabtext-wave-core-2026-10-11`
candidate. The installed public-API consumer in
`tests/collabtext-adoption/` reads the same event fixture, checks its canonical
event ID and history link, decodes `wdlt1`, and replays the update on two fresh
scoped replicas.

The Python and installed C++ consumers are independent protocol implementations
for the event envelope; the C++ consumer delegates only the opaque operation
encoding and document semantics to collabtext's public API. They do not yet
exercise first-reply structure, host admission, producer persistence, or
cross-version marker upgrade; those remain explicit T-406/T-408 gates.
