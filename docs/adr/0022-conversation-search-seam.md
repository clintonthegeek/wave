# ADR 0022 — Search uses a separate actor-scoped read seam

**Status:** Accepted · **Date:** 2026-10-13 · **Task:** T-802
**Binding contract:** [Stage-8 spec 0005 §4](../specs/0005-stage8-typed-extensions.md#4-t-802--search)

## Context

T-802 searches current conversation titles and typed body text, plus historical
body states reconstructed from accepted events. Search must apply current ACLs
before returning any identifier, snippet, field, or continuation cursor. The
existing `ConversationSource` reads one conversation or its list; the
conversation-list search box only narrows those rows by title and participant.
The shell cannot link `Wave::Store`, and `WaveTransport` carries writes and
conversation synchronization rather than arbitrary read queries.

Adding a search engine, SQLite handle, provider client, or search-specific
branch to `ConversationSource` would violate ADR 0007's boundary. Adding search
methods to `WaveTransport` would couple a general write seam to a feature read
model.

## Decision

- Add a standalone `ConversationSearch` capability in `Wave::Core`, with
  actor-scoped request/result value types and an asynchronous query callback.
- A caller binds its actor when creating the implementation. The actor is not
  part of the query payload; a remote host derives it from the authenticated
  session.
- `EventSearchIndex` in `Wave::Store` implements the capability. It maintains
  a disposable derived index, incrementally catches up from verified canonical
  events, and can discard/rebuild its full state from those events.
- `WebSocketTransport` implements the same capability through dedicated
  protocol frames. The server searches with the authenticated peer actor and
  never accepts an actor selector from the client.
- The shell consumes only `ConversationSearch`; it does not name the index,
  SQL, transport, or provider. Conversation list filtering remains distinct from
  cross-conversation content search.
- Search authorization is recomputed for each query and before serializing a
  page. Cursors bind the actor's current readable-conversation set; they are
  rejected when that set changes.

## Consequences

- Core gains a sixth seam. It links `Qt6::Core` only and shares no header with
  `ConversationSource` or `WaveTransport` beyond common value types.
- Search can be local or remote without changing the view model. The index may
  be deleted at any time and rebuilt from canonical logs.
- A query sees one committed frontier. It never searches optimistic local
  overlays or content the actor cannot currently read.

## Alternatives rejected

- **Put search on `ConversationSource`.** It would make one-conversation reads
  carry a separate cross-conversation capability and invite storage details into
  the wrong seam.
- **Put search on `WaveTransport`.** Search does not submit operations or
  synchronize accepted conversation state; transport is not a generic RPC
  escape hatch.
- **Let the GUI query `EventStore`.** `waveshell` deliberately cannot link
  `Wave::Store`; that dependency boundary is part of the product.
