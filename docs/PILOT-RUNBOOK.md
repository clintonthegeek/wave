# Wave single-provider pilot runbook (draft)

This runbook has two scopes. The **local sandbox** is runnable now and keeps
all traffic on one machine. The **remote pilot** is a target contract only:
T-1101 must package/supervise `wave-server` and provide verified secure client
routing before a user connects over a network. Do not expose the current
non-TLS WebSocket listener or advertise the current server as a public service.

T-1100's state inventory and policy questions are in the
[pilot data-contract plan](plans/2026-10-14-t1100-pilot-data-contract.md).
The command behavior below is sourced from `src/server/src/main.cpp`,
`src/server/src/SocketServer.cpp`, and `src/app/main.cpp`.

```text
Current sandbox: Alice/Bob Wave clients -- ws://127.0.0.1:8080 --> wave-server
                                                               ├─ wave.db
                                                               ├─ server.db
                                                               ├─ document-producers/
                                                               └─ attachments/

Future remote pilot (T-1101): Wave clients -- verified WSS --> TLS edge
                                                   TLS edge -- loopback --> wave-server
```

The remote TLS edge shown above is a required future component, not part of the
current single-binary server. Federation adds provider mTLS HTTPS plus XMPP
control, but neither is needed for one provider.

## 1. Current localhost sandbox

Build using the repository's pinned dependencies and release preset. The
required build-time dependencies include C++20/CMake, Qt 6.8 or newer (the
validated local baseline is Qt 6.11.2), ECM/KDE Frameworks 6, ICU, SQLite's Qt
driver, QXmpp Qt 6, libargon2 and the pinned CollabText Core package. Federation
builds use the repository-patched QXmpp commit and patches documented in
[`AGENTS.md`](../AGENTS.md). The current CMake install rule installs `wave`, but
does not install `wave-server`; T-1101 must correct and validate packaging.

From the repository root, choose a new path outside the checkout. Keep it
separate from `.demo/`, the user's normal Wave profile and any retained data.
This example's `pilot.invalid` domain is local-only and must never be published.

```bash
./scripts/build-qxmpp-patched.sh
cmake --preset release \
  -DQXmppQt6_DIR="$PWD/build-deps/qxmpp/lib/cmake/QXmppQt6" \
  -Dcollabtext_DIR=/absolute/path/to/the/pinned/CollabText/Core/package/lib/cmake/collabtext
CCACHE_DIR=/tmp/wave-pilot-ccache cmake --build --preset release -j 10

umask 077
PILOT_ROOT=/tmp/wave-pilot-REPLACE-WITH-A-NEW-UNIQUE-NAME
test ! -e "$PILOT_ROOT" || { printf 'Choose a new empty pilot path.\n' >&2; exit 1; }
mkdir -m 0700 "$PILOT_ROOT"
export WAVE_SERVER_DATA="$PILOT_ROOT/server"
export WAVE_HOST=pilot.invalid
install -d -m 0700 "$WAVE_SERVER_DATA"
```

The CollabText path above is intentionally a placeholder: the exact adopted
package is not vendored or installed by this repository. See the package pin
and provenance in the [T-406 integration plan](plans/2026-10-10-t406-collabtext-integration.md)
and the dependency preparation notes in [DEMO.md](DEMO.md).

For commands in another terminal, set `PILOT_ROOT` to the same chosen path,
then run `export WAVE_SERVER_DATA="$PILOT_ROOT/server" WAVE_HOST=pilot.invalid`
there before using the server commands. Use Bash for the `read -rsp` examples.

Provision two disposable accounts without putting passwords in shell history or
the process argument list. Repeat for Bob with the matching address/display
name and a different password.

```bash
read -rsp 'Alice password: ' WAVE_ADMIN_PASSWORD; printf '\n'
export WAVE_ADMIN_PASSWORD
./build-release/bin/wave-server create-user alice@pilot.invalid Alice
unset WAVE_ADMIN_PASSWORD
```

Start the server in a dedicated terminal. It prints the chosen port and serves
only on `127.0.0.1`; Ctrl+C stops this foreground process. The single-provider
case leaves `WAVE_XMPP_PASSWORD` unset, so no XMPP or provider HTTPS service is
started.

```bash
WAVE_SERVER_DATA="$WAVE_SERVER_DATA" WAVE_HOST=pilot.invalid \
  ./build-release/bin/wave-server listen 8080
```

Start Alice and Bob in separate terminals and with distinct XDG roots so their
device stores stay independent. Substitute the password interactively into a
private shell environment; never add it to command arguments or a checked-in
file. The app's profile flow can also be used instead of this automation path.

```bash
client_root="$PILOT_ROOT/clients/alice"
mkdir -p "$client_root"/{data,config,cache}
read -rsp 'Alice password: ' WAVE_PASSWORD; printf '\n'
export WAVE_PASSWORD WAVE_ACTOR=alice@pilot.invalid WAVE_HOST=pilot.invalid
XDG_DATA_HOME="$client_root/data" XDG_CONFIG_HOME="$client_root/config" \
XDG_CACHE_HOME="$client_root/cache" WAVE_SERVER=ws://127.0.0.1:8080 \
  ./build-release/bin/wave
unset WAVE_PASSWORD
```

Repeat with `client_root="$PILOT_ROOT/clients/bob"` and
`WAVE_ACTOR=bob@pilot.invalid`. Alice creates a Wave and adds Bob in the UI.
Check accepted changes appear in both windows. Keep the
server process running while the clients use it; stop it only with Ctrl+C for
the sandbox outage test. Restart the same command against the same state path;
do not create a new path to “fix” a failed login or missing conversation.

To inspect a stopped sandbox's inventory, run:

```bash
WAVE_SERVER_DATA="$WAVE_SERVER_DATA" WAVE_HOST=pilot.invalid \
  ./build-release/bin/wave-server status
```

`status` opens the stores and may run supported schema/projection recovery; run
it only on the intended service state or a disposable copy, never on the sole
backup artifact. A missing account is provisioned with `create-user`; an
existing address is left unchanged. Recover a rejected client contribution in
the client UI's **Local → Recover saved work…** flow. Do not delete its profile
or `local.db` while it contains pending/rejected work.

## 2. State paths and access

For the proposed Linux service layout, T-1101 should run as an unprivileged
`wave` account with state at `/var/lib/wave` (directory mode `0700`, files
created under umask `0077`), protected configuration under `/etc/wave/`, and
encrypted backups outside the host. The current server has no config file and
writes diagnostics to stdout/stderr; a future systemd unit should send them to
journald with access limited to the operator. These are proposed paths, not current
installer behavior. The local commands above use the explicit
`WAVE_SERVER_DATA` path and restrictive umask instead.

The full required provider snapshot is one stopped directory tree:

```text
/var/lib/wave/
├── wave.db                         canonical events, receipts, projections
├── server.db                       credential hashes and service accounts
├── document-producers/local.db     durable producer counters/history
└── attachments/
    ├── staging/                    possibly in-flight uploads
    └── sha256/                     immutable attachment bytes
```

SQLite may create `-wal`/`-shm` files beside database files while they are open.
Do not copy an open database file by itself. Keep `WAVE_HOST` and the provider
domain stable across normal restart and restore. Back up any separately stored
environment/credential material and TLS/proxy configuration through the
operator's encrypted secret backup; do not put secrets in the state archive.

Client profiles live separately. `profiles.ini` contains profile/endpoint
metadata but no password; each `profiles/<uuid>/` data directory includes its
cache and per-device outgoing work. Protect user devices according to the
chosen device-recovery policy. Never copy one device's producer state to a
second live device.

## 3. Stop, backup, restore and recover

**Stop first.** For today's foreground sandbox, press Ctrl+C and wait for the
process to exit. A future service unit must stop `wave-server` cleanly and prove
the process is gone before backup. Do not kill it or copy only `wave.db` while
SQLite WAL writes are active.

**Backup.** After stop, archive the whole provider state directory with numeric
ownership, modes and timestamps preserved; encrypt it before moving it off the
host. Save a SHA-256 checksum next to the encrypted archive and record the
binary version, source path, canonical `WAVE_HOST`, backup time and operator.
Back up config/credentials separately under the approved secret policy. Keep
the source unchanged until the restore has passed.

For the local sandbox, after stopping the foreground server, the following
creates a mode-restricted archive outside the state directory. The archive is
not encrypted by this command and must remain local test material:

```bash
backup_root="$PILOT_ROOT/backups"
mkdir -m 0700 "$backup_root"
tar --numeric-owner --acls --xattrs -cpf "$backup_root/provider.tar" \
  -C "$PILOT_ROOT" server
sha256sum "$backup_root/provider.tar" > "$backup_root/provider.tar.sha256"
git rev-parse --short HEAD > "$backup_root/source-commit.txt"
```

The current binary has no `--version` option; `0.1.0` is the CMake project
version and the source commit identifies a source build. T-1101 should add an
installed build/version manifest before operators are asked to inventory a
packaged binary.

**Restore test.** Extract into a new, owner-only directory; never overwrite the
source. Restore the same three database/blob components and preserve ownership.
Do not run the restored copy concurrently as a writable instance of the same
provider identity. For an isolated test, keep it loopback-only, use a different
WebSocket port, leave federation environment variables unset, and allow no
external traffic. Use the same `WAVE_HOST` so conversation IDs remain valid.
Run `wave-server status` on this restored copy, start it, then log in two
authorized disposable clients and compare conversation IDs, accepted
frontiers/history hashes, attachment digests and private membership behavior.
T-1102 owns executable exact-history/blob/receipt restore proof; this draft does
not claim that gate has passed.

For the local sandbox, restore into a fresh subdirectory and first verify the
archive checksum. Run status only against this restored copy:

```bash
sha256sum -c "$backup_root/provider.tar.sha256"
restore_root="$PILOT_ROOT/restore"
mkdir -m 0700 "$restore_root"
tar --numeric-owner --same-owner --acls --xattrs -xpf \
  "$backup_root/provider.tar" -C "$restore_root"
WAVE_SERVER_DATA="$restore_root/server" WAVE_HOST=pilot.invalid \
  ./build-release/bin/wave-server status
```

The restored service must use a different local WebSocket port (for example
`8081`) and must never run beside the original as a writable copy of the same
provider identity. Start it in a dedicated terminal with:

```bash
restore_root="$PILOT_ROOT/restore"
WAVE_SERVER_DATA="$restore_root/server" WAVE_HOST=pilot.invalid \
  ./build-release/bin/wave-server listen 8081
```

Connect only isolated disposable clients to `ws://127.0.0.1:8081`. Remove only
the isolated restore/test tree after recording the test; do not remove the
original state or the only backup.

**Outage recovery.** Restart the original service with the exact same data root
and domain. Clients reconnect and fetch accepted history; each device's pending
outgoing work remains in that device's local store and is retried/recovered by
the client. Do not reset the server directory, restore an older backup over a
newer canonical history, or manually edit sequence/producer counters to clear a
queue. If history or schema validation fails, stop writes, preserve a copy of
the entire current state and logs, and escalate before attempting replacement.

## 4. Remote pilot boundary (not yet runnable)

The current `wave-server listen` WebSocket listener binds `127.0.0.1` and uses
non-secure WebSockets. It is suitable for same-machine sandbox clients only.
The eventual remote path must be `wss://` with certificate/hostname validation,
through a reviewed TLS endpoint that forwards only to the loopback listener (or
through an equivalent service implementation delivered by T-1101). Do not
open port 8080 on a firewall or bind the current listener to a public interface.
The single-provider pilot does not require XMPP. If federation is later enabled,
provider HTTPS mutual TLS and XMPP trust are separate services/secrets governed
by ADR 0019 and the provider spec.

Before connecting real users, record the designated machine/operator and Linux
distribution, stable provider domain, pilot audience and expected retained-data
policy. The task plan asks for explicit treatment of canonical events,
idempotency receipts, account/robot rows, referenced attachment bytes and
client-device recovery. Until selected, the conservative working proposal is
no automatic event, receipt, account or referenced-attachment deletion.

## 5. Capacity evidence

No capacity promise exists yet. T-1105 should test an agreed synthetic workload
and record OS/build versions, CPU/RAM/disk, users, conversations, event/history
depth, attachment count/bytes, startup/replay time, edit acceptance latency,
second-client update latency, cold catch-up throughput, memory and disk growth.
Report repeatable p50/p95 timings. Do not reduce canonical retention to improve
the numbers. The user's pilot scale and acceptable outage/restore window set the
envelope; they have not yet been chosen.
