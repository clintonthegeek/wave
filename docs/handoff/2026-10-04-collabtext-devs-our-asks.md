# Handoff — what `wave` needs from `collabtext`

**To:** collabtext maintainers · **From:** the `wave` project · **Date:** 2026-10-04
**Reference:** `docs/reference-notes/reports/2026-10-04-collabtext-engine-appraisal.md`

---

## Why you are getting this

`wave` is a reconstruction of the Google Wave experience: a shared conversation
object made of content **blocks**, with inline replies anchored to a block, and
conversation structure (order, threading) kept separate from block content.
Everything is an append-only event log; user undo emits a compensating event and
never rewinds the log.

We had planned to take collabtext as our CRDT engine at stage 4. We did an
early evaluation against our actual requirements and found that **anchors** — the
one feature our reply model cannot work without — are the weakest part of the
engine today.

**We are not asking you to change strategy, and we are not switching away.** We
think collabtext is the right architecture for us. This note is a request for
specific capabilities, framed against work already on your roadmap, so you can
judge whether our needs fit the plan you have.

## Our requirements, precisely

| # | Requirement | Why it is load-bearing for us |
|---|---|---|
| R1 | A **position token** that can be stored in *our* external event log, and re-resolved later against a document that has since changed | Wave's replies must survive concurrent edits in the block they attach to. Wave itself anchored by integer offset plus version and needed a server round-trip to re-anchor. We exist to not do that. |
| R2 | **Explicit affinity semantics** — a position pinned left-of or right-of a character must behave differently when text is inserted between them | A reply attached to "the second paragraph" must not migrate when someone types at its start |
| R3 | **Anchors must survive garbage collection**, or resolution failure must be **detectable and reported**, never silent | Silent relocation to end-of-document is data corruption in a shared document |
| R4 | A **formatting/annotation layer** over block text (bold, italic, link) | Wave blocks are paragraphs with inline formatting. `Fragment` being a plain `std::string` means this is missing entirely, not bridged |
| R5 | **Durability**: edit offline, save, close, reopen, survive a crash | Non-negotiable for a conversation log. We understand this is your Milestone-1 gate and not yet met |
| R6 | **An installed public header boundary** — our event log will store serialised positions permanently, so we must pin our own versioned encoding of any position type | `Operations.h:27-35` reserves `Anchor`/`Locator`/`Global` layout as evolution-reserved. That is correct of you and incompatible with us storing them in a canonical log |

## Concrete asks, mapped to your roadmap

We see all of these already exist as tasks on `roadmap/reliability-v2`. We are
**not** asking for new work — we are asking whether they cover the cases below,
and in particular asking for **S04** and **S05** to account for an external
consumer who persists positions outside your engine.

### S04 — "Define and implement stable boundary anchors"

This is our critical path. Three specific behaviours we would need S04 to
specify, ideally as named tests:

1. **Affinity must be honoured.** Today `Bias` is stored by `Buffer::anchor_at`
   and never read by `Buffer::resolve_anchor` (`Buffer.cpp:347-365` vs
   `367-393`). Reproduce: `"ab"`, anchor at offset 1 with `Bias::Left` and again
   with `Bias::Right`, insert `"X"` at 1 → both resolve to 2. Documented
   behaviour is left→1, right→2. All 19 tests in `tests/tst_anchor.cpp` use
   `Bias::Left`, so `Bias::Right` has no coverage today. **Please make this a
   first-class case rather than an untested field.**

2. **An anchor at end-of-input.** `anchor_at(offset == length)` currently returns
   `Anchor::max()`. A reply attached to the end of a block needs a real token
   there, and it must be comparable with tokens minted later.

3. **Stability under concurrent inserts at the anchor point.** If two replicas
   insert at the same position while an anchor sits there, both replicas must
   resolve the anchor identically — that is the whole point.

### S05 — "Specify retained anchors and historical delta validity"

1. **GC must not silently relocate an anchor.** Today `resolve_anchor`
   initialises to `visible_length()` and returns it on no-match
   (`Buffer.cpp:371, 392`); `IdList::resolve_anchor` does the same with `size()`
   (`IdList.cpp:283, 295`). We would like either retention, or a typed
   "unresolved" result an adapter can map to a visible `Conversation` state
   change. **A returned error we can render beats a silent wrong answer.**

2. **Anchor validity across compaction.** Our event log may present an anchor
   minted long ago. Please specify what is guaranteed.

3. **`anchor_of(id)` miss behaviour.** `IdList::anchor_of` returns
   `Anchor::max()` when the id is absent, which then trips
   `assert(found && "insert_after: anchor not found")` at `IdList.cpp:40` —
   **compiled out under `NDEBUG`, so it is undefined behaviour in your release
   build.** A typed not-found result would fix both the UX and the UB.

### R4 — the formatting layer

`Fragment` is `{origin, locator, byte_length, length, deletions, visible,
std::string text}`. There is no attribute or markup layer in `src/crdt/`. We
assume this is a deliberate deferral and we are not asking for it now — but we
would like to know whether it is **planned, considered and rejected, or
unconsidered**, because it changes our stage-4 architecture significantly. If it
is never coming, our `Document` layer will own formatting as a delta-markup
structure over character CRDTs, and we would rather know now and plan for it.

### A01/A02 — packaging

`add_subdirectory` + `PUBLIC` `src/` + forced `Qt6::Widgets`/`Qt6::Test` into our
release binary is workable but unpleasant, and it is why our `Document` adapter
would have to `#include <crdt/Buffer.h>` and depend on internal headers. We know
this is A01/A02 and we will wait.

### One request about `collect_garbage()` / `compact()`

Per F1/F2/F3 in `docs/2026-10-03-library-evaluation.md`, **we will never call
these** for as long as those findings stand, and we would like that documented on
our side as an integration rule. If the G-series reclamation certificates make
them safe, please say so explicitly and we will revisit.

## What we want to give you in return

- **A real external consumer with a demanding anchor use case.** Reply anchors
  that must survive arbitrary concurrent rewrites, persisted indefinitely, is a
  hard test. If S04/S05 hold up for us they will hold up for comment threads,
  selections and bookmarks.
- **We will implement against your `Document`-shaped seam, not against `Buffer`.**
  If you would rather we adapted directly, say so — we would rather match your
  intended public API than invent a private one.
- **We will run your own probes** (`docs/reports/2026-10-03-evaluation-artifacts/probes.cpp`)
  as our stage-4 gate and report results.
- **Frequent, small, honest integration reports** from a project with no incentive
  to be polite about it.

## What this is not

- Not a fork, patch, or contribution offer. We do not want to maintain a fork of
  a CRDT engine, and if we ended up needing one that would be a signal we chose
  wrong.
- Not a request for roadmap changes. If the right answer is "not worth it", we
  will design around it — most likely with a whole-block replacement model at
  stage 4 and collabtext deferred to stage 6+.
- Not a claim that you are behind. On `roadmap/reliability-v2` you have fixed the
  GC-safety and codec findings (V03, P03, P04, P05) that an earlier read of
  `master` suggested were open. We are tracking that branch. The blockers we
  care about are the ones with tasks not yet started: S04, S05, L-series, A-series.

## Summary

Keep building collabtext as planned. Specifically, **S04 and S05 should account
for an external consumer who persists position tokens outside the engine**, and
we would be grateful if affinity (`Bias`) and the GC-failure path got named test
coverage in the process.

We will hold stage 4 until this lands either way. Our fallback if it never does
is whole-block replacement with `ReplaceBody`, which is a degradation in
ambition, not a rewrite — nothing above our `Document` interface depends on the
engine.