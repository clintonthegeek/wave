# T-1102 — Complete stopped-state backup and isolated restore

**Status:** In progress · **Date:** 2026-10-14
**Governing:** T-1102 in [`TASKLIST.md`](../../TASKLIST.md), Stage 10 in
[`ROADMAP.md`](../../ROADMAP.md), and the persistent-state inventory in
[`T-1100's data contract`](2026-10-14-t1100-pilot-data-contract.md).

## Objective and boundary

Prove a complete backup of a stopped disposable provider and a usable isolated
restore. Preserve canonical events and retained idempotency receipts in
`wave.db`, accounts/credential hashes in `server.db`, host document producer
state in `document-producers/local.db`, and the complete immutable attachment
tree. Restore under a new directory and port; never run two writable providers
with the same identity at once. Keep the test local and disposable. Online
point-in-time backup, production secret custody, cross-host cloning, and public
deployment are out of scope and require separate consistency/operator decisions.

## Required proof

1. The fixture creates two authenticated users, a root conversation, a private
   child with an invitee, an attachment referenced by accepted history, and a
   duplicate submission whose retained host receipt can be retried.
2. Capture accepted conversation ids, sequence frontiers, canonical history
   hashes, private-reader visibility, attachment SHA-256/bytes, relevant
   receipt outcome, and document-producer actor/counter state. Keep fixture
   passwords and test TLS secrets outside command arguments and git.
3. Stop the original service cleanly and verify its process has exited. Archive
   the whole data tree (not individual live SQLite files); checksum the archive.
   Preserve a separately protected secret/config copy only if the fixture uses
   TLS files stored outside the data root.
4. Extract to a distinct mode-0700 root and start only that restored provider on
   a distinct loopback port, using the same logical `WAVE_HOST`. Reconnect Alice
   and Bob; compare all captured accepted ids/frontiers/hashes, check attachment
   bytes/digest, and prove the private child is visible only to its members.
5. Retry the exact original batch id/content from the same actor. It must return
   the retained receipt and leave event frontier/history unchanged. Submit one
   new document update using the restored producer state; it must be accepted
   with a strictly advanced counter and no producer collision.
6. Keep the original stopped and untouched until checks finish. Retain failure
   evidence under `/tmp`; remove only successful disposable fixture data after
   recording the result.

## Implementation path

- Extend the separate-process fixture client or add `t1102-fixture-client` using
  `WaveTransport`, `ConversationWriter`, and `AttachmentTransfer` APIs. Do not
  hand-assemble protocol operations in a shell script.
- Use the existing host's canonical event history and DB receipt query as
  independent observations. Prefer a small read-only C++/SQLite verifier that
  uses `QSQLITE` and the store schema over scraping human status output.
- Add `scripts/t1102-backup-restore.py` to provision/start/stop the disposable
  service, prove the process has exited before archiving, checksum/extract into
  a new tree, start the restored instance on another loopback port, and compare
  fixture manifests. Make cleanup conservative and retain evidence on failure.
- Document a stopped-service backup/restore procedure and explicitly label the
  archive as unencrypted local test material. State that operators must encrypt
  backups and separately restore TLS/configuration secrets under their chosen
  secret policy. Do not imply tar checksums encrypt or authenticate secrets.

## Gate and escalation

The T-1102 Done-when passes only when the restored service exposes the exact
accepted ids/hashes, attachment bytes, private ACL behavior, retained duplicate
receipt, and non-reused producer state. A successful archive extraction or
`wave-server status` alone is insufficient. Run the full dev build and
loopback-enabled CTest suite plus the process-level restore script.

If any required fixture cannot be observed through existing seams, document
the missing seam and stop before inventing a protocol operation or weakening
authorization. Do not broaden this task into online SQLite backup or
cross-host identity cloning; request deeper planning for those designs.
