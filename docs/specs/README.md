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

Naming: zero-padded sequence, kebab-case, never reused. If a spec is
superseded, add a `Superseded by` line at the top; do not edit the old one
silently and do not renumber.