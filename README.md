# wave

A reconstruction of the Google Wave *experience* — conversation and document
fused into one persistent shared object — on Qt 6, in 2026, without Wave's
protocol or its OT engine.

**No code yet.** Stage 0 is the protocol and schema. See
[`docs/PROJECT-STATE.md`](docs/PROJECT-STATE.md).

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
collaboration are substituted in later, each behind the same interface.

## For agents

Start at [`AGENTS.md`](AGENTS.md). It is the contract. [`TASKLIST.md`](TASKLIST.md)
is the queue and the only place status lives.

```
AGENTS.md                  the contract — read first, always
ROADMAP.md                 stages 0–8 and their gates
TASKLIST.md                the queue; [ ] → [~] → [x], never deleted
wave-impetus.md            the strategy
docs/PROJECT-STATE.md      ~30 lines; where we actually are
docs/adr/                  decisions that bind future agents
docs/reference-notes/      digests of the fetched specs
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