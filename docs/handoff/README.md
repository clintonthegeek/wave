# handoff

Two kinds of document live here, and confusing them wastes a session.

## 1. Session handoffs (inbound)

Written by an agent at the end of a session so the next one can start without
reading the whole repo. Format `YYYY-MM-DD-<task-id>-<slug>.md`.

Short: what was done, what is open, what surprised you, what you would do
differently. If it turns into a design document it belongs in [`../plans/`](../plans/);
if it turns into a decision it belongs as a dated entry in
[`../decisions-archive.md`](../decisions-archive.md).

Do not read the whole directory at session start. Read the newest one.

**There are none yet.** Stage 0 was done in one long session and documented in
[`../decisions-archive.md`](../decisions-archive.md) and
[`../PROJECT-STATE.md`](../PROJECT-STATE.md) instead, which is where a fresh session
should start.

**The newest is now** [`2026-10-05-stage2-t202-socket.md`](2026-10-05-stage2-t202-socket.md),
written at the end of T-202. Stage 1 is gated and stage 2 has two tasks in it.

[`2026-10-05-t117-playback.md`](2026-10-05-t117-playback.md) is the end of T-117, the last of
stage 1's tasks.

There is also [`2026-10-05-stage1-handoff.md`](2026-10-05-stage1-handoff.md), written after
T-111. It is a snapshot and its forward-looking claims went stale as T-112 through T-117 landed
— read `../PROJECT-STATE.md` for what is actually open.

## 2. Asks to other projects (outbound)

Documents we have written for *another* repository's maintainers. They are not
about us and they are not session state.

| File | To | About |
|---|---|---|
| `2026-10-04-collabtext-devs-our-asks.md` | `collabtext` | Our requirements R1–R6 for a CRDT engine |
| `2026-10-04-collabtext-ask2-sequencing-and-probes.md` | `collabtext` | A stronger follow-up: sequencing, a publishable alpha, and our probe matrix |

**Do not act on these as if they were work.** They are correspondence. The state of
the engine decision is ADR 0005, and the work item it creates is T-301 in
[`../../TASKLIST.md`](../../TASKLIST.md).

When a reply arrives, it belongs in ADR 0005 rather than as a new file here — the
decision is what we maintain, not the correspondence.