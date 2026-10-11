# ADR 0012: Producer counter exhaustion sentinel

**Status:** Accepted · **Date:** 2026-10-11 · **Task:** T-408  
**Supersedes:** ADR 0011's counter-domain terminal-value detail only  
**Amends:** ADR 0011 and protocol §4.9.3

## Context

The installed `CollabText::Core` candidate's public `CheckedCounter` treats
`UINT64_MAX` as `kExhausted` and never issues it. Its `reserve_run(n)` refuses
any range that reaches that sentinel. Wave's first producer specification said
the whole `uint64_t` domain was usable. An allocator following that sentence
could issue an operation the pinned Core identity counter cannot represent as
its next value after reservation.

## Decision

`UINT64_MAX` is the terminal exhaustion sentinel and is never issued as an
operation counter. The highest issuable counter is `UINT64_MAX - 1`. The local
producer row stores the next counter as exactly eight big-endian bytes; value
`UINT64_MAX` means exhausted, and zero is invalid. A reservation of `n > 0`
from `next` succeeds only when `next` is nonzero and `n <= UINT64_MAX - next`.
It stores `next + n` before returning. Observing counter `c` advances the next
value to `c + 1`; observing the sentinel itself is invalid because no accepted
operation can carry it.

All other ADR 0011 decisions remain: random stable actor per stream, committed
reservations, permanent gaps, replay-driven advancement and no event-id or
projection-actor reuse.

## Consequences

- The eight-byte representation still spans SQLite's signed-integer limitation
  and uses the exact exhaustion behavior of the pinned Core allocator.
- The producer allocator can be passed to Core without translating counters or
  making a terminal range appear valid to one side only.
- Tests must show the highest non-sentinel value can be reserved, a range that
  would reach the sentinel fails without mutation, and later reservations do
  not wrap.

## Evidence

The installed candidate's public `include/collabtext/ActorId.h` documents
`CheckedCounter::kExhausted == UINT64_MAX`, rejects reservations that reach it,
and defines the highest issued value as one less. Wave verified this against
the pinned 0.2.0-alpha.3 installed package at commit
`ffe9875ee35a525f422eff3c1aaee2841f55d962`.
