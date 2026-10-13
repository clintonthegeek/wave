# T-805 — Semantic playback

## Contract

Implement spec 0005 §7 and ADR 0025. For an authorized conversation, find the
smallest later matching event sequence for edit, contribution, or participant
change. A no-match result carries the current authorized head. Inaccessible
conversations disclose neither head nor event metadata. The UI uses the normal
historical `ConversationSource::conversation` path for every target.

## Implementation route

1. Add semantic kind/result vocabulary and a read-only query to
   `ConversationSource`; update every source implementation.
2. Build a disposable kind index from verified event-log rows in
   `StoreConversationSource`; check current membership before reading or
   returning index data. Rebuild on restart and after log advancement.
3. Add three semantic navigation controls to `PlaybackBar`, wired through the
   pane to the source query and then the existing historical read path.
4. Add `tst_semantic_playback` covering all categories, unrelated events,
   no-match/head behavior, restart/rebuild, private child ACL separation,
   revocation, and equality with ordinary historical cuts.

## Interface compatibility

The `ConversationSource` virtual API changes. There are no installed consumers
or retained deployments; the coordinated protocol-3 boundary permits updating
all in-tree implementations and callers together. No legacy adapter is planned.

## Done when

- The named store-backed test covers each category, historical view equality,
  head fallback, source restart/rebuild, parent/private-child ACL separation,
  revocation, and the three playback controls.
- The full dev CTest suite, release build, seam guard, and formatting checks
  pass.
- T-805 is marked complete, project state and decisions archive are updated,
  and the task commit is pushed.

## Evidence

- `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`:
  25/25 targets passed.
- `cmake --preset release` and `CCACHE_DISABLE=1 cmake --build --preset release -j 10`:
  passed.
- `clang-format --dry-run --Werror src/tests/tst_semantic_playback.cpp` and
  `git diff --check`: passed.
