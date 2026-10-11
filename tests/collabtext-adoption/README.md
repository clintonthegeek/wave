# Wave consumer probe for collabtext

This is a Wave-owned consumer target. It compiles against the installed package
only; it has no collabtext source or build-tree include path. The package itself
is alpha, so capture the resolved commit SHA beside every result.

For the current 2026-10-11 Wave Core candidate, use the relocated install
recorded in the response report. Do not reuse a CMake build directory after
changing package prefixes; CMake caches `collabtext_DIR`.

```sh
cmake -S tests/collabtext-adoption -B /tmp/wave-ct-wave-core-probe-ffe9875 \
  -DCMAKE_PREFIX_PATH=/tmp/ct-wave-release-live-e1ff945/prefix-b \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wave-ct-wave-core-probe-ffe9875 -j 10
ctest --test-dir /tmp/wave-ct-wave-core-probe-ffe9875 --output-on-failure --no-tests=error
```

Candidate: `collabtext-wave-core-2026-10-11` at
`ffe9875ee35a525f422eff3c1aaee2841f55d962`, package 0.2.0-alpha.3, manifest
v15. Exact commands and the companion EventStore probe are in
[`../../docs/reference-notes/reports/2026-10-11-collabtext-wave-core-response.md`](../../docs/reference-notes/reports/2026-10-11-collabtext-wave-core-response.md).

The installed consumer checks marker insertion/removal/compensation, Unicode
coordinates, a literal CTPT/2 golden, CTBO/0003 marker and CTBO/0002 archive
bytes, and literal delta and first-reply events: it validates their envelopes
and hash chain, then replays the mixed v1/v2 history on two fresh scoped
consumers. The Wave-linked probe checks two stable legacy translators against a
reopened EventStore and unchanged event IDs/history hashes. These remain test
consumers, not production `Document` integration, host admission or durable pin
projection evidence. Pre-adoption alpha stores and packages have no compatibility
promise; each replacement adoption candidate must replay these fixtures before
the pin moves.
