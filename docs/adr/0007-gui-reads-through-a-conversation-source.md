# ADR 0007 — The GUI reads conversations through a source, not through storage

**Status:** accepted · **Date:** 2026-10-05 · **Task:** T-101
**Affects:** stage 1 GUI, `wavecore`, `wavestore`, T-102 through T-111
**Retains:** ADR 0001, ADR 0002, ADR 0004, ADR 0005, ADR 0006.

## Context

T-101 builds the three-pane shell: navigation and search left, conversation list
and inbox in the middle, the open conversation right. It is the first task that
puts widgets in front of conversation state, and it lands before any of it
exists — T-102 is the block model and local store, T-103 is reading and
rendering.

That ordering creates the risk the whole project is organised against. The
nearest store API is `EventStore::conversations()`, and it is one call. A shell
that takes a list of `ConversationId` and then reaches for a projection per
selected id works today, ships T-101, and has already made the wrong decision:
the middle pane would know it is reading SQLite.

Three specific pressures make that worse than it first looks.

**The list view is not an event-listener, and pretending otherwise invents a
second source of truth.** A conversation list is derived from every conversation
the local user participates in. It changes when a conversation is created,
renamed, has a participant added or removed, or receives events. If the list is
maintained by subscribing to one conversation's events, it misses every other
conversation. So the list needs a *notification of change* that is broader than
`operationsDelivered`, and inventing it inside a widget is how a cache with no
invalidation rule gets shipped.

**Unread is a derived fact and the derivation belongs in one place.** Wave's
unread marker does not mean "last message seen" — `wave-impetus.md` is explicit
that it means `last_seen_event_seq` against the conversation's high-water mark,
so that an edit to an old block or a participant change marks a conversation
unread too. T-110 implements it. If the shell computes `unread` from fields the
pane happens to have, then T-110 changes the shell, and stage 2's read state
arrives as a UI bug rather than as a protocol fact.

**Sort keys must not travel.** ADR 0006 gives the manifest ownership of
intra-thread order, and `SortKey` has no public constructor precisely so that
conversation-model code cannot invent one. The GUI must receive *ordered block
ids* and never a `sort_key`. A shell that read `BlockProjection` rows directly
would have a `SortKey` field in a struct one widget away from a `QTreeWidget`,
and `tst_seam_independence` would have nothing to say about it.

## Decision

- **`ConversationSource` is a fourth seam, in `wavecore`.** It is the read side:
  the list of conversations, one open conversation's manifest, and a change
  notification covering all of them. It is Qt Core only, like the other three,
  and `tst_seam_independence` is extended to guard it with the same allowlist.
- **The value it returns is `ConversationSummary` and `ConversationView`.** Both
  are read models carrying ordered block ids, titles, participants and an
  `unread` verdict. Neither carries a `SortKey`, a `BlockProjection`, a SQL type,
  or any transport/engine identity. `ConversationView` is a snapshot value, not
  a handle on live state, so a pane cannot mutate what it is rendering.
- **`unread` is computed behind the interface, not in the GUI.** The consumer
  asks; it does not work it out. `last_seen_event_seq` comparison against the
  conversation's `seq_high_water` is the definition, and it has exactly one
  implementation.
- **`T-101` ships `EmptyConversationSource`**, which reports no conversations
  and no change. It is the "intentionally stupid subsystem behind the same
  interface" the project's fourth load-bearing idea is about: T-102 replaces it
  with the store-backed one and the shell does not change.
- **The shell takes its source by constructor injection and holds a pointer, not
  ownership.** `main.cpp` owns the source and outlives the window, which keeps
  the widget layer free of construction policy and lets `tst_shell` drive a
  synthetic source through the same path the application uses.
- **The right pane renders `ConversationView` when one is set and an honest
  empty state otherwise.** It does not render blocks: block rendering is T-103,
  and T-101's brief is "read-only over empty state". The empty state names what
  is missing rather than showing a mock conversation, because a mock is
  indistinguishable from progress and this repo has been burned by that before.

## Consequences

T-101 can be built and tested against nothing, and its tests exercise the real
wiring: a synthetic `ConversationSource` proves selection, search and
inbox-filtering work before a single event exists. T-102 gains one class to write
(`StoreConversationSource`) rather than a shell to rewrite, and the GUI's
dependency on storage is unnameable from a widget.

The seam count is now four. That is a real cost: every boundary is somewhere a
thing can be got wrong, and a reviewer must check four. It is accepted because
three of the four (transport, document, federation) cannot answer "what
conversations exist and which are unread" — asking the transport for a list
would mean asking the network a question whose answer is local state, which is
the transport leaking upward in its most tempting form.

- **T-102 amends one thing.** `markRead` was added to the interface rather than
  left to a later task. `unread` is already computed behind this interface by the
  decision above, so a consumer that could ask "is this unread" but not say "I have
  read it" would have to be handed the cursor — and a widget holding
  `last_seen_event_seq` is precisely how read state ends up computed in a pane. The
  cursor is the other half of the same fact, so it belongs on the same interface.

An alternative was considered and rejected: **let the list be a projection over
one conversation at a time, and rebuild it from `LocalTransport`'s delivery
signals.** It has no invalidation rule for conversations the user is not
subscribed to, it puts a cache with no owner in the widget layer, and it makes
unread a UI computation. It fails on the same two problems the interface exists
to solve, and it would have to be undone at stage 2 when a second client can
change a conversation this one is not watching.

## Alternatives rejected

- **Widgets take `EventStore` / `LocalTransport` directly.** Available today,
  zero new code, and it makes the middle pane a database view. This is the
  failure mode every other rule in `AGENTS.md` exists to prevent, and it is
  cheapest to reject while the consumer list is one widget.
- **Extend `WaveTransport` with `listConversations()`.** It would make the
  transport answer a question about local state, which on stage 2 means either a
  server round-trip to learn what is already on disk, or a transport that is
  partly a cache. Either way the seam stops being a seam.
- **Defer the interface; build T-101 against a hard-coded empty list.** Cheapest
  today and guarantees a rewrite of all three panes at T-102, at exactly the
  point where the shell is hardest to change because it has users.