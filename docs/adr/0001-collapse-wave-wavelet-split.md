# ADR 0001 — Collapse the wave/wavelet split at stage 0

**Status:** accepted · **Date:** 2026-10-04 · **Affects:** stages 0–6

## Context

Wave nests `wave → wavelet → document`. A wave holds a set of wavelets; each
wavelet has its own participant list and its own host provider. The nesting earns
its keep in exactly two places: per-user data (read/unread state lives in a
single-participant wavelet), and private replies (a wavelet with a restricted
participant list). Everything else is one wavelet.

Reproducing the split at stage 0 means the prototype's simplest object is already
a two-level aggregate with a distributed identity and a hosting relationship —
before we have a UI, a sync protocol, or a schema. `wave-impetus.md` explicitly
argues against this ("I would not initially reproduce Wave's full
wave/wavelet/document machinery").

## Decision

Stage 0–5 have a single-level `Conversation` object **[ours]**: id, host, title,
participant set, documents, monotonic version.

The two features that motivated the nesting are not lost, they are deferred:

- **Read state** becomes a column, `(user_id, conversation_id) →
  last_seen_event_seq`. Arguably a better fit than Wave's user-data wavelet,
  which was awkward enough that Wave had to special-case it as unfederated.
- **Private replies** become a real second-level object at stage 6, where we
  introduce `SubConversation` as a sub-conversation with its own ACL, anchored
  into its parent. That is the wavelet idea arriving on purpose.

## Consequences

- The stage-1 schema has one object, not two. Lower risk, and it is honest about
  what we know.
- Stage 6 is a genuine structural change, not a rename. Budget it as such.
- `Conversation.id` is still `uuid@host`-shaped from day one, so introducing a
  host relationship later is a schema addition and not an id migration.
- **When stage 6 lands, resist the temptation to also introduce wave-level
  grouping.** Only add a level if a real use case needs it.

## Alternatives rejected

- **Reproduce Wave's hierarchy from the start.** Maximum fidelity, maximum
  upfront cost, and the extra level is inert until stage 6.
- **Nest private replies as ordinary replies with a hidden flag.** Rejected on
  security grounds: the flag would have to be enforced by the client, and
  `wave-impetus.md` is explicit that the server must never send unauthorised
  content merely because the client promises not to show it.