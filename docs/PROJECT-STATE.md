# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file. It says "~30 lines" and
has never been that — see § Trim at the bottom, which is the one thing here I have not done.

## Current focus

**Stage 3 is open; T-303 remains next.** T-302 relays an unwritten draft preview,
but remote painting and pause-commit are still outstanding. A 2026-10-10
collabtext appraisal and T-406 integration plan now spell out the stage-4 gates;
they do not select an engine or skip the stage-3 gate. 13/13 ctest is the last
recorded Wave snapshot, not a new test run.

## Decisions in force

- ADR 0001 one conversation/participant set. 0002 XMPP routing, no MUC. 0005/0006 CRDT not OT.
  0007 the GUI reads through `ConversationSource`. 0008 the open wave is a document; Inbox is
  archive; playback is a source read.
- **The server owns the canonical log, and it is the same `EventStore`.** The client's `wave.db`
  becomes a cache. Two implementations of the canonical encoding would have to agree byte for
  byte, and a disagreement there is a fork of the log, not a bug report.
- **`server.db` is not `wave.db` and not `LocalStore`.** The log is append-only and hash-chained;
  credentials are the opposite of disposable, which is exactly what `local.db` is.
- **The conversation registry is derived, not stored.** A table that can be populated without an
  event in the log permits a conversation that exists for the server and nobody else.
- **The wire carries canonical bytes verbatim and checks them on receipt** — recompute `event_id`
  on arrival and refuse on mismatch. A wire format that exists twice is a wire format that will
  differ.
- **§3.1 is enforced on the socket's read path as well as in the store.** `EventStore::actorMayRead`
  is the predicate: a current member (`left_seq` unset), whatever the role. `handleRequest` asks
  it before the history-hash check, so a mismatch frame cannot leak the host's hash.
  `handleSubscribe` uses the same answer for "not held" and "not a member". A peer who is removed
  is dropped from delivery and sent nothing further. Writes were already refused by
  `HostValidator::mayWriteBlocks`.
- **Passwords are Argon2id** (system `libargon2`, parameters embedded in the hash); **session
  tokens are stored as `SHA-256`** — nothing about 32 random bytes is guessable, only replayable.
- **Revisions are the host's and a client cannot choose one.** §4.6's payload has no field for it;
  the conflict unit is the block, so two people on two paragraphs both succeed.
- **`WaveTransport` answers by signal, not by return value.** The socket server routes a
  `Resolved` back by `batchId` because of that.
- **Inbox is `archived`, unread is a comparison.** Independent. Opening writes nothing; only Done
  writes read state.
- **`participants` is membership, not roles.** The face strip is handed a capability list, so it
  offers Remove on the last owner on purpose and §3.1 refuses.
- **Join order, not hash order** — from the log's `joined_seq`. Qt randomises `qHash`'s seed per
  process, so hash order reshuffled the face strip on every launch.
- **A historical view is the same view, cut.** `lastActivity` is the cut, `headActivity` is the
  head; equal means at the head, so that is a fact in the value and not a flag. The cut is
  `min(upTo, visible_seq)`.
- **A digest is the newest event the actor may see**, with the per-conversation ceiling bound in
  `StoreConversationSource`. `visible_seq` is per conversation, not per actor.
- **The client's read model is a `LogCache`, and it is not a transport.** It owns the connection
  and the projections, ingests through `EventStore::ingestDelivered`, and emits `cacheAdvanced`
  *after* folding. `StoreConversationSource` takes `LogCache *` + `WaveTransport *` and names
  neither `LocalTransport` nor `EventStore`. `LocalTransport` folds through a shared cache and
  keeps `projectionFor()`/`connection()` as forwards, so no stage-1 call site changed.
- **`cacheAdvanced` is emitted after the fold, and that is structural.** Two listeners on one
  signal run in connection order, so a source that re-read on `operationsDelivered` would
  sometimes be handed the read model *before* the fold that invalidated it — intermittently, and
  the symptom would read as a rendering fault.
- **`LogCache` seeds its watch list lazily, on the first `catchUp()`.** Seeding in the
  constructor reads a store that is not open yet (`LogCache` is a member of whatever owns it,
  constructed before `EventStore::open()` runs), so it yields nothing and a restarted client
  shows a permanently stale wave with nothing to prompt a refresh.
- **A late answer withdraws every optimistic copy, replies included.** `onSubmissionResolved`
  used to return when `m_pending` was empty, so an accepted reply stayed on the sender's screen
  beside the committed one. `pendingCount()` counts replies for the same reason.
- **`wave-server listen [port]` is the host a second process can reach.** `SocketServer` has
  listened since T-202; the executable only grew the verb when the gate needed two real clients.
  It prints `listening <port>` and then runs.
- **`ConversationWriter::Submission::Failed` exists, and `judge()` handles it.** It used to
  `Q_ASSERT_X` on the fourth `OperationOutcome` alternative and abort the process — reachable
  from the first stage-2 client to lose its network, because `WebSocketTransport` answers every
  offline batch with `Failed`. `Refused` was quietly doing two jobs: §7.3's authorisation refusal
  and "the host erred, retry is meaningful", which a UI phrases very differently.
- **A session is told its membership, and a subscribe quotes §9.1.** `membership` is ids
  only, sent when the session starts and when the set changes. The subscribe frame carries
  the same hash a request does. A mismatch subscribes nothing and delivers nothing. The
  list is which logs to ask for. It is not a second membership record.
- **Snapshot a `wave.db` with `VACUUM INTO`, never `QFile::copy`.** `EventStore::open` sets
  `journal_mode = WAL`, so a copy taken while the host holds the file open is a copy of the
  *schema*: 4096 bytes, no rows in `event`. A fixture fault that read, for a moment, like a
  product defect.
- **In an asynchronous test, connect the observers before the socket.** `LogCache::catchUp()`
  runs on `connectionStateChanged(Online)`, which fires *inside* `connectToHost()`, so the
  request and the host's answer are both done before `comeOnline()` returns. A `connect(...)`
  written after it misses them and the wait times out on a client that is behaving perfectly.

## Carry forward

Traps are in [ONBOARDING.md](ONBOARDING.md) § Traps — **read that section before touching a
layout, a test's timing, or a SQLite write.** The ones below are not in there.

- **A gap in `seq` is refused by `ingestDelivered`, and T-206 does not produce one.** Membership
  is the whole conversation or nothing. A current member is sent every event in order. A
  non-member is sent none. §2 still allows a gap for a finer filter; this host does not apply
  one, because an event after a hole cannot be chained onto anything the cache holds.
- **`QString()` is null and `QString("")` is empty; Qt binds the first as SQL NULL.** Two
  `TEXT NOT NULL` columns dropped their writes for eight tasks, *after* the log had accepted the
  event, so the caller was told it had committed. Use `Bind.h::bindText`.
- **`CREATE TABLE IF NOT EXISTS` is not a migration.** It does not add a column to an existing
  table — verified, not assumed. `LocalStore::open` gates on `user_version` and `ALTER`s, and a
  newer `local.db` is refused rather than downgraded, because a cursor cannot be un-moved.
- **SQLite's `ON CONFLICT ... WHERE` filters the whole update, not one assignment.** Copying
  `markSeen`'s monotonic guard into `markDone` silently discarded the archive too.
- **`visible_seq` goes into `LocalStore::isUnreadIn`** — what an actor may see is an ACL fact, not
  a `local.db` fact. The socket now uses the same membership predicate. The widget still does not.
- **Drive the real window, and run it twice.** Five defects in a row were found only against a
  real `wave.db`. No suite checks this on itself.
- Startup replay is the correctness baseline; verified-cache optimisation is later.
- `WAVE_ACTOR` supplies the local identity; the program exits without it.

## Trim

This file says "~30 lines" and is not that, because every session appends a lesson to it and the
lessons are real. The duplication with ONBOARDING § Traps was removed on 2026-10-05; what remains
is unique. Cutting further means deleting lessons somebody earned, which is a call for whoever
reads this next, not one to make silently.
