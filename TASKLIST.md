# TASKLIST

The work queue. Flat, ordered, one line per task. Status lives here and nowhere
else — no other file records what is done.

**Conventions**

- `[ ]` open · `[~]` in progress (claim it, put your name in the PR description)
  · `[x]` done and merged
- **Never delete a task.** Mark it `[x]`, or `[-]` cancelled with a one-line
  reason. The history is the point.
- One task per commit where practical. If a task needs a design decision first,
  that decision is an ADR in `docs/adr/` **before** the first line of code.
- A task is done when its **Done when** clause is objectively true — usually a
  command that runs and a thing you can click.
- If a task turns out to be wrong, do not silently skip it. Add a note under it
  and file the replacement.

**Source of truth for ordering:** `ROADMAP.md`. If this list and the roadmap
disagree, the roadmap is right; fix this file.

---

## Stage 0 — Wave 0.1: protocol and schema

- [~] **T-001 — Draft the Wave 0.1 operation set.**
  6–8 operation types in `docs/specs/0001-wave-0.1-protocol.md`. Starting set:
  `CreateConversation`, `AddParticipant`, `RemoveParticipant`, `RenameConversation`,
  `CreateBlock`, `ReplaceBody`, `DeleteBlock`, `AttachBlock` (reply anchoring).
  For **each** operation state: preconditions, effect, **invertibility**, replay
  semantics, and the sequence numbers it depends on.
  *Done when:* a reader could implement both a client and a server from the doc
  without asking a question it does not answer, and every operation has an
  explicit invertibility verdict.
  *Blocks:* T-002, T-003, and all of stage 1.

- [~] **T-002 — Design the SQLite schema.**
  `docs/specs/0002-wave-0.1-sqlite-schema.md`. Tables for conversations,
  participants, events (append-only), blocks, anchors, and read state. Constraints
  and indexes called out. The event log must be sufficient to reconstruct visible
  state, with snapshots as an optimisation — not the source of truth.
  *Done when:* DDL plus a written statement of which columns are provisional and
  which migration each one implies later (CRDT at stage 4, federation at stage 7).

- [~] **T-003 — Write the interfaces that must not change.**
  `WaveTransport`, `Document`, `FederationAdapter` — headers plus a paragraph each
  on what may and may not appear behind them. `LocalTransport` and a trivial local
  `Document` as the only implementations.
  *Done when:* the conversation-model code can be written against these headers
  without naming a transport, and stage 1 compiles against them.
  *Why it matters:* the transport leaking upward is the failure mode ADR 0002
  exists to prevent. Cheap now, a rewrite later.

- [x] **T-004 — State the evolution path explicitly.**
  `docs/specs/0003-wave-0.1-evolution-path.md` — operation by operation, what
  changes when CRDT deltas arrive at stage 4 and XMPP federation at stage 7, with
  the data-model breaks that must *not* happen, plus the seven-question audit the
  stage-gate review runs.
  *Done when:* a reviewer can point at each later stage and say which stage-0
  decision constrains it. **Done 2026-10-04.** Note it also fixed a dangling link:
  the protocol spec referenced this file before it existed.

- [~] **T-005 — Scaffold the Qt project.**
  CMake presets (`dev`, `release`), C++20, Qt 6.11, KDE Frameworks 6, `AGENTS.md`
  conventions honoured: `i18n()` for user-visible strings, `QIcon::fromTheme()`
  for icons, `KStandardAction` where applicable. Dev builds isolated by config/data
  dir and `[Dev]` window title.
  *Done when:* `cmake --preset dev && cmake --build --preset dev -j 10` builds an
  empty window.

- [~] **T-006 — Seed the event log and replay engine.**
  Append-only event store, monotonic sequence assignment, and `replayTo(seq)`.
  Snapshots as a cache over replay, not a replacement for it.
  *Done when:* a test writes N events, replays to each `k ≤ N`, and asserts the
  reconstructed state matches the state at the moment event `k` was applied.

- [~] **T-007 — Make the rest of the reference corpus digestible.**
  Distil `reference/wave-specs/convspec.rst`, `wavespec.rst`,
  `client-server-protocol.rst` and the XMPP XEPs into
  `docs/reference-notes/`. `wave-model.md` and `why-not-ot.md` are done; these are
  not. Each note is a digest with our terms marked, not a summary.
  *Done when:* an agent can read the note instead of the 44 KB source and still
  build the right thing.

## Stage 1 — The fake Wave

- [ ] **T-101 — Three-pane shell.**
  Navigation/search left, conversation list and inbox middle, open conversation
  right. Read-only over empty state.
- [ ] **T-102 — Block model and local store.**
  Conversations, participants, blocks, anchors, read state — T-002's schema, with
  all writes going through the event log.
- [ ] **T-103 — Read and render a conversation.**
  Manifest-plus-blocks rendering. Nesting replies as DOM is forbidden as the
  canonical shape; it may be a *rendering* of structure read from the event log.
- [ ] **T-104 — Create a contribution.**
  Append a block at the end of the root thread.
- [ ] **T-105 — Edit an existing block.**
  Click any block, edit it. `ReplaceBody(expected_revision, body)`.
- [ ] **T-106 — Inline replies anchored to block ids.**
  Insert a reply attached to a specific block — never a character offset.
  *Done when:* inserting text before the anchor block does not detach the reply.
- [ ] **T-107 — Delete a block, softly.**
  Deletion leaves the block's identity intact so anchored replies survive. Mirrors
  Wave's `<blip deleted="true">`.
- [ ] **T-108 — Participant management.**
  Add and remove participants as logged events.
- [ ] **T-109 — Playback slider.**
  Crude: a slider from 0 to current sequence. Moving it replays to N and renders
  the result. Semantic playback is stage 8.
- [ ] **T-110 — Read state as `last_seen_event_seq`.**
  Per user, per conversation. An edit or a participant change marks a
  conversation unread just as a new contribution does.
  *Done when:* editing an old block while a conversation is open bumps it unread
  for another user.
- [ ] **T-111 — Rename a conversation.**
  Trivial, and it is the cheapest possible proof that non-message activity counts.

**Stage 1 gate:** alone and offline, it feels like Wave.

## Stage 2 — Actual chat, same UI

- [ ] **T-201 — Server skeleton and auth.**
  Minimal service: users, sessions, conversation registry.
- [ ] **T-202 — `WebSocketTransport`.**
  Second implementation of T-003's interface. If this task requires touching the
  conversation model, the interface is wrong — fix T-003 first.
- [ ] **T-203 — Server-side revision assignment.**
  Monotonic revisions per conversation, single writer.
- [ ] **T-204 — Optimistic local application.**
  Local edits render immediately and send immediately. Never block the UI on the
  server.
- [ ] **T-205 — Conflict handling.**
  Stale `expected_revision` → reject and reload, or show the conflict. Crude is
  fine. Notifying the user is not optional.
- [ ] **T-206 — Server-side ACL enforcement.**
  A user not in the participant set receives nothing. This is the first place the
  security property is actually testable — see T-601.

**Stage 2 gate:** two users, one shared conversation, edits both ways.

## Stage 3 — Live typing illusion

- [ ] **T-301 — Ephemeral `draft-preview` transport.**
  50–150 ms throttle. Never persisted, never in the event log, never counted
  toward read state.
- [ ] **T-302 — Remote draft rendering.**
  Provisional text and cursor painted with the editor's name beside it.
- [ ] **T-303 — Commit on pause.**
  Pause or blur produces one ordinary durable edit event.
- [ ] **T-304 — Evaluate collabtext against the block model.**
  Do this **now**, not at stage 4: can `Buffer` + `IdList` carry blocks,
  per-block attributes and block-id anchors? Write the verdict into ADR 0003 and
  fall back to Yjs behind `Document` if the answer is no.
  *Done when:* ADR 0003 has a dated verdict with evidence.

**Stage 3 gate:** you can watch someone type in someone else's document.

## Stage 4 — CRDT

- [ ] **T-401 — `Document` backed by `collabtext`.**
  `Blip.body` becomes a shared document. `ReplaceBody` becomes a compatibility
  operation applied through the CRDT.
- [ ] **T-402 — Block order as `IdList`.**
- [ ] **T-403 — Block text as `Buffer`.**
- [ ] **T-404 — Anchors upgrade to relative positions.**
  Block-id anchors resolve locally. No server round-trip, unlike Wave's
  offset-plus-version anchoring.
- [ ] **T-405 — Concurrent-edit tests.**
  Two clients, same block, simultaneous edits — both survive, in both orders.

**Stage 4 gate:** simultaneous edits to one paragraph both land.

## Stage 5 — Local-first

- [ ] **T-501 — Snapshot cache.**
  Complete conversation snapshots locally. A cache over replay, never a source of
  truth.
- [ ] **T-502 — Outgoing operation queue.**
- [ ] **T-503 — Reconnect and merge.**
- [ ] **T-504 — Offline read.**
  Opening a conversation never touches the network.
- [ ] **T-505 — Interruption tests.**
  Kill the network mid-edit, reconnect, assert no lost writes.

## Stage 6 — Sub-conversations

- [ ] **T-601 — `SubConversation` as its own ACL-protected object.**
  Not a hidden block. Anchored into the parent, own participant set, own event log.
  The server must never transmit content to a non-participant.
  *Done when:* a test asserts a non-participant's wire traffic contains no bytes
  of the sub-conversation — not that the client merely failed to render it.
- [ ] **T-602 — Anchor rendering in the parent.**
- [ ] **T-603 — Participant-set divergence.**
  Parent and sub-conversation participants differ legitimately.

## Stage 7 — Federation

- [ ] **T-701 — `uuid@host` conversation ids.**
- [ ] **T-702 — Home provider authority.**
  Authoritative for membership and durable history.
- [ ] **T-703 — XMPP identity, discovery, presence, invitations.**
- [ ] **T-704 — Invalidation notices.**
  A message carrying only conversation id and version. The receiver then asks for
  events after the version it holds. **No persistence or concurrency protocol is
  squeezed into XMPP stanzas.**
- [ ] **T-705 — `XmppTransport`.**
  Third implementation of T-003. If it needs conversation-model changes, the
  boundary is wrong.
- [ ] **T-706 — Cross-provider replication.**
- [ ] **T-707 — Revisit Matrix.**
  Only if project philosophy shifts toward shortest-path-to-federated-deployment.
  Requires a new ADR superseding 0002. Do not do this casually.

## Stage 8 — The extravagant things

- [ ] **T-801 — Attachments as typed document nodes.**
- [ ] **T-802 — Search over reconstructed state and event history.**
- [ ] **T-803 — Robots as authorised participants.**
- [ ] **T-804 — Gadgets as typed embedded documents.**
- [ ] **T-805 — Semantic playback.**
  "Next edit", "next contribution", "next participant change".

---

## Housekeeping

- [x] **T-901 — Register the repo.**
  Done 2026-10-04: `~/dev/bootstrap-laptop.sh`, `~/dev/laptop-setup.md`, both
  copied to `~/Sync/`. Private repo `github.com/clintonthegeek/wave`, SSH remote.
- [ ] **T-902 — First dogfood session.**
  Run the stage-1 prototype, use it for real work, write up what was wrong.
- [ ] **T-903 — Keep `docs/PROJECT-STATE.md` under ~30 lines.**
  When it regrows, the discipline has slipped.