# Wave consumer probe for collabtext

This is a Wave-owned consumer target. It compiles against the installed package
only; it has no collabtext source or build-tree include path. The package itself
is alpha, so capture the resolved commit SHA beside every result.

For the 2026-10-11 adoption candidate:

```sh
cmake -S tests/collabtext-adoption -B /tmp/wave-collabtext-adoption \
  -DCMAKE_PREFIX_PATH=/tmp/collabtext-adoption-tag-live-20261011/prefix-b \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wave-collabtext-adoption -j 10
ctest --test-dir /tmp/wave-collabtext-adoption --output-on-failure
```

Candidate: `collabtext-adoption-2026-10-11` at
`0d21670896d02dda3dc44d18d37f9657935333ed`.

The probe exercises independent deterministic translation of synthetic initial
body and whole-body replacement events, replay to fresh replicas, scoped token
replay, Unicode coordinate units, strict attachment loss, and candidate codec
round-tripping. It does not yet use Wave's EventStore/event-ID conversion,
establish future operation-reader support, provide a typed void marker, durable
identity allocation, or Wave undo. Those remain separate gates.
