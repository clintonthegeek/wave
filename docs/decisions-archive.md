# Decisions archive

Append-only. One dated heading per session that made a decision worth
remembering. This file answers *why we did it that way* — it is not read at
session start. `AGENTS.md` holds the rules; `docs/adr/` holds the decisions that
bind future agents; this holds the reasoning as it actually happened, including
the parts that turned out to be wrong.

Do not edit a past entry. Append a correction under a new dated heading and say
what was superseded.

---

## 2026-10-04 — Repository initialisation

No code yet. This session set up the repository so that sequential agents can
work without re-deriving the strategy from `wave-impetus.md` each time.

**Stack: Qt 6.11 / C++20 / KDE Frameworks 6 / CMake.** Qt 6.11.2 and ECM 6 are
already installed system-wide and every other project on this machine is Qt, so
conventions, reviewer familiarity and build tooling all carry over.

**The CRDT engine is local: `~/dev/collabtext`, not Yjs.** This was the most
interesting find of the session and it was not in the original strategy document,
which proposes Yjs. `collabtext` is a Qt-native C++ CRDT with `Buffer` (text),
`IdList` (ordered blocks — which is precisely our block model), `OpStream` (a
transport-agnostic operation boundary) and an identity/signing module. It is the
substrate Markoff and Corbomite already use. Adopting it avoids putting a
JavaScript runtime in the middle of a Qt desktop application.

The risk is real and is scheduled rather than ignored: T-304 evaluates whether
`Buffer` + `IdList` actually carry blocks, per-block attributes and block-id
anchors, **at stage 3 rather than stage 4**, so a late surprise does not become
stage 4's problem. Yjs stays the named fallback, behind the same `Document`
interface.

**Three ADRs written before any code**, because each one is a decision that is
expensive to reverse once the prototype exists:

- **0001 — collapse the wave/wavelet split.** A single-level `Conversation` until
  private replies exist. Read state becomes a column rather than a
  single-participant wavelet, which is arguably a better fit than Wave's own
  special case. Stage 6 introduces `SubConversation` deliberately.
- **0002 — XMPP, not Matrix, not MUC.** Matrix would save federation work but its
  state resolution is not a collaborative-text conflict resolver, so it moves
  the federation problem without moving the concurrency problem. The
  `FederationAdapter` boundary exists from stage 0 for exactly this reason.
- **0003 — CRDT at stage 4, not OT.** The forcing constraint is Wave's own spec:
  convergence requires all participants to run *functionally equivalent* transform
  and composition algorithms, from the first release.

**Reference corpus fetched and gitignored.** 9 ASF whitepapers as reStructuredText
(cleaner than the HTML), 5 XEPs, the Matrix client/server API, and Google's two
blog posts. 4.8 MB, re-fetchable with `scripts/fetch-reference.sh`, nothing
committed except the annotated index at `reference/README.md`.

Two digests written so an agent does not have to read a 44 KB specification to
build something: `docs/reference-notes/wave-model.md` (the hierarchy, the
host/view model, the manifest-plus-documents decision, and specifically Wave's
offset-plus-version anchoring and the server round-trip it implied — which we
decline) and `docs/reference-notes/why-not-ot.md` (the decision most likely to be
re-litigated by a well-meaning agent, with its evidence and its escape hatch).

**Stage ordering follows the strategy document rather than the usual instinct.**
Stage 0 is four documents, not code, and T-001 blocks most of stage 1. That
ordering is uncomfortable and correct; the instinct to start the GUI will
resurface, and it should be argued against each time using the document, not
memory.

## 2026-10-04 — Stage 0 research pass: four corrections, one reversal

Research pass over the fetched corpus before writing T-001. It was meant to save
time. It cost less than it saved, but only because it ran before the spec was
written rather than after.

**ADR 0003 is superseded by ADR 0004.** ADR 0003 chose collabtext as the stage-4
CRDT engine on the strength of a capability summary. An evaluation against our
actual requirements found that **anchors are broken** — which is the one feature
our whole reply model depends on, and the one feature that justifies rejecting
Wave's offset-plus-version anchoring. `Bias` is written and never read, so
left- and right-affinity anchors behave identically under insertion; unresolved
anchors silently resolve to end-of-document, which for inline replies is silent
data corruption; and `Anchor` is declared evolution-reserved and is unreachable
from the public API, so it cannot go in a canonical event log. There is also no
formatting layer at all, durability is unstarted, and `CollabDocument` and
`Signing` are stubs.

collabtext's own independent evaluation, dated the day before at the exact HEAD we
would consume, reached the same conclusion: *"I would not yet entrust irreplaceable
documents to its advertised guarantees."* That is not us being hard on a
sibling project — that is two independent readers landing in the same place.

**The engine is now gated, not chosen.** We are not switching to Yjs. Per the
collabtext evaluator's own §9, Yjs brings FFI, a second event-log-shaped model,
and does not fix our actual hard problems. Instead: the request to their
maintainers is scoped to work already on their `roadmap/reliability-v2` branch
(S04 stable boundary anchors, S05 retained anchors), with one genuinely new piece
of information — **an external consumer who persists position tokens in a
canonical event log, indefinitely.** That is not the shape S04/S05 were written
against. Sent as `docs/handoff/2026-10-04-collabtext-devs-our-asks.md`.

**A correction to our own earlier read of `master`.** The first pass reported
findings F1–F7 as unfixed. That was incomplete: `roadmap/reliability-v2` is 34
commits ahead and addresses the GC-safety and codec findings (V03, P03, P04,
P05). What remains unstarted is exactly what we need — S04/S05 anchors, the
L-series durability work, and the A-series packaging. Flagged rather than
papered over; the appraisal report says so in its §11.

**Four errors in `wave-model.md`, found and fixed.** The digest I wrote hours
earlier had: `sort` ordering blips (it orders *peer wavelets*); same-wavelet
inline replies anchored by offset-plus-version (**they were anchored by id**, via
a `<reply id=…/>` marker resolved by ordinary transform with zero round trips —
the offset pathology is real but confined to cross-wavelet private replies); an
invertibility claim with no mechanism (deletes *carry the deleted text*, which is
why the inverse is derivable from the operation alone); and a `BOTH`/`EDIT`/
`READ`/`DENY` role enum **cited to a source that does not contain it** — an
unverified citation of mine, dressed as a sourced one.

That last one is the one worth remembering. The digest's own header said "if this
disagrees with the fetched source, the source is right and this file is a bug",
which made it easy to write something plausible and unchecked. It now carries a
corrections register, and the role enum is marked `[unverified]` rather than
deleted — a reader needs to know the claim is unverified, not just absent.

**One correction improves our position.** Same-wavelet inline replies were
anchored by id, not by offset. That means our "anchors are block ids, not
character offsets" rule is *closer to what Wave actually shipped* than the thing
we rejected — and the offset problem reappears only at stage 6, in private
sub-conversations, where we can inherit the block-id rule instead.

**Two free steals, taken from Wave and going into T-001:** a 21-byte chained
history hash (`SHA256(H(n-1)+delta)[0..20]`) with both endpoint hashes quotable on
any history request, because a bare cursor cannot detect two ends disagreeing about
the past; and the `applied` vs `commit-notice` distinction, because a receiver
conflating them serves reads from data a crash can erase.

**One thing we will not build:** Wave's cached-replica infrastructure exists only
to hide a round trip our design does not require. Their layering is cut along
synchronisation concerns; ours is cut along substitutability.