# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**Stage 2, first task done.** T-201 added `waveserver`: users, Argon2id hashes, sessions in
their own `server.db`, and a conversation registry with **no table behind it**. It links
`Wave::Store` — the server now owns the canonical log and writes the same `EventStore` the
client replays. **Next: T-202**, the WebSocket transport.
T-203 is done: revisions are assigned by the host and a client cannot choose one; two clients
editing one block produce one winner and one told loser, and two clients editing different blocks
both succeed. **Next: T-204**, optimistic local application — and note the open §3.1 hole on the
socket's read path above, which T-206 owns.
12/12 ctest (socket 15, wire 45, server 18, event-log 47, shell 170, store-source 61, foundation
31, seams 13, mainwindow 6); dev and release both build.

## Decisions in force

- ADR 0001 one conversation/participant set. ADR 0002 XMPP routing, no MUC model.
- ADR 0005/0006 CRDT not OT; manifest owns order; `Document` owns content and within-block
  positions; retries retain final results; deltas need replay gates.
- ADR 0007 the GUI reads through `ConversationSource`, never storage; `unread` and
  `markRead` live behind that interface.
- ADR 0008 the open wave is a document. Inbox is archive. Playback is a source read.
- **The server owns the canonical log, and it is the same `EventStore`.** The client's
  `wave.db` becomes a cache over it. Two implementations of the canonical encoding would have
  to agree byte for byte, and a disagreement there is a fork of the log, not a bug report.
- **`server.db` is not `wave.db` and not `LocalStore`.** Sessions expire and users get
  disabled; the log is append-only and hash-chained. And credentials are the opposite of
  disposable — `local.db` is deliberately disposable, which is why reusing it would invite
  exactly the reasoning that produced `CREATE TABLE IF NOT EXISTS` as a migration.
- **The registry is derived, not stored.** A table that can be populated without an event in
  the log permits a conversation that exists for the server and nobody else.
- **The wire carries canonical bytes and checks them on receipt.** An operation or event travels
  as the exact bytes `Canonical::payloadBytes` produced, inside a JSON string, and the receiver
  recomputes `event_id` and refuses the frame on a mismatch. A wire format that exists twice is a
  wire format that will differ.
- **§3.1 is enforced in the store and NOT on the socket's read path.** `visibleSeqFor` answers
  "not visible" for a non-member and `HostValidator::mayWriteBlocks` refuses one, so writes are
  refused today. `SocketServer::handleRequest` and `handleSubscribe` check **hosting only**, so
  an authenticated non-member can pull any conversation this server holds. **That is T-206 and
  it is a live disclosure**, not a theoretical one. Do not read T-202 as having closed §3.1.
- **`WaveTransport` reports outcomes by signal, not by return value.** The socket server routes a
  `Resolved` back by `batchId` for that reason; a server that reached for a return value would be
  the one implementation of the seam that does not believe it.
- **Passwords are Argon2id** (system `libargon2`), parameters embedded in the hash so the cost
  can be raised later. **Session tokens are stored as `SHA-256`** — there is nothing to guess
  about 32 random bytes, only to replay, so a work factor would only make the server slow.
- **Inbox is `archived`, unread is a comparison.** Independent: a filed wave can be unread
  again, a read wave need not be filed. Opening writes nothing; only Done writes read state.
- **`participants` is membership, not roles.** `ParticipantBar` is handed addresses and a
  client-side capability list, never a role. So it offers Remove on the last owner on purpose,
  §3.1 refuses, and the pane reports it — a widget that knows who is an owner would start
  deciding what to offer, and that is a client's opinion about authorisation.
- **A participant list has an order: join order**, from the log's `joined_seq`. It used to be
  hash order, whose seed Qt randomises per process, so the face strip reshuffled every launch.
- **A historical view is the same view, cut.** `lastActivity` is where this view is cut,
  `headActivity` is where the conversation has got to; equal means at the head, so that is a
  fact in the value rather than a flag to keep true. The cut is `min(upTo, visible_seq)` and
  the live fast path is taken only when the projection frontier equals the actor's ceiling.
  The first version folded to raw `upTo` and disclosed a private paragraph — the worst
  defect so far, and the mutation pass found it rather than the tests I wrote.
- **A digest is the newest event the actor may see**, with the per-conversation ceiling bound in
  `StoreConversationSource`. `visible_seq` is per conversation, not per actor.

## Carry forward

- **Drive the real window; the suite will not tell you.** Five defects in a row were found only
  against a real `wave.db`, and one only by *running it twice and diffing* — the face strip came
  back `clinton, sam` and then `sam, clinton`, because the read side iterated a hash map whose
  seed Qt randomises per process. No suite checks that on itself. Traps are in
  [ONBOARDING.md](ONBOARDING.md) § Traps — read that section before touching a layout.
- **A value being right is not the same as it being drawn.** A test asserting a row *knows* the
  actor's colour cannot see a delegate that paints the base text colour; an unshown window puts
  every child at (0, 0), so measuring early compares zeroes. When the claim is about the screen,
  paint into an image and scan the pixels.
- **Reproduce a defect before reporting it, and check a new test fails without the fix.** Assert
  the mutation *applied* first: a `sed` matching nothing, a mutation aimed at the wrong binary, or
  one site out of several identical guards has each reported itself as "the test cannot detect
  this". It also keeps finding dead code whose comments claim it is load-bearing.
- **`QVERIFY2`'s reason is evaluated even when the assertion passes.** It is a function argument.
  `QVERIFY2(!failure.has_value(), qPrintable(failure->reason))` aborts on the *passing* path.
  Compute the message into a local first, guarded by `has_value()`.
- **A wait that is already true at t=0 is not a wait.** "Wait until the client is Offline" passed
  instantly, before the server had seen the bad token. Assert it *never* becomes Online.
- **Use `Schema::applyDdl`; never split DDL on newlines.** T-201's first version did, and
  could not survive a multi-line `CREATE TABLE … ) STRICT;` — every run failed with "incomplete
  input". `LocalStore` already says why there is one implementation, and I wrote the second
  one on the same afternoon.
- **Never range-for over an accessor that returns by value.** `ConversationPane::conversation()`
  hands back `std::optional<ConversationView>` *by value*, and iterating
  `pane->conversation()->participants` binds iterators into a temporary destroyed before the first
  iteration. It read freed stack and corrupted the heap; the abort surfaced inside an unrelated
  `malloc` two steps later and only ASan named it. Hold it in a local.
- **A sleep is a bet about the machine, and `processEvents` is not an event loop.** A 20 ms
  `qWait` for a 5 ms timer failed intermittently; drive the timer from a `QEventLoop` and assert
  on the condition with `QTRY_VERIFY_WITH_TIMEOUT`, then assert *what was asked for* rather than
  how long it took.
- **Restoring a file is not rebuilding it.** The mutation script restored its last mutation and
  left the object files, so ctest reported three failures that were not in the tree.
- **`QString()` is null and `QString("")` is empty; Qt binds the first as SQL NULL.** Two
  `TEXT NOT NULL DEFAULT ''` columns dropped their writes for eight tasks, *after* the log had
  accepted the event, so the caller was told it had committed. Use `Bind.h::bindText`.
- **`CREATE TABLE IF NOT EXISTS` is not a migration.** It does not add a column to an existing
  table — verified, not assumed. `LocalStore::open` gates on `user_version` and `ALTER`s; a
  newer `local.db` is refused, never downgraded, because a cursor cannot be un-moved.
- **SQLite's `ON CONFLICT ... WHERE` filters the whole update, not one assignment.** Copying
  `markSeen`'s monotonic guard into `markDone` silently discarded the archive too.
- **A test that counts widgets by object name is vacuous once one is renamed.** A T-108 test
  counted `participantRemoveButton` children and found zero — also what it finds when the
  affordance is gone. Assert through the widget's own answer.
- `WAVE_ACTOR` supplies the local identity; the program exits without it (T-201 removes it).
- `waveshell` must not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` goes into `LocalStore::isUnreadIn` — what an actor may see is an ACL fact,
  not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own substitution: pass arguments into it, never chain `QString::arg`.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Every assertion needs a diagnosis. Counts measure coverage, not unbuilt features.
