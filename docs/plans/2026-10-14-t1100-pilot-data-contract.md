# T-1100 — Single-provider pilot data and operations contract

**Status:** In progress · **Date:** 2026-10-14
**Governing:** Stage 10 in [ROADMAP](../../ROADMAP.md), T-1100 in
[`TASKLIST.md`](../../TASKLIST.md), provider authority in
[ADR 0019](../adr/0019-provider-authority-and-xmpp-data-boundary.md), storage in
[schema 0002](../specs/0002-wave-0.1-sqlite-schema.md), and the Stage-10 gate in
the [product-completion plan](2026-10-13-product-completion.md).

## Objective

Inventory every persistent component owned by a single provider, define a
stopped-service backup and isolated-restore contract, document the current
localhost sandbox commands and failures, and bound what can be claimed before
T-1101 supplies installation and secure remote routing. Do not deploy to a
user-owned or public host during this task.

## Source inventory

The server's `WAVE_SERVER_DATA` directory is the state boundary. If unset, Qt
uses `QStandardPaths::AppDataLocation` under the `waveserver` application
identity. A release service should pin this to `/var/lib/wave`, owned by a
dedicated unprivileged `wave` account, directory mode `0700`, and process umask
`0077`; this is the proposed Linux service layout, not a permission mode enforced
by the current executable. Keep configuration and secrets outside this tree.

| Path relative to server data root | Contents and authority | Backup/restore treatment |
|---|---|---|
| `wave.db` | Canonical event bytes, `applied_batch` idempotency outcomes, and rebuildable conversation/search/anchor projections. Home authority and sequence are derived from accepted history, not an external counter. SQLite `user_version=2`; event-store open rebuilds producer claims and anchor pins. | Required. Never delete, truncate or replace with a client cache. Restore with the matching release; replay/check history after restore. |
| `server.db` | User rows and Argon2id password hashes, hashed session tokens, robot credential hashes/scopes/audit. SQLite `user_version=2`; newer versions are refused, versions 0/1 migrate to 2. Sessions are issued with a 24-hour lifetime. | Required. Treat as credential material; encrypt backups. Preserve only with the matching provider state. |
| `document-producers/local.db` | Host document producer actor IDs/counters, allocator reservations and durable local document history. Uses `LocalStore`, `user_version=7`; counters must not be reset or reused. | Required. Restore with `wave.db`; never start two writable copies of this provider identity at once. |
| `attachments/sha256/<digest>` | Immutable bytes addressed by SHA-256; referenced attachment nodes are found by scanning canonical event bodies, including historical operations. | Required for every referenced digest. Back up the complete attachment tree for a coherent restore. |
| `attachments/staging/` | In-flight upload bytes. At `listen` startup, files at least 24 hours old are collected; unreferenced content-addressed blobs at least 24 hours old are also collected. | Include in a stopped-service snapshot for exact recovery of interrupted uploads; do not treat an upload that lacks an accepted event as canonical history. |
| SQLite `-wal`/`-shm` sidecars | May exist beside all open database files because stores use WAL. | A stopped service should close these cleanly. Copy the whole tree after stop; do not copy individual database files while the process is open. |

The client has separate state and is not a substitute provider backup. Interactive
profile labels/endpoints are in `QStandardPaths::AppConfigLocation/profiles.ini`
(no password field). Each profile is under the client app-data root at
`profiles/<uuid>/` and contains `wave.db` (rebuildable server cache), `local.db`
(read cursors, outgoing batches and actor-scoped recoveries), and
`document-producers/local.db` (device producer counters/history). Protect a
client's `local.db` if unsent work or per-device state matters; do not merge it
into the provider's canonical history backup.

`WAVE_HOST`, `WAVE_ADMIN_PASSWORD`, and optional XMPP/provider credentials are
environment configuration, not state-tree files; the current server has no
separate configuration file. Application diagnostics go to stdout/stderr rather
than a managed persistent log file. TLS key/certificate/CA paths,
proxy config, and any protected environment/credential files need a separately
encrypted backup and restricted access when federation or remote TLS routing is
deployed. A single-provider local sandbox does not need XMPP credentials or peer
trust configuration.

## Retention and schema contract

Until the user chooses a pilot policy, the conservative proposal is to retain
all canonical events, idempotency receipts, account rows, robot audit rows and
all attachment blobs referenced by any retained event indefinitely. The current
schema describes receipt retention as unspecified; removing receipts reopens
the duplicate-submission window. There is no supported event-pruning or account
erasure workflow. Revoking membership prevents future authorized reads but does
not erase bytes already delivered to clients or replicas. Only stale staged and
unreferenced attachment files are collected after the implemented 24-hour grace
period. Do not promise a deletion SLA or automatic expiry.

At the time of this inventory, `wave.db` is schema version 2, `server.db` is
version 2, and `local.db` is version 7. Each current store refuses a newer schema
rather than downgrading. `wave.db` upgrades from v1 by rebuilding derived
projections and adding retained receipt result fields; `server.db` accepts v0/v1
and stamps v2; `local.db` performs versioned migrations through v7. There is no
packaged release/schema compatibility matrix yet. T-1101/T-1103 must bind an
application version to these readers and run upgrades on copies with a verified
pre-upgrade backup. No downgrade is promised.

## Proposed pilot envelope and measurements

Reference operating target: Linux x86_64, one home provider, one dedicated
service user, two to a few invited human accounts, one canonical DNS provider
domain when leaving localhost, and the clients using authenticated Wave accounts.
The verified development host is Manjaro rolling x86_64 with Qt 6.11.2,
CMake 4.4.3 and GCC 16.2.1; that is not evidence for a stable server distro.
Exact Linux distribution and Qt/KDE runtime versions remain to be selected and
must be named by T-1101 before the word “supported” is used for a binary package.
This project is GPLv3.

T-1105 will publish measurements instead of guessed capacity promises. For an
agreed synthetic dataset record host CPU/RAM/storage, OS and build/dependency
versions; users/conversations/events and history depth; attachment count/bytes;
database and blob disk usage; startup/projection rebuild time; local edit-to-
acceptance latency; second-client update latency; cold catch-up throughput; and
peak resident memory. Report p50/p95 for repeatable interactive timings and
include test commands/data generator. Do not compact history, expire receipts or
delete referenced blobs to improve a result. The user must supply target pilot
scale before accepting thresholds.

## Remaining decisions / gate

Before a real host or service is used, obtain the user's target machine and
operator, stable provider domain, audience, and retention expectations for
events, receipts, attachments, accounts and device recovery. The requested
choices are pending, so the local sandbox runbook uses disposable state and
reserved `pilot.invalid` identities. This does not hold the local packaging and
secure-routing work in T-1101. It remains a hard prerequisite for using a real
host/domain or calling the pilot envelope user-approved; gather those details
before T-1106's operator gate. See
[`PILOT-RUNBOOK.md`](../PILOT-RUNBOOK.md) for the concrete local procedure and
the line between that procedure and future secure deployment work.

## Findings and verification so far

- Code inspection covered `src/server/src/main.cpp`, `UserStore`, `EventStore`,
  `LocalStore`, `AttachmentBlobStore`, `SocketServer`, the app's profile path,
  the binding SQLite schema and provider federation spec.
- `wave-server listen` binds the end-user WebSocket service to loopback using
  `QWebSocketServer::NonSecureMode`; it is not a remote-safe listener. Optional
  federation uses separate mutual-TLS provider HTTPS and XMPP control services.
- The release CMake graph builds `wave-server`, but its install rule currently
  installs only `wave`. Installation/supervision and secure remote routing belong
  to T-1101.
- The local runbook commands were smoke-tested against a fresh temporary path:
  `wave-server --help`, `create-user` with `WAVE_ADMIN_PASSWORD`, and `status`
  opened the expected empty stores. That temporary state was removed. No retained
  user data, real host or public service was touched.
- The documented `tar`/SHA-256 backup and isolated extraction/status sequence was
  exercised on a second temporary server tree containing a disposable account;
  archive checksum and restored-store open passed. This does not prove exact
  history, receipt, private-ACL or attachment restoration; T-1102 owns that gate.
- `git diff --check` passes and local Markdown targets resolve. This is not the
  operator deployment/restore gate; T-1102 and T-1106 own those runtime proofs.
