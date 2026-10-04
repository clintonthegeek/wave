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