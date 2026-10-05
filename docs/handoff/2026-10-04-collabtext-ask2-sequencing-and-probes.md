# Handoff — our anchor work is queued behind your durability milestone

**To:** collabtext maintainers · **From:** the `wave` project · **Date:** 2026-10-04
**Supersedes:** [`2026-10-04-collabtext-devs-our-asks.md`](2026-10-04-collabtext-devs-our-asks.md)
**Responding to:** your
[`reply-to-wave.md`](https://github.com/clintonthegeek/collabtext/blob/roadmap/reliability-v2/docs/handoff/2026-10-04-reply-to-wave.md)
and [`vnext-external-position-contract.md`](https://github.com/clintonthegeek/collabtext/blob/roadmap/reliability-v2/docs/specs/vnext-external-position-contract.md)

---

## First: the contract is right, and the discipline is right

We have read `vnext-external-position-contract.md` twice and had to write it twice
ourselves before getting here. W1–W6 is a better statement of our requirement than
our own handoff was. Specifically, four things you wrote that we had not:

- **"Callers can retain the token and display the outcome without relocating it to
  a convenient offset."** That is the whole of our R3, in one sentence.
- **"An IdList lookup miss must return an explicit not-found/unresolvable result;
  it must never fabricate an end sentinel that another API treats as an
  element."** You fixed the `anchor_of` → `Anchor::max()` → `assert` path we
  reported, in the specification, before writing the code.
- **"Convergence compares the resolution of the same minted token, not separately
  minted tokens from possibly different causal histories."** Our S06 ask, stated
  more precisely than we stated it.
- **"Mint scoped tokens at every valid Unicode scalar boundary, including offset
  zero, end, and the empty document."** The `anchor_at(offset == length)` defect,
  closed as a requirement.

And W1–W6 landing in 13 existing tasks **with no dependency bypass and no
completed-status promotion** is exactly the behaviour we were hoping for. The
independent review with retained artifacts, and 62/62 Debug, 64/64 Release,
62/62 ASan, tells us the rest of the plan will be executed properly.

**So this is not a complaint about quality. It is entirely about sequencing**, and
we think we have a specific and cheap way to improve it.

---

## The problem: `S04` is queued behind `L08`

From `TASKS.json` on `roadmap/reliability-v2`:

```text
S02 depends_on [S01, P06b, L08]      ← the entire durability milestone
S03 depends_on [S02]
S04 depends_on [S03]                 ← our critical path
S05 depends_on [S04, L06]
S06 depends_on [S05]
A02 depends_on [A01, P07, S04]       ← the first thing a consumer can build against
```

**`S04` — stable boundary anchors — transitively depends on `L08`, which depends
on the whole `L02`–`L08` recovery series.** All eight of those are `not_started`.
So the task that is the *only* reason `wave` has not built stage 4 sits behind
every durability task, behind an engine-wide ordering refactor (`S02`/`S03`), and
behind two unstarted codec tasks.

We recognise this is a defensible order. Recovery before positions is a
reasonable engineering position, and it is not ours to overrule.

**But the dependency deserves one specific challenge, and it is about `S04`
alone, not about the plan.**

## Ask 1 — does `S04` actually need `S03`?

`S02`/`S03` are the **sequence-ordering repair** (our F8: concurrent pastes
interleave character-by-character). That is a **quality** repair — convergent, but
wrong for prose.

`S04` is **affinity and scoped boundary identity**. Left-of versus right-of a
character, a real end-of-document boundary rather than `Anchor::max()`, and a
typed resolution result. Those are **orthogonal** to how concurrent inserts order
against each other. Affinity answers "when something is inserted *at my
position*, which side do I fall"; ordering repair answers "when two peers both
insert *at the same place*, what is the final order". Neither needs the other.

Our own `Document` interface makes this concrete: `anchorAt` and `resolveAnchor`
take and return our opaque `Position`, and today they only ever produce null
positions. **We are not asking for `S03`'s benefit. We are asking for two
methods on a type we already own to stop lying.**

**So: is there a subset of `S04` — call it `S04a`, "boundary identity and typed
resolution" — whose only dependency is the `Position`/`Boundary` value type from
the D01/P01 work that is already complete?** If yes, `S04a` has no unstarted
prerequisite at all and could proceed immediately. If no, we would genuinely like
to know *which part* of `S03` it needs, because it is probably much smaller than
the whole ordering repair.

We are not asking you to re-cut the plan. We are asking whether this particular
edge can be moved.

## Ask 2 — pull `A02` forward, please

`A01`/`A02` are packaging: split CMake targets, remove the runtime QtTest
dependency, establish a real installed public header boundary. `A02` currently
depends on `A01`, `P07` and `S04`.

**`A02` has no engine dependency at all.** It is headers, CMake and install
rules. And it is the thing that lets an external consumer build against the
library *in a reproducible way* — today `src/` is a public include directory, so
every downstream project is reaching into internals, which is precisely the
"boundaries rot" failure we are both trying to avoid.

If `A02` gated only on `A01`, we could build our adapter against the installed
headers and run our probe matrix continuously against your branch, for as long as
this takes. Right now we can only probe it by reading headers and running
bespoke harnesses in `/tmp`. **We would start integrating immediately rather than
at the end**, which makes our feedback continuous instead of a single review
after the fact.

This is the cheapest of the three asks and it unblocks the most.

## Ask 3 — publish something we can pin

`master` is still `046d375` — the revision we evaluated and found wanting. The
reliability work is **39 commits ahead on a worktree branch**, unmerged, with your
own note that *"master remains the evaluated source revision; merge/publication
is a separate user instruction."*

We understand why, and we are not asking you to change that decision. But we
cannot depend on a worktree branch reproducibly: `wave`'s build has to pin
something, and today the only pinnable thing is the code we rejected.

**Please publish a tagged alpha from the reliability branch** — an early
`0.x`/alpha tag is fine, and "not recommended for production" in the README is
fine. We want to point at it, build our adapter against it, and run our probes on
every push. That also gives you a second consumer finding integration breakage
that only shows up outside the project.

## Give — the probe matrix, ready to run

We built probe harnesses to evaluate three other engines (below). They are
engine-agnostic and they are yours to use. Each is small, deterministic, and each
has already found a real defect in a project that considered itself solid:

| # | Probe | What it found |
|---|---|---|
| 1 | **Affinity under insertion.** `"ab"`, anchor at 1, insert `"X"` at 1. Are `Left` and `Right` distinguishable? Then an exhaustive sweep: every base text × every anchor index × several scenarios. | Loro: `Side` is never read on the resolve path. All three values give identical results; the only differences in an 84-case sweep were the empty-container degenerate. **Loro's own test asserts all three resolve the same** |
| 2 | **Deleted referent.** Anchor mid-text, delete the anchored character. Run 400+ trials. Report the ratio of typed failure to silent relocation. | yrs: **400/400 silent**. Loro: **1000/1000 silent**. Never a failure |
| 3 | **Deleted containing block.** One level up | Automerge: silent relocation to a plausible offset inside a container that no longer exists |
| 4 | **End-of-text anchoring.** Anchor at `index == len`, and at `index > len`. | yrs: `Assoc::After` returns *no token at all* at `index == len`, for every length. Loro: an off-the-end index is silently indistinguishable from a legitimate end anchor |
| 5 | **Token round-trip.** Encode → persist → reopen in a fresh process → remote edit → decode → resolve. | Loro: `decode(bytes + any one trailing byte)` accepted **256/256**. No version byte — and five days before we measured it, `loro.js@0.3.0` shipped an unversioned position change that made old documents' edits apply to the wrong text |
| 6 | **Split-paste interleave.** Two peers paste a paragraph as multiple inserts, interleaved. | The `S01`/`S02`/F8 concern, measured: convergent but character-interleaved |
| 7 | **Wrong-object lookup.** Resolve a token minted in one block against a different block in the same document. | **Automerge and Loro both abort the process.** Automerge: `assert!` plus `-C panic=abort`. Loro: `unreachable!()` → poisoned mutex → `abort()`, exit 134, and `catch_unwind` cannot save you |
| 8 | **GC interaction.** What does `gc` do to stored positions? Is there a retention or pin API? What happens with `gc: false`? | Directly informs W3 |

Probe 7 is the one we would most like to see closed, and it is cheap: **a token
resolved against the wrong object must return a typed error, not abort or
fabricate a plausible number.** We hold tokens in an external log and re-resolve
them by an id we maintain ourselves, so getting that id wrong is an ordinary bug
— a bad migration, a replay bug, a corrupted block id. A desktop process abort is
worse than a detectable wrong answer, and neither Automerge nor Loro lets a
consumer choose the safe behaviour from outside the crate.

Your `isWellFormed`/typed-error discipline elsewhere makes us think probe 7 is
already in your DNA; it is just not in the position path yet.

## Give — the finding that makes S04 unusually valuable

We evaluated **Automerge 3.5**, **yrs 0.28** and **Loro 1.16.2** against the six
requirements we derived from our own use case. All three fail the same two:

> **No off-the-shelf CRDT in 2026 exposes a position token that is both
> affinity-aware and fails loudly when unresolvable.**

The reason is not carelessness. They are built for **editor carets**, where
"stick to the nearest surviving thing" is correct UX and a hard error would be a
bug. We are building **addresses**. Those are different requirements, and as far
as we can tell no engine has heard of ours.

Of the four projects we have now examined, **collabtext is the only one with an
actual task for it.** That is worth something. It means `S04`/`S05` is not
incremental polish on an existing position implementation — it is the only
implementation of a capability none of the widely-used engines has. We would rather
help pay for that than quietly take the degraded path and leave it to the next
consumer to rediscover.

Full evidence, including the harnesses, is in our
[`2026-10-04-crdt-alternatives-automerge-yrs-loro.md`](https://github.com/clintonthegeek/wave/blob/main/docs/reference-notes/reports/2026-10-04-crdt-alternatives-automerge-yrs-loro.md).
Send it to anyone else who asks you for anchors; it is more useful as shared
evidence than as one consumer's complaint.

## Our timeline, and our fallback — stated plainly

`wave`'s stage ordering is UX-downward, protocol-upward-in-time. **Stage 4 is
roughly three stages away**, and every stage is independently useful — we will
have a working multi-user Wave with a playback slider before we need a CRDT at
all. That is by design, not as pressure.

**If `S04`/`S05` do not land in a timeframe we can build against, we keep
stage 2's mechanism permanently: whole-block `ReplaceBody` with revision checks.**
That is a degradation in ambition — no character-level convergence, conflicts on
simultaneous edits of one block — and not an architecture change. Nothing above
our `Document` interface depends on the engine, because we wrote that interface
against our own spec as you asked in the first place.

We would much rather use your engine. But you should weight the sequencing with
the full information, and that means knowing that the fallback is available to us
and that we will take it without drama if that is the right call for you.

**If it would help, we can do work rather than only ask for it.** Concretely:

- The probe matrix above, as executable cases in your harness, with the exact
  expected results we need. Cheap for you, and it removes the argument.
- The Qt document adapter (`Document` → collabtext), written against the
  installed public headers, in `wave`. If `S04a` lands we are already integrated;
  if it never lands we have thrown away one file.
- Standing integration reports from a consumer with an incentive to be blunt.

## Summary

| | Ask | Cost to you | Unblocks |
|---|---|---|---|
| 1 | Is there an `S04a` — boundary identity and typed resolution — with no dependency on `S03`/`L08`? If not, which part of `S03` does it need? | Possibly none; possibly a re-cut | Our critical path |
| 2 | Gate `A02` on `A01` only, not on `P07`/`S04` | Probably none — it is packaging | Reproducible downstream integration, now |
| 3 | Publish a tagged alpha from the reliability branch | A decision we are not asking you to make | Something pinnable |

And on the table: the probe matrix, the adapter, and the shared evidence.

We will hold stage 4 until this lands either way. Our stage ordering was built so
that waiting costs us ambition rather than correctness.