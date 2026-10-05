# Report — CRDT engine alternatives: Automerge, yrs, Loro

**Date:** 2026-10-04 · **For:** ADR 0005 · **Supersedes the evidence in**
[`2026-10-04-collabtext-engine-appraisal.md`](2026-10-04-collabtext-engine-appraisal.md)

Three off-the-shelf engines evaluated against the six requirements ADR 0004
derived from our own use case. **All three rejected.** The interesting result is
not any single verdict — it is that all four engines we have now examined fail
the same two requirements, which means the requirements themselves need revisiting.

Method note: the Automerge, yrs and Loro passes each **built and ran probe
harnesses** rather than reading documentation, because documentation is where
these projects are most optimistic. Harnesses are under `/tmp/opencode/`.

---

## The six requirements

| | Requirement | Why it is load-bearing for us |
|---|---|---|
| **R1** | Externally persisted position token, versioned and stable | Replies anchor to positions in *our* canonical event log, indefinitely. An engine-reserved type is disqualifying |
| **R2** | Affinity honoured and tested | Left-of vs right-of must differ under insertion at the anchor |
| **R3** | No silent relocation | An unresolvable position must fail loudly. Silent relocation is silent corruption of a reply thread |
| **R4** | Inline formatting | Bold/italic/links over block text |
| **R5** | Durability | Offline save/reopen/crash |
| **R6** | Stable, CMake-consumable boundary | Where both prior candidates scored worst |

---

## Scorecard

| | R1 | R2 | R3 | R4 | R5 | R6 |
|---|---|---|---|---|---|---|
| **Loro 1.16.2** | pass, unversioned | **FAIL** | **FAIL** 1000/1000 silent + **SIGABRT** | **PASS** | no disk store | **FAIL** no C bindings exist |
| **yrs 0.28** | pass, no version byte | pass | **FAIL** 400/400 silent | pass | no | poor, hand-written header |
| **Automerge 3.5** | pass | **FAIL** no affinity | **FAIL** + **abort** | pass (marks not addressable) | no | worst |
| **collabtext** | **FAIL** unstable | **FAIL** ignored | **FAIL** end-of-doc | **FAIL** absent | not started | best (C++) |

---

## R2 and R3 are a four-deep pattern

Every engine fails both, in the same way. **This is the finding.**

- **Loro**: `Side` is written by `get_cursor_internal` and **never read** by
  `get_relative_position` (`loro-internal/src/state.rs:2122-2152`). An 84-case
  exhaustive sweep found `Left`/`Middle`/`Right` differing in exactly 3 cases, all
  of them the empty-container degenerate. Loro's *own test* asserts all three
  resolve identically (`crates/loro/tests/contracts/cursor_recovery.rs:164-171`) —
  the same zero-coverage shape as collabtext's untested `Bias::Right`. Loro's
  documentation claims otherwise; its own printed output contradicts it.
- **yrs**: affinity is correct and tested. But a deleted referent silently
  relocated in **400/400** trials, and `skip_gc: true` — which we need for
  snapshots — converts the typed failure into silent relocation.
- **Automerge**: `MoveCursor` is a *deletion* tiebreak, not an affinity; both
  values give identical results under insertion.
- **collabtext**: the `Bias` field is written and ignored.

**Why they all do this**: they are built for *editor carets*, where "stick to the
nearest surviving thing" is the right UX and a hard error would be a bug. **We
are building addresses.** That is a different requirement and no engine has heard
of it.

Two vendors independently demonstrated the cost of getting position encoding
wrong, in writing:

- Loro, `loro.js@0.3.0` (2026-09-30): *"There is no version marker in the data"*
  — and every edit made after a mark in an old document can now apply elsewhere,
  with styles covering other text.
- Yjs, verbatim: the relative-position API *"is not stable yet"*. Two
  incompatible encodings, no version byte, and `decode_v1` of v2 bytes **succeeds
  and returns garbage**.

## The finding that decides two of them

**Automerge and Loro both abort the process when a position token is resolved
against the wrong object.**

- Automerge: `assert!(obj_range.contains(&pos))` trips because `get_op_id_pos` is
  not scoped to the object, and `automerge-c` builds with `-C panic=abort`.
- Loro: `unreachable!()` at `state.rs:2130`, then `poisoned LoroMutex` on the next
  touch, then `abort()` — **exit 134**, and `catch_unwind` does not help.

Our entire design puts position tokens in a canonical log and re-resolves them by
an id we maintain. Getting that id wrong is a *normal* bug class — a bad
migration, a replay bug, a corrupted block id. A desktop process abort is worse
than a detectable wrong answer, and neither is fixable from outside the crate.

## R6: integration is where everything loses

All three are Rust. None is consumable from a plain CMake C++ project without
significant work:

- **Automerge**: unpublished crate (404 on crates.io), nightly Rust required,
  build writes into its own source tree, generated arch-specific headers, manual
  `AMresult` lifetime management, error typing collapsed to three values.
- **yrs**: no CMake integration in the project at all, hand-maintained C header,
  UTF-8 offsets by default against Qt's UTF-16.
- **Loro**: **no C bindings exist.** `loro-ffi` is uniffi 0.31, and uniffi has no
  C backend (`cargo info uniffi-bindgen-c` → not found). Zero `.h` files, zero
  CMake files in the entire repository. Its own README lists Swift, Python, React
  Native, C#, Go — no C.

## What each candidate would have given us

Worth recording, because it shapes the stage-4 estimate even though we are not
adopting any of them:

- **Loro has a native move.** `LoroMovableList` converged correctly under
  concurrent moves with nothing duplicated. Both prior engines express move as
  remove+insert and duplicate blocks under concurrency. Loro's `LoroTree` with
  per-node metadata is arguably the most natural Wave mapping we have found, and
  it is the target semantics to hold *any* future engine to — including under the
  `ReplaceBody` fallback.
- **Loro's formatting would remove ~85% of stage-4 work.** That is the single
  largest line item and it is the real cost of rejecting Loro.
- **collabtext's undo is already the right shape** — a distributed append-only
  compensating event, our exact invariant. Automerge has **no undo at all**.
- **yrs is MIT**; Loro is MIT; Automerge is MIT. No licence blocker against GPLv3
  for any of them.

## Bus factors

Worth naming: yrs ≈ 1 (one maintainer, 1167/1350 contributions). Automerge ≈ 2,
at one company. **Loro ≈ 2, and independent of Ink & Switch** — it lists
Peritext, Diamond-types, Automerge and Yjs as *inspiration*, not as projects it
maintains. The correlated-risk hypothesis did not hold.

## Recommendation

**Keep ADR 0004's gating of collabtext. Adopt none of these three.** The stage-2
fallback — whole-block `ReplaceBody` with revision checks — is the right call, and
this pass makes it cheaper rather than more painful.

**But the gate itself must be revisited before stage 4**, because R2+R3 as written
may be unsatisfiable by any 2026 CRDT. Two options, both better than pretending:

1. **Adopt a documented, logged relocation policy** and render a visible
   *"reply detached"* marker when the engine reports the anchor moved. Loro hands
   over the hook for exactly this (`PosQueryResult::update`). This is close to
   what Wave actually did.
2. **Degrade anchors to whole-block targets with an offset hint**, and stop
   claiming character precision we cannot deliver.

Option 1 is the better product and should be decided *before* stage 4 rather than
during it.

**Send the S04/S05 asks to yrs as well as collabtext.** Identical defect class,
healthy project, real C API — so the fix would actually land somewhere. And send
both maintainers the finding that this is industry-wide: *"no off-the-shelf CRDT
exposes an affinity-aware position token that fails loudly when unresolvable"* is
genuinely useful framing for a design proposal, and more persuasive than one
consumer's complaint.