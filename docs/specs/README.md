# specs

Binding specifications. Anything an implementation must satisfy rather than
merely satisfy-by-convention lives here.

A spec is binding. Code that disagrees with a spec is the bug, not the spec —
unless the spec is changed first, deliberately, by an ADR.

| Spec | Task | Status |
|---|---|---|
| `0001-wave-0.1-protocol.md` | T-001 | written |
| `0002-wave-0.1-sqlite-schema.md` | T-002 | written; verified against sqlite3 3.53.4 |
| `0003-wave-0.1-evolution-path.md` | T-004 | written |
| [`0004-provider-federation.md`](0004-provider-federation.md) | T-700 | binding; fixture [`0002-provider-federation.json`](fixtures/0002-provider-federation.json) |
| [`0005-stage8-typed-extensions.md`](0005-stage8-typed-extensions.md) | T-800 | binding selected Stage-8 payload, ACL, replay, inversion and gate contract; fixture [`0003-stage8-typed-extensions.json`](fixtures/0003-stage8-typed-extensions.json) |

Naming: zero-padded sequence, kebab-case, never reused. If a spec is
superseded, add a `Superseded by` line at the top; do not edit the old one
silently and do not renumber.

## A warning earned the hard way

**Half the defects found while building against these specs were in the specs, not
in the code.** The `batch_id` definition, `expected_revision` on an inverse, and
the cycle-refused-vs-rejected disagreement were all faithfully implemented and all
wrong. See `docs/decisions-archive.md` 2026-10-04.

These documents are binding, but they were written before anything ran. When
code and spec disagree, investigate with a reproducer and the governing ADR;
neither side wins merely by existing. If the spec is wrong, record the reason
and amend it **before** changing code to the corrected behavior. Do not hide a
conflict behind a local workaround. Every correction carries its reasoning
inline, so the next reader can see why the sentence changed.

`0002`'s DDL was extracted and executed against a real SQLite rather than read,
which found three further errors. Do the same for anything you add.
