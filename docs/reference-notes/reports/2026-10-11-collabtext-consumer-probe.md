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

Result: the standalone installed consumer configured and linked, 1/1 CTest
passed. A second opt-in Wave-linked test now exercises the actual
`Canonical::eventId` implementation against installed Core:

```sh
cmake -S . -B /tmp/wave-t406-eventid -DWAVE_DEV_BUILD=ON -DBUILD_TESTING=ON \
  -DWAVE_ENABLE_COLLABTEXT_ADOPTION_PROBES=ON \
  -DCMAKE_PREFIX_PATH=/tmp/collabtext-adoption-tag-live-20261011/prefix-b \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wave-t406-eventid --target tst_collabtext_adoption -j 10
QT_QPA_PLATFORM=offscreen ctest --test-dir /tmp/wave-t406-eventid \
  -R '^tst_collabtext_adoption$' --output-on-failure
```

Result: 1/1 Wave-linked CTest passed. The optional target links `Wave::Store`
and the installed `CollabText::Core`; the standalone consumer remains free of
Wave and collabtext source/build include paths.

## What the probe established

- Two independent translators with the same deterministic synthetic event
  identity each produced an initial-body operation; their CTBO bytes were
  identical. Two replacement translators replayed that exact prefix, used a
  different deterministic event identity, and independently generated an
  identical whole-body replacement operation. Two additional fresh consumers
  applied the prefix and replacement and rendered `replacement body`.
- The Wave-linked test appends a conversation and actual `block.insert` and
  `block.replace_body` events to `EventStore`, then closes/reopens the store and
  confirms event IDs and history hashes are unchanged. It uses the stored
  events' canonical 128-bit IDs as projection actors; independent translators
  generate identical operation bytes, and fresh engines replay both operations
  to the same visible body. Production projection remains unimplemented.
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

The initial/replacement sequence is read back from a reopened EventStore, but
does not pass through the production projection. The test uses the 128-bit
event ID directly as its projection actor; namespace collision policy and
cross-version stability still need a decision. It demonstrates that
independently generated conversion operations match at this candidate and
replay consistently; it does not establish behavior across engine upgrades.
T-406/T-407 own those contracts and the production path. The marker probe confirms the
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
