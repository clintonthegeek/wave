# specs

Binding specifications. Anything an implementation must satisfy rather than
merely satisfy-by-convention lives here.

A spec is binding. Code that disagrees with a spec is the bug, not the spec —
unless the spec is changed first, deliberately, by an ADR.

| Spec | Task | Status |
|---|---|---|
| `0001-wave-0.1-protocol.md` | T-001, T-004 | not written |
| `0002-wave-0.1-sqlite-schema.md` | T-002 | not written |

Naming: zero-padded sequence, kebab-case, never reused. If a spec is
superseded, add a `Superseded by` line at the top; do not edit the old one
silently and do not renumber.