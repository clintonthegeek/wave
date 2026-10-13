# wavecore — the six seams

This directory is the only thing the conversation model is allowed to be built
against. It contains the protocol's vocabulary, six interfaces, and trivial
implementation of each.

## The rule

> The conversation model may depend on `WaveTransport`, `Document`,
> `FederationAdapter`, `ConversationSource`, `AttachmentTransfer` and
> `ConversationSearch`, and on nothing else that has a
> behaviour.
>
> **If a change requires the conversation model or the GUI to name a transport,
> an engine or a store, the boundary is wrong. Fix the boundary. Do not work
> around it.**

That is `AGENTS.md`'s first non-negotiable rule, and the reason these six headers
exist at all rather than being written when the first real transport arrives. The
interfaces cost almost nothing now and a rewrite later.

## The six

| Header | The seam | Implements now | Next |
|---|---|---|---|
| `wave/WaveTransport.h` | operations and events in and out of the authoritative host | `LocalTransport` (Wave::Store) | `WebSocketTransport` (T-202), `XmppTransport` (T-705) |
| `wave/Document.h` | block content and positions within a block | `WholeDocumentDocument` | CRDT-backed (T-401) |
| `wave/FederationAdapter.h` | invalidation notices between providers | `LocalFederationAdapter` | XMPP (T-706) |
| `wave/ConversationSource.h` | what the GUI reads: the wave list, one open conversation, read state, and change notices (T-101, ADR 0007) | `StoreConversationSource` (Wave::Store) | a snapshot-backed source at stage 5 |
| `wave/AttachmentTransfer.h` | asynchronous bounded attachment upload/download under the authenticated conversation ACL (T-801, ADR 0021) | `LocalAttachmentTransfer` | `WebSocketTransport` |
| `wave/ConversationSearch.h` | actor-scoped current and historical search queries (T-802, ADR 0022) | `EventSearchIndex` (Wave::Store) | `WebSocketTransport` |

`ConversationFilter.h` sits beside the read side rather than being a seam: it is
the navigation filter rule, it takes and returns `ConversationSummary`, and it
holds the only implementation of "which waves are in my inbox".

`AttachmentTransfer` is separate from `WaveTransport`: canonical operations
carry typed digest references, while this capability carries bounded immutable
bytes. It never names a database, path or provider implementation.

Each header states, in its own doc comment, what may appear behind it and what
must not. Read those before adding a method.

## Rules the types enforce, so a review does not have to

- **A refusal cannot carry a reason.** `Refusal` has no public constructor, no
  detail field and one instance. §7.3 requires a refusal response to be
  byte-identical regardless of the reason; a comment is not a control, so the
  control is the type. `OperationOutcome` is a `std::variant`, so a transport
  physically cannot put a `QString` where the refusal goes.
- **`Position` is ours, not the engine's.** It has no constructor from any engine
  type, and its serialisation carries a version prefix that is our compatibility
  contract. ADR 0004 requires this adapter direction so collabtext's ignored bias
  and its silently-end-of-document anchors become bugs in code we own instead of
  corruption in a canonical event log.
- **Affinity is a required argument.** `anchorAt` cannot be called without saying
  which side of the offset the anchor sticks to.
- **`sort_key` cannot be constructed by a client.** `SortKey` has two named
  factories, neither of them "make me one" (§1.2).
- **`body_format` is a closed registry.** There is no way to name a format the
  spec does not define (§4.5.3).
- **The five headers do not include each other.** `tst_seam_independence` fails
  the required test suite if one of them ever does; they share `Types.h`,
  `Position.h`, `Operation.h` and `Refusal.h`, which are vocabulary and carry no
  behaviour. An implementation may include the interface it implements, and the
  guard knows that mapping explicitly rather than by pattern.
- **`ConversationSource` may not reach for storage.** It is the GUI's read side,
  and `EventStore` is one call away — which is exactly why the guard names that
  include separately: "the middle pane is a database view" is the specific failure
  ADR 0007 exists to prevent.
- **No order, no structure, no membership in `Document`.** Those live in the
  projection, because §4.7 is explicit that a move is a manifest event.

## Not in here, on purpose

- **The event log, replay engine or SQLite schema.** T-006 and T-002. `Event` is
  a value type with no storage behind it; nothing in wavecore derives an
  `event_id`, assigns a `seq`, or decides what is durable.
- **`LocalTransport`.** It arrives with T-006, because a local transport is
  defined by the store it commits to. A "local" transport holding its own buffer
  of events would be a second event log, and two event logs is the failure this
  project is about.
- **A conversation model.** Stage 1 composes these seams with a manifest read
  model exposing ordered block ids, behind `ConversationSource`. That manifest owns
  structure/order (ADR 0006); the GUI must never construct physical ordering keys,
  which is why `ConversationView` carries no `SortKey`.
- **Any store-backed source.** `StoreConversationSource` reads `wave.db` and
  `local.db`, and it lives in `wavestore` rather than here — this target links no SQL,
  which is what keeps the GUI from reaching a database handle even by accident. What
  belongs on this side is the *shape*: `ConversationSummary`, `ConversationView` and
  the `markRead` contract.

## Dependencies

`wavecore` links `Qt6::Core` and nothing else. No Widgets, no Sql, no Network, no
KXmlGui. A conversation model that links this target cannot reach a widget or a
socket even by accident.

## Evolution and local limits

ADR 0006 resolves the order ownership mismatch: Document is content-only; the
manifest/projection owns ordering. The current seam has no incremental edit/delta
API. Stage-4 T-406 must specify neutral capabilities, delta replay, compatibility
replacement and fallback reading before an engine is integrated. Unknown position
tokens remain intact and resolve as Stale; a version prefix does not prove that
engine encodings survive an upgrade. A token this adapter understands, whose
anchor node is gone, resolves as Detached and renders on the block. It is not
rewritten to null (ADR 0009).

LocalTransport currently submits synchronously to SQLite. Optimistic rendering
and asynchronous network delivery are still stage-2 work. Submission ids are
UUIDs, persisted unchanged for retry; final batch results are retained separately
from canonical events. Reconciliation never rolls back a host failure or applies
a conflicting inverse automatically.
