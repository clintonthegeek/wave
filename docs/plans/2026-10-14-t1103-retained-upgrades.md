# T-1103 — Retained-data upgrades and safe refusal

**Status:** Complete · **Date:** 2026-10-14
**Governing:** T-1103 in [`TASKLIST.md`](../../TASKLIST.md), Stage 10 in
[`ROADMAP.md`](../../ROADMAP.md), schema [spec 0002](../specs/0002-wave-0.1-sqlite-schema.md),
and T-1100's [persistent-state contract](2026-10-14-t1100-pilot-data-contract.md).

## Objective and current evidence

Prove that a backed-up provider from the named pilot baseline can be opened by
the candidate build without losing accepted state; that supported migrations
preserve history and access behavior; and that an incompatible/future schema is
refused before damage with a documented restore route. Upgrade experiments run
only on verified copies. Never offer downgrade after a migration unless a
separate reverse migration is specified and tested.

There is no release tag. The current CMake version is `0.1.0`; Stage-10 T-1101's
secure-service code was completed at commit `3bf0660`. A runtime/package build
identity and first compatibility matrix are now implemented below. The data
contract records `wave.db` schema 2,
`server.db` schema 2, and `document-producers/local.db` schema 7. Current readers
refuse newer schemas; `wave.db` migrates v0/v1 to v2, `server.db` migrates v0/v1
to v2, and `local.db` has transactional migrations through v7. Existing unit
coverage proves parts of those transitions, but it is not a retained-provider
upgrade gate.

## Compatibility statement to publish

- Assign an inspectable build identity containing semantic version and exact
  source commit; expose it from `wave-server` and install a manifest with the
  client/provider artifacts. Do not identify a release by the mutable branch
  name or CMake version alone.
- Initially support the provider and desktop client from the same exact build
  identity. Add another client/provider pairing only after a wire and retained
  data test demonstrates it. A matching protocol number alone does not prove
  schema, document codec, or attachment compatibility.
- List SQLite reader versions independently from the application identity.
  State explicitly which old schema versions migrate, which are already current,
  and that newer/unknown versions fail closed. Publish no downgrade promise.
- If deciding a broader compatibility policy requires changing protocol/model
  behavior or the user's release/retention policy, stop and request deeper
  planning before implementation.

## Fixture and verification design

1. Use the installed T-1101 baseline build to create the T-1102 fixture: users,
   a shared root and private child, history with a text edit/document producer,
   attachment bytes, and an accepted duplicate receipt. Save its exact build
   identity, schema stamps, event ids/hashes, positions/anchors, ACL rows, blob
   digest, receipt and producer counters in a machine-readable manifest.
2. Make and verify a T-1102 whole-tree preflight backup. Create distinct copies
   for each candidate attempt; retain the baseline and original archive
   unchanged. Test commands must assert each server process has exited before
   copying a live provider directory.
3. Run the candidate against a copy with the supported baseline schemas. Reopen
   through the new server, reconnect Alice/Bob/Carol, and compare ids, every
   prior event hash, positions/anchors, blob bytes, receipt retry behavior,
   private-child visibility and producer identity/counter continuity. If there
   is no on-disk migration between these releases, report the schema stays at
   2/2/7; do not manufacture a fake migration by changing only `user_version`.
4. Exercise real predecessor-schema fixtures for migrations the project claims
   to support. Reuse and expand the store/service migration fixtures, then verify
   event replay, receipts, ACL projections and exact backup recovery. Never
   call a synthetic fixture a released version unless its generating build is
   identified.
5. On separate copies, stamp each provider DB with a newer unsupported
   `user_version`, attempt normal startup/open, assert a precise refusal and
   verify database/blob checksums and schema stamps remain unchanged. Cover
   `wave.db`, `server.db`, and `local.db` independently; a failure opening one
   DB must not mutate another.
6. Exercise recovery by restoring the untouched T-1102 archive into a fresh
   directory and running the baseline build there. Compare its original
   manifest, reconnect users, and prove it remains usable. Never recover by
   copying individual DB files from a live source or by resetting counters.
7. Publish the compatibility matrix and exact operator sequence: preflight
   whole-tree backup/checksum, stop, upgrade a copy or deployment, refusal
   symptoms, preserve failed state, and restore the complete archive. Identify
   any migration that cannot be rolled back by restoring that archive.

## Done-when evidence and commands

The task closes only when a version-identified baseline fixture upgrades
without losing exact history/positions/blobs/receipts/private behavior, every
unsupported version is refused without mutation, and the untouched original
backup restores that same fixture. Run the dev build, full CTest suite and a
separate-process installed-server upgrade/recovery runner; existing migration
unit tests are supporting evidence only. `git diff --check` and packaged build
identity inspection are required.

## Implementation evidence and remaining gate — 2026-10-14

- Build identity is `0.1.0+<full-commit>[.dirty]`. `wave --version`,
  `wave-server version`, and installed `share/wave/build-info.json` report it;
  provider JSON also reports all three schema readers and exits before creating
  provider state. Dev and Release builds compiled, and a temporary installed
  package's client/server/manifest identities matched.
- Future-version refusal now happens before persistent WAL mode or DDL changes.
  `tst_foundation`, `tst_store_source`, and `tst_server` cover mutation-free
  refusal for wave, local-producer, and provider databases. The provider v1 to
  v2 fixture also proves its exact human credential hash remains valid.
- The process runner accepts baseline, candidate and recovery binaries and
  writes a mode-0600 fixture manifest with build identities, schema stamps,
  event ids/hashes, receipt, private membership, blob and producer data. Run:

  ```bash
  python3 scripts/t1102-backup-restore.py \
    --server-binary /tmp/wave-t1101-final-package/bin/wave-server \
    --restore-server-binary "$PWD/build-dev/bin/wave-server" \
    --recovery-server-binary /tmp/wave-t1101-final-package/bin/wave-server \
    --source-build-id 0.1.0+3bf06604f0a8d7120c9f3edc93e633658958cd9b \
    --client-binary "$PWD/build-dev/bin/t1102-client" --keep
  ```

  The dev candidate passed at `/tmp/wave-t1102-restore-jlfdd28k`; the installed
  Release candidate passed at `/tmp/wave-t1102-restore-cqjxin5r`. The latter
  has build id
  `0.1.0+3bf06604f0a8d7120c9f3edc93e633658958cd9b.dirty`. The T-1101
  provider's 2/2/7 state opened under the installed candidate with exact
  root/child hashes, attachment bytes, receipt replay, ACL isolation and
  producer-counter continuation; the untouched archive reopened under the
  baseline binary. No schema migration was required in this release transition.
- The optimistic GUI test's file chooser is a real modal Qt widget, but the test
  previously accepted it after a fixed 150 ms while its filename selection was
  still empty. The driver now sets the chooser directory and filename control,
  then waits for the expected selection before acceptance. This changes only
  automation and makes the test deterministic without changing production
  dialogs.
- Final validation passed: `cmake --build --preset dev -j 10`,
  `cmake --preset release`, `cmake --build --preset release -j 10`, temporary
  package identity inspection, installed baseline-to-candidate upgrade and
  baseline recovery, and `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev
  --output-on-failure` (27/27, loopback enabled). `git diff --check` passed.

This closes the local Stage-10 retained-data gate only. It does not claim that
the currently tested build is a tagged release or authorize cross-build desktop
client/provider pairings beyond the rows in the runbook matrix.
