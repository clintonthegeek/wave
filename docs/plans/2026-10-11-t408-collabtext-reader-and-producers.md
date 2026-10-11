# T-408 — pin Core readers and durable producer scope

**Status:** complete 2026-10-11. **Depends on:** completed T-406/T-407.
**Blocks:** durable delta admission in T-403.

## Objective

Make the installed `CollabText::Core` dependency a tested Wave-owned adapter
boundary. Fix the adoption tag/SHA and require every Wave-emitted operation and
position format to have a retained reader fixture. Keep library-generated
legacy bytes version-scoped; conversion of the same complete old Wave prefix
must be deterministic on independent replicas and after EventStore restart.

Implement local per-device producer identity and counter authority as specified
by ADRs 0011–0012: one random 16-byte actor per conversation/block/primitive/epoch,
one unsigned 64-bit counter, committed range reservations under
`BEGIN IMMEDIATE`, permanent gaps after failure, and replay-driven high-water
advance. Never use projection actors or event ids for writers. Host binding and
atomic claims remain part of T-403 because they must share the event append
transaction.

## Implementation route

1. Add the v3 `local.db` producer table and transactional v2 migration.
2. Add a Wave-owned optional adapter target that links only the installed
   `CollabText::Core` public target; keep default builds independent of the
   alpha package and keep Core types out of `Wave::Core` and `Wave::Store`.
3. Exercise the existing literal CTBO/0002, CTBO/0003 and CTPT/1–2 fixtures
   through the installed public reader, plus deterministic legacy translation
   from complete canonical prefixes into two fresh engines.
4. Exercise producer stream isolation, uniqueness, atomic ranges, restart,
   observed-counter recovery, range gaps and exhaustion against real SQLite.
5. Record the exact candidate/package build and rerun the fixture suite against
   any replacement candidate before changing the pin.

## Verification

- Installed package consumer compiles with no source/build include paths and
  checks CTBO/0002, CTBO/0003, CTPT/1–2, mixed deltas and reply fixtures.
- Reopened EventStore preserves old event ids/history hashes; two fresh
  translators produce equivalent visible bodies.
- Producer tests prove two connections cannot reserve overlapping counters,
  distinct streams do not share identities, and a committed range is not
  reused after a simulated failed publication.
- Exact candidate `ffe9875ee35a525f422eff3c1aaee2841f55d962`
  (`0.2.0-alpha.3`, manifest v15) passed the standalone public consumer test;
  its package source revision is `e1ff945bd338c526501e2442484cb3a2a9b2de7`.
- Opt-in build and all 15 CTest targets pass, including loopback socket and
  optimistic tests. A separate build with the adapter option off builds and
  passes all 13 default CTest targets without finding the package.
- Producer tests cover restart, two SQLite connections, distinct scopes,
  replay observation, permanent gaps and exhaustion; old-log translation
  produces equivalent operations on two fresh engines after EventStore reopen.

## Limits

This task does not enable durable delta writes, implement host authorization or
producer claims, materialize CRDT bodies in production, or persist inline reply
pins. Those remain T-401/T-403/T-404. There is no migration contract for
pre-adoption alpha Core stores or packages.
