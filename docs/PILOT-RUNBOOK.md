# Wave single-provider pilot runbook

This runbook has two scopes. The **local sandbox** is runnable now and keeps
all traffic on one machine. T-1101's packaged TLS listener and separate-client
WSS/restart gate pass in a disposable sandbox; no real endpoint has been
deployed. Do not expose the plaintext development listener.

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

Future remote pilot (T-1101): Wave clients -- verified WSS --> wave-server serve
```

`wave-server serve` supplies the TLS endpoint directly. Federation adds provider
mTLS HTTPS plus XMPP control, but neither is needed for one provider.

## 1. Current localhost sandbox

Build using the repository's pinned dependencies and release preset. The
required build-time dependencies include C++20/CMake, Qt 6.8 or newer (the
validated local baseline is Qt 6.11.2), ECM/KDE Frameworks 6, ICU, SQLite's Qt
driver, QXmpp Qt 6, libargon2 and the pinned CollabText Core package. Federation
builds use the repository-patched QXmpp commit and patches documented in
[`AGENTS.md`](../AGENTS.md). `scripts/build-collabtext-pinned.sh` checks and builds
the adopted Core revision; the QXmpp helper builds the patched pinned revision.

From the repository root, choose a new path outside the checkout. Keep it
separate from `.demo/`, the user's normal Wave profile and any retained data.
This example's `pilot.invalid` domain is local-only and must never be published.

```bash
./scripts/build-qxmpp-patched.sh
./scripts/build-collabtext-pinned.sh
cmake --preset release \
  -DQXmppQt6_DIR="$PWD/build-deps/qxmpp/lib/cmake/QXmppQt6" \
  -Dcollabtext_DIR="$PWD/build-deps/collabtext/lib/cmake/collabtext"
CCACHE_DIR=/tmp/wave-pilot-ccache cmake --build --preset release -j 10

umask 077
PILOT_ROOT=/tmp/wave-pilot-REPLACE-WITH-A-NEW-UNIQUE-NAME
test ! -e "$PILOT_ROOT" || { printf 'Choose a new empty pilot path.\n' >&2; exit 1; }
mkdir -m 0700 "$PILOT_ROOT"
export WAVE_SERVER_DATA="$PILOT_ROOT/server"
export WAVE_HOST=pilot.invalid
install -d -m 0700 "$WAVE_SERVER_DATA"
```

The pinned dependency helper is `scripts/build-collabtext-pinned.sh`; it checks
the adopted commit before building Core. See provenance in the [T-406
integration plan](plans/2026-10-10-t406-collabtext-integration.md).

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

### Verify the packaged WSS/restart path

This process-level check provisions two random-password accounts in a new
private `/tmp` directory, generates a one-day localhost test certificate,
starts `wave-server serve`, and runs Alice's and Bob's independent client
processes over verified WSS. Alice creates the conversation, adds Bob and
appends a known body. The runner stops and restarts the service on the same
port/data path, then each client fetches the accepted history; `wave-server
status` confirms the same id at sequence 3. It never uses `.demo/`, user
profiles, public DNS or a real service. Build the debug client helper and an
installed release server first:

```bash
cmake --preset dev
cmake --build --preset dev -j 10
PACKAGE_ROOT=$(mktemp -d /tmp/wave-t1101-package.XXXXXX)
cmake --install build-release --prefix "$PACKAGE_ROOT"
./scripts/t1101-smoke.py \
  --server-binary "$PACKAGE_ROOT/bin/wave-server" \
  --client-binary "$PWD/build-dev/bin/t1101-client"
```

Success prints `PASS` lines for account creation, verified WSS writes,
same-port restart, both clients' `frontier 3`, and canonical server status.
On failure it prints `Failure evidence retained at <path>`; inspect only that
disposable `server.log` and state tree. Add `--keep` to retain that evidence on
success too. Remove `PACKAGE_ROOT` and retained test directories after review.

Common fail-closed diagnostics are:

| Condition | Message |
|---|---|
| `serve` has no certificate or key | `cannot serve: WAVE_CLIENT_TLS_CERT and WAVE_CLIENT_TLS_KEY are required` |
| Bind setting is not an IP address | `cannot serve: WAVE_CLIENT_BIND_ADDRESS must be an IP address` |
| TLS key cannot be read | `cannot serve: cannot read WAVE_CLIENT_TLS_KEY` |
| Certificate/key is invalid | `cannot serve: WAVE_CLIENT_TLS_CERT or WAVE_CLIENT_TLS_KEY is invalid` |
| TLS support is unavailable | `cannot serve: TLS is unavailable in this Qt build` |
| Provisioning password omitted | `no: set WAVE_ADMIN_PASSWORD (passwords are not accepted in arguments)` |
| Login password omitted | `no: set WAVE_PASSWORD (passwords are not accepted in arguments)` |

The process helper also fails on certificate rejection, authentication refusal,
missing accepted content, a changed endpoint, a changed conversation id, or a
frontier other than 3. A public bind, domain/certificate issuance, systemd
enablement or real-host install remains outside this local smoke test and
requires the pilot choices in T-1100.

## 2. State paths and access

The installed `systemd/wave-server.service` runs as an unprivileged `wave`
account with state at `/var/lib/wave` (directory mode `0700`, files created
under umask `0077`), protected configuration under `/etc/wave/`, and journald
diagnostics. Install `share/wave/wave.env.example` as `/etc/wave/wave.env`,
create the `wave` account and TLS paths with service-readable permissions, then
set `WAVE_CLIENT_TLS_CERT` and `WAVE_CLIENT_TLS_KEY`. The service defaults to
`127.0.0.1:8443`; bind publicly only after supplying the real pilot endpoint
and completing the secure-client/restart gate. The local commands above still
use the plaintext loopback-only `listen` command and restrictive umask.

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

Record the exact installed build before a pilot change. `wave --version` prints
the desktop build identity; `wave-server version` prints JSON with the identity
and the three retained database reader versions. The installed
`share/wave/build-info.json` manifest records the same build for package audits.

### Current compatibility matrix (2026-10-14)

| Provider data | Provider binary | Client binary | Result and limit |
|---|---|---|---|
| T-1101 baseline, source `3bf06604f0a8d7120c9f3edc93e633658958cd9b`, schemas 2/2/7 | T-1103 installed Release candidate `0.1.0+3bf06604f0a8d7120c9f3edc93e633658958cd9b.dirty` on a verified copy | Candidate WSS fixture client | **Pass:** retained history, hashes, private-child ACL/content, attachment bytes, receipt replay and producer continuation preserved. Schema remained 2/2/7; this upgrade required no schema migration. |
| T-1101 baseline archive | T-1101 packaged provider after exact archive recovery | Candidate helper did read-only history and access checks | **Pass:** untouched archive recovered with history and access intact. This is a recovery check, not a supported cross-build client pairing. |
| Any client/provider pair with different build identities | Any | Any | **Unsupported unless a future matrix row proves it.** Matching protocol versions alone do not establish codec or retained-data compatibility. |

Current readers migrate `wave.db` schema 0/1 to 2, `server.db` 0/1 to 2,
and local producer history through schema 7. Store tests prove each reader
refuses a newer schema before changing that database's bytes. There is no
downgrade path: restore the complete stopped-state archive under its original
provider build. This matrix is local sandbox evidence, not a promise for other
package formats or operating systems. The verified commands are:

```bash
./build-dev/bin/wave --version
./build-dev/bin/wave-server version
python3 scripts/t1102-backup-restore.py \
  --server-binary /path/to/t1101/bin/wave-server \
  --restore-server-binary /path/to/candidate/bin/wave-server \
  --recovery-server-binary /path/to/t1101/bin/wave-server \
  --source-build-id '0.1.0+<full-source-commit>' \
  --client-binary "$PWD/build-dev/bin/t1102-client"
```

Run this only with disposable state; the script creates random users and keys
and binds ephemeral loopback ports.

**Restore test.** Extract into a new, owner-only directory; never overwrite the
source. Restore the same three database/blob components and preserve ownership.
Do not run the restored copy concurrently as a writable instance of the same
provider identity. For an isolated test, keep it loopback-only, use a different
WebSocket port, leave federation environment variables unset, and allow no
external traffic. Use the same `WAVE_HOST` so conversation IDs remain valid.
Run `wave-server status` on this restored copy, start it, then log in two
authorized disposable clients and compare conversation IDs, accepted
frontiers/history hashes, attachment digests and private membership behavior.
The automated T-1102 gate below proves these data and access checks in a fully
disposable process-level workflow; the user has not yet performed an operator
restore on a pilot host.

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

### Verify the complete stopped-state backup and restore

The process-level T-1102 fixture creates Alice, Bob and Carol in a mode-0700
temporary provider tree. Alice creates a shared root, a private anchored child
for Bob, a referenced binary attachment, an edit that allocates host document
producer state, and a fixed-ID accepted batch receipt. After all writes receive
their acknowledgements, the runner stops and waits for the source server, then
archives the **entire** data tree, including any SQLite WAL/SHM files. It never
copies an open database file alone. The archive and restore remain separate;
the restored server runs on another loopback port while the source remains
stopped.

Build the local server and fixture client, then run:

```bash
cmake --preset dev
cmake --build --preset dev -j 10
./scripts/t1102-backup-restore.py
```

To exercise the packaged server executable, install the existing release build
into a temporary prefix and pass it explicitly (the client helper remains the
dev build):

```bash
PACKAGE_ROOT=$(mktemp -d /tmp/wave-t1102-package.XXXXXX)
cmake --install build-release --prefix "$PACKAGE_ROOT"
./scripts/t1102-backup-restore.py \
  --server-binary "$PACKAGE_ROOT/bin/wave-server" \
  --client-binary "$PWD/build-dev/bin/t1102-client"
rm -rf "$PACKAGE_ROOT"
```

The gate checks SQLite integrity, exact canonical events and chained hashes,
credentials, participant rows, receipt contents, producer identities/counters,
and attachment bytes before starting the restored server. Alice and Bob then
reconnect over verified WSS; the client checks the same root/child hashes,
downloads and compares the attachment bytes, and Carol is refused the child
without receiving its content. Alice retries the exact accepted batch id and
gets its original sequence; the next text edit advances the restored producer
counter and appends exactly one new event. The original event prefix and
receipt stay unchanged. In upgrade mode, the fixture manifest also records the
baseline build identity, candidate build JSON and schema stamps. The untouched
archive is separately restored under the baseline server and read-checked.

The runner prints `PASS` for each gate and removes the successful fixture by
default. Add `--keep` to retain logs, database files, random account hashes,
certificate and private key for inspection; protect that directory and remove
it after review. This is an unencrypted localhost test archive, not a backup
encryption or real-operator test.

**Outage recovery.** Restart the original service with the exact same data root
and domain. Clients reconnect and fetch accepted history; each device's pending
outgoing work remains in that device's local store and is retried/recovered by
the client. Do not reset the server directory, restore an older backup over a
newer canonical history, or manually edit sequence/producer counters to clear a
queue. If history or schema validation fails, stop writes, preserve a copy of
the entire current state and logs, and escalate before attempting replacement.

**Pending work and local diagnostics.** The client status bar reports the
connection state, pending operation count and saved recovery count together.
"Waiting to sync" means the operation is durably held on that device; it is
not yet part of canonical history. A recovered/rejected item requires review,
and later work in the same conversation may wait behind it. Do not delete,
rewrite or copy individual rows in `local.db`.

The outgoing queue accepts encoded batches up to 16 MiB each, up to 64 MiB of
pending/in-flight encoded operation data and 10,000 pending/in-flight batches
per device. These limits count queue payload bytes, not the entire SQLite file;
terminal receipt rows and attachment files have separate storage costs. If a
limit is reached, the current text stays in the editor as unsaved work. It is
not safe to close the client until that text is copied to a protected note or
the queue has room and the user retries. A storage failure likewise means the
current change was not durably queued; preserve the visible text before
restarting or attempting repairs.

| Symptom | Safe check | Safe action |
|---|---|---|
| Server unreachable / disconnected | Check the configured endpoint, service health and local network; read the service's bounded logs. | Restore service/network and let the client reconnect. Pending work is retried with its original identity. |
| Sign-in refused | Check account, password and endpoint spelling. The refusal intentionally does not reveal authorization details. | Correct credentials or ask the provider operator to verify the account through the normal admin path. |
| Changes waiting to sync | Check connectivity and whether the same conversation has a rejected/recovery item ahead of the queue. | Reconnect; review saved work in the client. Do not manually release dependent work or create a replacement batch outside recovery. |
| Queue limit reached | Check pending count, saved recovery items and available device storage. | Keep the editor text; review/recover or discard work only through the client UI, then retry. Do not increase limits ad hoc. |
| Local storage unavailable / change not saved | Check that the device volume is mounted and has free space; preserve the database and any visible editor text. | Stop editing if durability is uncertain, make a protected copy of the full client state, then ask the operator for help. Never remove `local.db` to clear the warning. |
| Saved work needs attention | Open the client's saved-work review and inspect the displayed text and outcome. | Resolve or discard through the review flow. A discard keeps dependent work recoverable and does not submit it automatically. |

## 4. Remote pilot routing and deployment boundary

T-1101 supplies `wave-server serve`, which requires TLS credentials and serves
verified `wss://` to clients. The plaintext `wave-server listen` command binds
to `127.0.0.1` for local sandbox use only. For a remote pilot, use the installed
Release package and documented service unit/configuration; never expose
`listen` or open port 8080. Do not publish DNS, alter a firewall, or bind a
public endpoint until the user schedules and authorizes the actual pilot host.
The single-provider pilot does not require XMPP. If federation is later enabled,
provider HTTPS mutual TLS and XMPP trust are separate services/secrets governed
by ADR 0019 and the provider spec.

### Install and start the single-provider service (operator step; run later)

Run this only on the user-approved host after the user has scheduled the
shakedown. The release preset installs to `/usr/local`; verify the build ID and
review the generated service/config files before installing. Never run these
commands on a machine with an existing Wave service unless its owner has
approved the change.

From the source checkout after a successful Release build:

```bash
./build-release/bin/wave-server version
./build-release/bin/wave --version
sudo cmake --install build-release
```

Provision the service identity and protected configuration paths. `wave` is a
system account without a login shell; the systemd unit's `StateDirectory`
creates `/var/lib/wave` with the configured owner and mode when the unit starts.
If a `wave` account already exists, stop and inspect its owner and current
service use; do not reuse or modify it without the host owner's approval.

```bash
sudo useradd --system --home-dir /var/lib/wave --shell /usr/bin/nologin wave
sudo install -d -o root -g wave -m 0750 /etc/wave /etc/wave/tls
sudo install -o root -g root -m 0640 \
  /usr/local/share/wave/wave.env.example /etc/wave/wave.env
sudoedit /etc/wave/wave.env
```

Set `WAVE_HOST` to the stable pilot domain and the certificate/key paths to the
operator-provisioned files. The certificate must cover that domain. Make the
private key readable by the service group but not by other users (for example,
owner `root`, group `wave`, mode `0640`). Never paste private-key contents into
the runbook, terminal transcript, or source tree.

Before enabling the service, inspect the rendered unit and validate it. Then
reload systemd and start it; do not open firewall ports as part of this local
checklist.

```bash
UNIT_FILE=$(find /usr/local/lib /usr/local/lib64 -type f \
  -path '*/systemd/system/wave-server.service' -print -quit 2>/dev/null)
test -n "$UNIT_FILE" || { printf 'Installed wave-server.service not found.\n' >&2; exit 1; }
systemd-analyze verify "$UNIT_FILE"
sudo systemctl daemon-reload
sudo systemctl enable --now wave-server
sudo systemctl --no-pager --full status wave-server
sudo journalctl -u wave-server --since '10 minutes ago' --no-pager
```

The installed unit binds the service to loopback by default. Public routing,
reverse proxy, firewall and DNS are separate user-authorized deployment actions.
If the service does not start, capture the build ID, unit status and secret-free
logs, then stop here; do not weaken TLS checks or switch to public plaintext.

Provision accounts interactively. Repeat with a distinct address and password
for Bob. Keep the password in the invoking shell environment only for this
command; do not pass it as an argument or place it in `/etc/wave/wave.env`.

```bash
read -rsp 'Alice password: ' WAVE_ADMIN_PASSWORD; printf '\n'
export WAVE_ADMIN_PASSWORD
sudo --preserve-env=WAVE_ADMIN_PASSWORD -u wave \
  env WAVE_SERVER_DATA=/var/lib/wave WAVE_HOST=wave.example.org \
  /usr/local/bin/wave-server create-user alice@wave.example.org Alice
unset WAVE_ADMIN_PASSWORD
```

Use two separate client devices/profiles and the verified `wss://` endpoint.
Before testing a real-user account, confirm both clients reject a wrong-host or
untrusted certificate. See section 6 for the required functional and recovery
checks. If this host does not use `/usr/local/lib` or `/usr/local/bin`, stop and
adjust paths only after inspecting the actual installed manifest and unit.

Before connecting real users, record the designated machine/operator and Linux
distribution, stable provider domain, pilot audience and expected retained-data
policy. The task plan asks for explicit treatment of canonical events,
idempotency receipts, account/robot rows, referenced attachment bytes and
client-device recovery. Until selected, the conservative working proposal is
no automatic event, receipt, account or referenced-attachment deletion.

## 5. Capacity evidence

T-1105's measurement package is accepted by the user for continued v1
development; this does not establish a supported capacity promise. A matched
25-session, one-conversation, 1,000-event Release run measured contribution
acknowledgement p95 7.8 ms, peer live-update p95 15.1 ms, and edit acceptance
p95 244 ms. The selected 1,000-conversation/10,000 MiB attachment run stopped
at 566 conversations and 579,852 events when a contribution did not produce an
Applied outcome. The user declined a full rerun. Attachments, full-scale latency,
and restore time remain unmeasured. See the
[`T-1105 baseline`](capacity/T-1105-baseline.md). The user will schedule the
fresh-operator shakedown separately; do not infer an SLA or claim the selected
full workload passed.

The local probe is `build-dev/bin/t1105-capacity`. It uses the ordinary local
operation, blob, source and shell APIs, emits JSON, refuses workload estimates
larger than available disk plus a 128 MiB safety reserve, and requires an
explicit `--data-dir` to be empty. For example, a disposable smoke-sized run is:

```bash
QT_QPA_PLATFORM=offscreen build-dev/bin/t1105-capacity \
  --conversations 2 --events 20 --body-bytes 128 --users 2 \
  --attachments 2 --attachment-bytes 1048576 > capacity.json
```

This reports local synchronous writes, typed blob storage, process-reopen
projection replay, indexed 8-event history pages, shell rendering, simulated
keystrokes, disk use and peak RSS. It does not measure authenticated WSS
acceptance, second-client update/catch-up, or a user-approved capacity envelope;
the WSS probe below covers the first two. The user accepted these measurements
for continued v1 development, while the actual operating envelope remains for
T-1106's operator shakedown.

The separate-process service probe is `scripts/t1105-network.py`. It provisions
Alice and Bob with random passwords, creates a throwaway CA and server key,
starts a loopback-only TLS provider with disposable state, and connects two
authenticated transport sessions. `--users` sets participants per conversation;
participants beyond Alice and Bob are synthetic membership records, not logged-in
clients. The two WebSocket sessions share one client process; the provider is a
separate process. It verifies all generated history reaches Bob, then checks 20
body edits are accepted and 20 later contributions arrive live. Example:

```bash
scripts/t1105-network.py --build-dir build-release \
  --users 5 --conversations 2 --events 20 --body-bytes 128 \
  --attachments 2 --attachment-bytes 1048576
```

The runner checks free space before creating data, protects its temporary tree,
removes it after success, and retains the full tree after failure. `--keep`
retains it after success for inspection. This measures a cold peer history cache
against a warm local provider, not a cold provider restart or independent GUI
process.

The current synthetic measurements and limits are in
[`docs/capacity/T-1105-baseline.md`](capacity/T-1105-baseline.md), with raw JSON
beside the report. They do not define a supported pilot envelope.

## 6. Fresh-operator shakedown checklist (run later)

Do not perform this section until the user schedules the shakedown and names
the operator and disposable or approved pilot host. The operator should use the
installed Release package and this runbook alone. Record build identity, host,
date, command, observed result, and evidence path for each row. Stop on an
unexpected result; preserve logs and state, and do not improvise a destructive
repair. Start from the
[T-1106 report template](capacity/t1106-operator-report-template.json). Leave
unknown thresholds `null`; do not add passwords, private keys, session tokens,
or private conversation text to the report.

| Check | Pass evidence | Stop and preserve evidence if |
|---|---|---|
| Preflight | Operator, host/OS, domain, data root, retention expectations, backup location, and recovery window are recorded; the data root is new or explicitly approved. | Existing data would be overwritten, domain/retention policy is unknown, or free space is insufficient. |
| Install and identity | Installed `wave` and `wave-server` versions/build identities agree; service files and secret/config paths have expected ownership and modes. | Package identity differs, a secret appears in command arguments/logs, or service runs with excessive privilege. |
| Secure connection | Two separate client profiles authenticate over verified WSS and reject an untrusted/wrong-host certificate. | Any client accepts plaintext remote traffic or an untrusted certificate. |
| Shared work | Alice creates a conversation, adds Bob, edits, replies, and both clients observe accepted updates. | A write is missing, duplicated, exposed to an unauthorized account, or unrecoverable. |
| Outage/restart | Stop and restart the service using the documented supervisor; both clients reconnect and read the same accepted history. | History/frontier changes unexpectedly or service requires manual database edits. |
| Backup | Stop the service, archive the complete provider state and separately protected configuration/secrets, then record and verify the archive checksum. | The service is still writing, a required state path is absent, or secrets would be exposed. |
| Isolated restore | Restore to a distinct data root and port; verify exact history, attachment bytes, private-child ACL, and receipt behavior while original remains stopped. | Restore needs the original writable at the same time, content/hash differs, or private content is visible to a non-member. |
| Decision | Record achieved workload, measured latency/restore times, limitations and recovery time; user explicitly accepts or revises the operating envelope. | Any requested limit is unmet or evidence is incomplete; do not describe the pilot as supported. |

Keep test accounts, passwords, certificates, archives, and logs under the
operator-approved protected paths. Never attach credentials or private
conversation contents to a bug report. T-1106 remains open until the user or
designated operator completes these checks and accepts the envelope.
