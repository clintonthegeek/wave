# ADR 0023 — Search uses ICU full Unicode case-folding in the store

**Status:** Accepted · **Date:** 2026-10-13 · **Task:** T-802
**Binding contract:** [Stage-8 spec 0005 §4](../specs/0005-stage8-typed-extensions.md#4-t-802--search)

## Context

T-802 defines query normalization as NFKC, full Unicode case-folding, then
collapsed whitespace. Qt's `QString::toCaseFolded()` performs one-code-point
folds for cases such as `ß`; it leaves `Straße` as `straße`, while full Unicode
folding must produce `strasse`. A partial fold would fail the binding fixture
and make identical queries disagree across Unicode edge cases.

`Wave::Core` is required to link `Qt6::Core` only. Putting ICU in Core to make
normalization available to every caller would violate that seam's dependency
boundary.

## Decision

- `wavestore` uses ICU's `u_strFoldCase` for full folding after Qt's NFKC
  normalization. Whitespace collapse remains explicit and follows folding.
- ICU is a private implementation dependency of `Wave::Store`; the public
  `ConversationSearch` contract and `wavecore` remain independent of ICU.
- The search conformance fixture is executable in `tst_search`, including the
  `Straße` expansion case.

## Consequences

- The application and server build require ICU's `uc` component. The code uses
  a stable ICU C API and does not expose ICU types across Wave interfaces.
- Version 3's coordinated reader boundary prevents an earlier incomplete index
  or different tokenizer from becoming a mixed-version contract.

## Alternatives rejected

- **Use Qt simple case-folding.** It contradicts the exact full-fold contract
  and fails the accepted conformance vector.
- **Link ICU into `Wave::Core`.** It violates the core-only Qt dependency rule
  and leaks an indexing implementation choice across the public seam.
- **Maintain a hand-written expansion table.** It would become a partial,
  versioned copy of Unicode's evolving case-fold data with no advantage over
  the ICU implementation dependency.
