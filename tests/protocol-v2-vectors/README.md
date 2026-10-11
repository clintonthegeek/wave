# Stage-4 protocol vectors

Run `python3 tests/protocol-v2-vectors/verify.py` from the repository root.
The script independently implements CE-1 event canonicalization in Python and
locks a pre-amendment `block.replace_body` event (including its event ID and
history hash) beside a `block.apply_delta` envelope vector. It checks the
`wdlt1` base64url wrapper as well.

These vectors validate envelope encoding and hash continuity. They do not
interpret CRDT bytes, validate document scope, or prove a second implementation
can replay a document; those remain explicit T-406/T-408 gates.
