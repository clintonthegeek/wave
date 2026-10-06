# Stage 2 — the server, and the same UI in front of it

**Date:** 2026-10-05. **Binds:** ADR 0007 (the GUI reads through a source), ADR 0001 (one
conversation, one participant set), §9.2 of the spec. **Status:** in force.

The how for T-201 through T-206. Stage 1's gate passed on 2026-10-05 — all seven steps, one
window, offline, against a real `wave.db`, clean under AddressSanitizer. Read that transcript in
[`../decisions-archive.md`](../decisions-archive.md) before starting; two of the seven failures
in its first draft were the script's fault and that is instructive.

**Nothing about the model changes.** The operation set stays closed at 6–8. The canonical
encoding, the hash chain, the `ConversationSource` seam and the four interfaces are all as they
were. Stage 2 replaces *who writes* and *where the log lives*, and that is a large enough change
without also changing what a wave is.

## Gate

Two windows, one shared conversation, edits visible both ways.

## The one decision that shapes the rest

**The server owns the canonical log, and it is the same `EventStore`.**

`waveserver` links `Wave::Store` and writes the log that both clients replay. The client's
`wave.db` becomes a cache over that log, which is what `AGENTS.md` already says a snapshot is —
stage 1 simply had the client playing both roles.

The alternative was considered and rejected: a separate server-side storage layer. It looks
cleaner — the server never links code that also runs in a client — but it means two independent
implementations of the canonical encoding that must agree byte for byte, and a disagreement there
is a fork of the log rather than a bug report. Reusing the conformance-tested code means the
server cannot drift from the client's idea of what an event is, because it *is* that code.

## What a later task must not redo

- **Do not put the server in the shell.** `waveshell` still links `Wave::Core` only and must not
  link `Wave::Store`. A client that reaches a database handle has stopped being a client.
- **Do not let the client assign revisions.** T-203 makes the server the only writer of a
  revision; a client that increments one is a client that will eventually disagree.
- **Do not add a conversation table.** The registry is derived from the log's
  `conversation.create` events. A second table that can disagree with the log is the bug, not
  the feature.
- **Do not weaken a credential check to make a test pass.** §7.3's refusals carry no detail, and
  an auth failure is one of the places where "carry no detail" is also a security property.
- **`i18n()` does its own substitution.** Pass arguments in; never chain `QString::arg`.
- An assertion without a diagnosis is a bug. A new test must fail against the code it claims to fix.

## T-201 — Server skeleton and auth

Minimal service: users, sessions, conversation registry.

**New target `waveserver`** (C++20, Qt 6, links `Wave::Store`, `Qt6::Network`, `Qt6::Sql`,
system `libargon2`). Three pieces:

### `UserStore` — users and sessions, in their own database

`server.db`, separate from the log, and deliberately so. The log is append-only, hash-chained and
conformant; sessions expire and users change. Mixing mutable relational state into the same file
puts rows in a table `tst_eventlog` assumes is only ever appended to, and "reset all sessions" is
not the same operation as "reset the log".

- `user(address, display_name, password_hash, created_at, disabled)`.
- `session(token_hash, user_address, created_at, expires_at)`.

**Passwords are Argon2id** via the system `libargon2`, stored in its standard encoded form so the
parameters travel with the hash and can be raised later without invalidating anybody. Not
`QCryptographicHash`: that is a fast hash, which is the wrong tool for a guessable secret and is
the most common way a password store gets cracked.

**Session tokens are stored hashed, not verbatim.** The token is 32 bytes of `QRandomGenerator`
and travels once; the server keeps `SHA-256` of it, so a copy of `server.db` grants nothing. This
is the one place a fast hash is correct — there is nothing to guess, only to replay, and the
work factor would only make the server slow.

### `ConversationRegistry` — derived, not stored

`EventStore::conversations()` already answers "which conversations exist" by reading the log.
The registry wraps that and adds what a server needs per conversation: the committed sequence, and
whether this server hosts it. It holds no table of its own, and it says so in its header — a
registry that could be *added to* without an event in the log is a conversation that exists only
for the server.

### Login on the socket

There is no `QtHttpServer` on this machine and no HTTP endpoint is added for a skeleton. Login is
the first frame on the WebSocket that T-202 needs anyway:

```
→ {"type":"hello","user":"…","password":"…"}      (or a bearer token for a reconnect)
← {"type":"welcome","token":"…","expires_at":…}
← {"type":"refused"}                               // no detail, §7.3
```

One transport, no new dependency, and it is testable without an HTTP client in the loop.

**Done when:** a user can be created, a wrong password is refused and a right one is not, a
session token is issued and stored hashed, an expired token is refused, and the registry answers
for a conversation that exists and for one that does not — with no table that could disagree with
the log.
---

## Completion footer — T-201, 2026-10-05

**What happened.** As planned, with three things the plan did not foresee.

1. **The DDL splitter.** `open()` first split the schema on newlines and executed each line,
   which cannot survive a multi-line `CREATE TABLE … ) STRICT;` — every run failed with
   `incomplete input`. `LocalStore`'s header already warns that there is one multi-statement
   implementation on purpose, and I wrote a second one on the same afternoon. `Schema::applyDdl`
   is used now.
2. **A hand-rolled statement, then three test bugs.** Two unbound `?` placeholders, a purge test
   that aged out its own only session, and an age-out predicate that matched nothing. All three
   reported themselves as product defects; all three were the harness. This is now the pattern I
   expect: a red test in new code is more often the fixture than the code.
3. **`libargon2` was present, so there was no dependency question.** The plan's refusal-to-build
   branch stayed in `CMakeLists.txt` unexercised, which is the right place for it.

**What actually got built, at T-201.** `UserStore` and `ConversationRegistry`, plus a command
line that pokes both so the thing can be driven before it listens. 18 tests. Five mutations of
the security properties, all caught. The library was called `waveserverdb` here and is now
`waveserver` — see T-202's footer for the rename and why a `db` suffix stops being true the
moment a socket moves in.

**T-202 is now done too**, so the last paragraph of this footer is the interesting one:

**Not done, and not started:** no socket. T-202 adds `WebSocketTransport` *and* the server side
that speaks to it.

### T-202, 2026-10-05 — the frames above are eleven, and three things did not survive contact

The `hello`/`welcome`/`refused` shape above was right and became the closed frame set: six client
frames, five server frames. What changed:

- **A bare payload cannot cross the wire.** The plan did not say how an operation is encoded, and
  `decodePayload` is keyed by type — a `block.insert`'s canonical bytes do not say they are one.
  Each operation is `{type, payload}` now, the shape an event already used, with the canonical
  bytes inside a JSON **string** so `QJsonDocument` cannot re-encode them.
- **`rejectionReasonFromId` did not exist.** `rejectionReasonId` did, and a wire needs both
  directions. It refuses an unknown id rather than defaulting to `StaleRevision`, because a
  client told "stale revision" rolls the user's edit back.
- **The plan's `waveserverdb` is now `waveserver`,** and the executable is `wave-server`. The
  `db` suffix was honest for T-201 and stopped being true when a socket moved into the same
  library.

12 tests over a real localhost connection. The one the two-client case earned: **a delivery cursor
belongs to a peer.** One shared map meant the first subscriber consumed a conversation's history
and every later subscriber was told it was empty, and every one-client test passed.

Also worth carrying forward: `QVERIFY2`'s reason is evaluated even when the assertion **passes**,
because it is a function argument. `qPrintable(failure->reason)` inside
`QVERIFY2(!failure.has_value(), …)` aborts on the passing path. That one cost an `initTestCase`
crash before it cost anything else.

### T-203 — Server-side revision assignment

Monotonic revisions, assigned by the host and by nothing else.

**Most of this already works, which is not the same as most of this being settled.** The
projection increments `revision` on apply, `applyBatch` runs in a transaction, and the inversion
test already asserts `revision` never moves backwards. So the risk in T-203 is not a missing
increment; it is that stage 2's *shape* — several clients, one host — makes three properties
matter that stage 1 had no reason to care about, and nothing yet says they hold.

**A client cannot choose its revision, and that is structural.** §4.6's `ReplaceBody` payload
carries `block_id`, `body`, `body_format` and `expected_revision`. There is no field for the new
revision, so a client cannot supply one — not by mistake, not by extension, not by a future
field. A test pins the member set for that reason: adding `revision` to the payload would be a
protocol amendment, and the test is what makes it one loudly rather than quietly.

**`expected_revision` is a claim about the past, and a false one is a collision.** A client that
sends `expected_revision: 999` must be rejected, not accommodated. This is the property that
`revision` exists for, and nothing at stage 2 tests it directly.

**Concurrency is per block, not per conversation.** Two clients editing *different* blocks must
both succeed; two editing the *same* block must produce exactly one `Applied` and one
`Rejected(StaleRevision)`. The second is the mechanism T-205 will present to a user, so it has to
be right before there is a UI to be wrong in.

**Done when:** those four hold over a real socket with two logged-in clients, `seq` is unique
across them, and the revision counter is strictly increasing across an inversion rather than
merely non-decreasing.

#### What must not be done here

- **Do not make the client write to its own log and then reconcile.** Stage 1's client is the
  only writer, so it appends locally; stage 2's client must not. The client's local store becomes
  a cache filled from the host, and that boundary is T-204's work — T-203 states the rule so
  T-204 cannot quietly ignore it.
- **Do not turn a stale revision into a refusal.** A rejection implies the actor was entitled to
  the content (§7.3); a stale revision is a conflict about content the actor was already allowed
  to see. Making it a refusal would hide the conflict from the very person who has to resolve it.
- **Do not renumber, rewind, or "fix up" a revision.** §4.6 is a MUST NOT and the reason is
  stated in the spec: a revision that could move backwards lets two clients later mint the same
  revision for different content, which is the exact collision `expected_revision` detects.

---

### T-204, 2026-10-06 — the optimistic path, and the read model it needed

**What the task's title meant.** "Optimistic local application" was never about the pane: T-104
already rendered before the host answered, and `tst_shell` already covered a late refusal and a
late acceptance against a scripted transport. What was missing was the *combination* — a real
window, a real socket, a real server, and a real client store — because optimism is invisible in
either half alone. `tst_socket` had a socket and no window; `tst_shell` had a window and a
transport that answered on the spot.

**What had to be built to make that combination possible.** The client's read model could not stay
inside `LocalTransport`, because from stage 2 there is no `LocalTransport` in a client. So
`Wave::LogCache` now owns the connection and the projections, ingests through
`EventStore::ingestDelivered`, and emits `cacheAdvanced` after folding. `StoreConversationSource`
takes `LogCache *` + `WaveTransport *` and no longer names `LocalTransport` at all — which is the
leak `WaveTransport.h` warns about, patched at the seam while the read side went on naming one.

**The claim that cannot be asserted after the fact.** "The paragraph is on screen before the
server has heard of it" is asserted the only honest way: synthesise the gesture, do **not** turn
the event loop, inspect the pane synchronously. Then assert the host has not been told — not
"refused", not "rejected", but *not told*, which is the whole of §7.4. Then let the round trip
happen and assert the optimistic copy is withdrawn exactly once and the paragraph is not shown
twice.

**`ConversationWriter::Submission::Failed` did not exist, and that was a crash.** `judge()`
asserted on the fourth `OperationOutcome` alternative. Unreachable while every write was local and
synchronous; reachable from the first stage-2 client to lose its network, because
`WebSocketTransport` answers every offline batch with `Failed`. `Refused` was doing two jobs.

**Mutation pass: 7 mutations, 7 caught — and the first one survived.** Dropping the `event_id`
check in `ingestDelivered` left the test green, because the forged event's `history_hash` still
described the pre-substitution body and the chain check caught it instead. Several guards, one
assertion. The fix was to assert *which* guard refused it.

**Three fixture faults that read as product defects**, all in ONBOARDING's trap list and all
walked into: `QVERIFY2`'s reason evaluated on the passing path (segfaulted in a test whose subject
was a passing property); `QFile::copy` of a WAL database copying the schema and no rows; and
connecting the observers after the socket came online, so the wait timed out on a client that was
behaving perfectly.

**Found by T-204, filed as T-207.** `SocketServer::handleSubscribe` backfills without quoting a
history hash. A forked client re-downloads the whole conversation on every reconnect and discards
it. Fails closed, so not a disclosure — but silent and wasted bandwidth.

**Done 2026-10-06.** The stage-2 gate passed: two windows, one shared conversation, edits both
ways, against a real `wave.db`, driven twice and diffed. `tst_optimistic` was clean under
AddressSanitizer. The transcript and the reply-duplication bug it found are in the archive.
