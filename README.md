# wave

A reconstruction of the Google Wave *experience* — conversation and document
fused into one persistent shared object — on Qt 6, in 2026, without Wave's
protocol or its OT engine.

**Stages 0 and 1 both passed their gates.** Stage 1's is the seven-step script in
[`ROADMAP.md`](ROADMAP.md), run in one window against a real `wave.db`; the three-pane
chat form that T-101 through T-111 built did not pass it and was replaced. Stage 2 is
under way: a server owns the canonical log, and clients read and write it over a
WebSocket. See [`docs/PROJECT-STATE.md`](docs/PROJECT-STATE.md) for where we actually
are and [`docs/ONBOARDING.md`](docs/ONBOARDING.md) for orientation.

## What makes it Wave

> A conversation is not a sequence of messages delivered to mailboxes. It is a
> shared, persistent object that participants are looking at and modifying.

Consequences of taking that seriously: you can reply *inside* the thing being
discussed, old content stays collaboratively editable, adding a participant
grants access to an existing object rather than forwarding a transcript, and
unread means "activity you have not seen" — not "messages after the last one you
looked at".

## The strategy

[`wave-impetus.md`](wave-impetus.md) is the kernel, and it is worth reading in
full. [`ROADMAP.md`](ROADMAP.md) turns it into eight gated stages.

The short version: build the UX downward, protocol-upward-in-time. Six of the
seven indispensable Wave UX properties are achievable before genuine concurrent
text editing, and that gap is the whole opportunity. Federation and CRDT
collaboration arrive behind engine-neutral interfaces with explicit replay and
compatibility tests.

## For agents

Start at [`AGENTS.md`](AGENTS.md). It is the contract. [`TASKLIST.md`](TASKLIST.md)
is the queue and the only place status lives. New to the project: read
[`docs/ONBOARDING.md`](docs/ONBOARDING.md) first.

```bash
cmake --preset dev
cmake --build --preset dev -j 10        # always -j 10
QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure
```

12/12 targets pass. The per-suite counts in `docs/ONBOARDING.md` are a snapshot of when
they were last edited — `ctest` is the authority, and neither is worth believing without
running it.

```
AGENTS.md                  the contract — read first, always
ROADMAP.md                 stages 0–8 and their gates
TASKLIST.md                the queue; [ ] → [~] → [x], never deleted
wave-impetus.md            the strategy
docs/ONBOARDING.md         start here if the project is new to you
docs/PROJECT-STATE.md      where we actually are; meant to be short
docs/specs/                binding: protocol, schema, evolution path
docs/adr/                  decisions that bind future agents
docs/plans/                the how, one per stage or non-trivial task
docs/reference-notes/      digests of the fetched specs, plus reports/
docs/handoff/              newest = this project's state; older = snapshots,
                           and there are also notes to and from other projects
docs/decisions-archive.md  append-only; why a call was made
reference/                 gitignored spec mirror + a tracked index
```

```bash
./scripts/fetch-reference.sh   # ~4.8 MB of specs into reference/
```

## Licence

GPLv3. Google Wave material under `reference/` is Apache-2.0, read-only, and is
never vendored or linked. The archived Apache Wave source is AGPL-3.0 and is
studied, not forked.