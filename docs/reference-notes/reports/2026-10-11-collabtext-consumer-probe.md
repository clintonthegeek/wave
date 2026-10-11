# Wave consumer probe: collabtext adoption candidate

**Date:** 2026-10-11. **Candidate:**
`collabtext-adoption-2026-10-11`,
`0d21670896d02dda3dc44d18d37f9657935333ed`. **Package:** `0.2.0-alpha.2`,
relocated prefix `/tmp/collabtext-adoption-tag-live-20261011/prefix-b`.
This is Wave consumer evidence for T-305; it is not the stage-4 acceptance gate.

## Run

```sh
cmake -S tests/collabtext-adoption -B /tmp/wave-collabtext-adoption-0d21670 \
  -DCMAKE_PREFIX_PATH=/tmp/collabtext-adoption-tag-live-20261011/prefix-b \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wave-collabtext-adoption-0d21670 -j 10
ctest --test-dir /tmp/wave-collabtext-adoption-0d21670 --output-on-failure
```

Result: installed consumer configured and linked, 1/1 CTest passed. After the
first run, the legacy conversion case was strengthened to have two independent
translators mint the same operation bytes from a shared deterministic per-event
identity, then replay them into two fresh consumers. The target uses only
`find_package(collabtext CONFIG REQUIRED COMPONENTS core)` and
`CollabText::Core`; no collabtext source/build include paths are present.

## What the probe established

- Two independent translators with the same deterministic synthetic event
  identity each produced an initial-body operation; their CTBO bytes were
  identical. Two replacement translators replayed that exact prefix, used a
  different deterministic event identity, and independently generated an
  identical whole-body replacement operation. Two additional fresh consumers
  applied the prefix and replacement and rendered `replacement body`.
- `A😀é` has length 4 in the engine's UTF-16 edit units. UTF-8 byte offset 5,
  after the emoji, minted a scoped boundary which resolved to byte offset 5
  after a fresh engine replayed the same operation. The original token decoded
  after that reconstruction.
- A strict attachment can refer to the existing preceding character. Removing
  that character makes resolution return `detached`. It does not act like an
  independent zero-width item that survives adjacent character removal.
- `CTBO/0002` bytes round-trip through this candidate's public codec exactly.
  This proves candidate-local encoding/decoding only. It does not prove a
  supported future reader or Wave's archival policy.

## Limits and verdict

The initial/replacement sequence is a small synthetic Wave-shaped event history,
not a fixture read through Wave's EventStore. The per-event actor identities
stand in for a domain-separated identity derived from each canonical Wave event
ID; the real mapping and transaction path remain unimplemented. It demonstrates
that independently generated conversion operations can match at this candidate
and replay consistently; it does not establish behavior across engine upgrades
or exact old event hash preservation. T-406 and T-407 own those contracts and
the production path. The marker probe confirms the
public strict-attachment behavior; the installed Core API exposes text and
positions, not a typed void-node editing operation. ADR 0009's marker remains an
integration blocker until Wave proves a public representation that survives
adjacent deletion and detaches only when its own identity is removed.

Verdict for T-305: retain this pinned collabtext snapshot as the preferred
candidate for Wave's shared text engine. The scoped position and typed operation
interfaces are usable from an independent installed consumer, and the tested
replacement stream replays. This verdict does not authorize durable Wave deltas.
The archival reader, Wave event conversion, persistent identity allocation,
undo semantics, and marker representation remain explicit stage-4 decisions and
gates.
