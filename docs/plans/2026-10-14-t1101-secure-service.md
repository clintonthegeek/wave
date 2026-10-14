# T-1101 — Package a secure, reproducible single-provider service

**Status:** Complete for disposable sandbox · **Date:** 2026-10-14
**Governing:** T-1101 in [`TASKLIST.md`](../../TASKLIST.md),
[T-1100's data contract](2026-10-14-t1100-pilot-data-contract.md), the
[pilot runbook](../PILOT-RUNBOOK.md), ADR 0019, and the Stage-10 requirements in
the [product-completion plan](2026-10-13-product-completion.md).

## Objective and boundary

Install and supervise `wave-server` with an owner-only state path; give it a
fail-closed TLS WebSocket listener and make clients reject plaintext remote
endpoints while continuing to support loopback development. Pin/build the
adopted CollabText package as well as the already-pinned patched QXmpp. Test a
fresh local install through a separate client process, restart it on the same
state and retain accepted history. No user-owned host, DNS, public endpoint or
firewall changes are part of this task. User target/domain/audience/retention
choices remain required before deployment to a real service.

## Existing implementation and exact call sites

- `src/server/src/SocketServer.cpp::SocketServer::listen` creates a
  `QWebSocketServer::NonSecureMode` and hard-codes `QHostAddress::LocalHost`.
  Extend the socket-server boundary with a separately named secure listener
  that accepts a bind address, port, certificate chain and private key. Keep
  current test/demo `listen()` loopback-only.
- `src/wire/src/WebSocketTransport.cpp::beginConnect` rejects every scheme
  except `ws`. Add `wss` using Qt's default certificate/hostname verification;
  never call `ignoreSslErrors`. Permit plaintext `ws` only for explicit loopback
  hostnames/addresses and fail before connecting for other hosts.
- `src/server/src/main.cpp` owns environment parsing, data paths and executable
  composition. Add `serve [port]`, default bind `127.0.0.1`, configurable
  `WAVE_CLIENT_BIND_ADDRESS`, `WAVE_CLIENT_PORT`, `WAVE_CLIENT_TLS_CERT` and
  `WAVE_CLIENT_TLS_KEY`; missing/malformed TLS configuration, unusable TLS
  support, invalid address and bind failure are fatal and diagnostic. This
  keeps public binding opt-in. Continue to leave XMPP disabled unless its
  explicit configuration is supplied.
- `CMakeLists.txt` currently installs `wave` only. Install `wave-server` into
  the runtime bindir and install the systemd unit and secret-free sample
  configuration under standard system locations. Build the service as an
  unprivileged `wave` account with `StateDirectory=wave`, mode `0700`, `UMask=0077`,
  explicit `/var/lib/wave` state, restart-on-failure and journald output.
- `wave-server create-user` and `login` accept a password argument. Remove
  password positional arguments; use a transient password environment input
  and document the secure shell prompt. Do not put secrets in a systemd unit or
  sample environment file. Human client passwords are never persisted in
  profile metadata.
- `scripts/build-qxmpp-patched.sh` pins upstream QXmpp commit
  `4a2e6f122a334d17c577614f69d24000f1174ffc` and applies two checked patches.
  Add the matching reproducible build/install helper for CollabText Core commit
  `ffe9875ee35a525f422eff3c1aaee2841f55d962` (candidate tag
  `collabtext-wave-core-2026-10-11`) and build only `CollabText::Core` with
  tests/apps/Qt/file transport disabled. Preserve the exact SHA and local
  source-directory override for offline development.
- Update `docs/PILOT-RUNBOOK.md`, `docs/DEMO.md` and `docs/WHAT-WE-BUILT.md`
  around `serve`, install/config paths, secure URL, account provisioning and
  supported sandbox steps. Correct the old positional-password claim in the
  historical Stage-9 plan with a dated follow-up rather than erasing the past.

## Ordered implementation and checks

1. Add secure listener configuration and scheme policy. Tests cover missing
   certificate/key, malformed bind address, absent TLS backend, plaintext
   remote refusal, loopback `ws`, successful trusted `wss`, untrusted issuer
   and hostname mismatch. Use temporary OpenSSL fixtures with DNS SANs and a
   scoped test CA; never commit private test keys.
2. Add `wave-server serve` and remove password arguments. Test the command
   validation and that passwords do not appear in process arguments/output.
3. Install the server target, example environment, and hardened systemd unit.
   Install to a temporary prefix, check executable dependencies and run
   `systemd-analyze verify` when available. Do not enable/install system-wide.
4. Add the pinned CollabText Core build helper; exercise it with the existing
   source tree at the exact candidate commit, then configure Wave against the
   relocated package plus patched QXmpp. The script must refuse an unexpected
   SHA/tag resolution rather than silently building a different package.
5. Run a fresh isolated install under `/tmp`: provision two disposable users,
   start `wave-server serve` on loopback with a temporary locally trusted
   certificate, connect a separate `wave` client over verified `wss`, create
   an accepted conversation, restart the service on the same path and verify
   the same id/frontier from both clients. Save logs/screenshots with secrets
   omitted. Test a bad certificate and a missing-cert startup refusal.
6. Run dev build and full loopback-enabled CTest, release build/install checks,
   `git diff --check`, and verify installed files/unit/config links. Keep the
   task open if the actual WSS user flow or restart persistence fails.

## Risks and non-goals

TLS protects transport to the service; it does not make an untrusted user a
conversation member. `wave-server` still checks authentication and ACLs. The
TLS hostname must match the client URL; public operation needs user-supplied
domain/certificate and later deployment authorization. No automatic CA
acceptance, self-signed bypass, plaintext public mode, secret in argv, or
default-public bind is allowed. Do not change canonical log, ACL or federation
semantics. Backup/restore fidelity is T-1102, and an operator on a real host is
T-1106.

## Current verification checkpoint — 2026-10-14

- `CCACHE_DISABLE=1 cmake --build --preset dev -j 10` passes.
- Full loopback-enabled CTest passes 26/26, including the new remote-plaintext
  and missing-TLS-identity checks plus untrusted/trusted WSS handshake and
  login in `tst_socket`.
- Install to `/tmp/wave-t1101-install-final` places both binaries, the service
  unit and sample environment. `serve` without TLS paths exits 7 with the
  explicit missing-certificate/key diagnostic.
- `git diff --check` and `bash -n scripts/build-collabtext-pinned.sh` pass.
- A staged-root `systemd-analyze verify` passes when the installed binary and
  minimal target stubs are present; the direct host-path check correctly reports
  that `/usr/local/bin/wave-server` is not installed on this machine.
- Release install includes QXmpp's SONAME beside the binaries, uses a relative
  `$ORIGIN/../lib` RUNPATH, and `ldd` resolves `libQXmppQt6.so.10` from that
  temporary package prefix.
- `scripts/build-collabtext-pinned.sh` builds and installs the exact adopted
  Core commit from a clean source checkout; the release Wave build succeeds
  against that newly installed package.
- `scripts/t1101-smoke.py` ran with the installed release `wave-server` and
  two separate `t1101-client` processes. It created a conversation through
  verified WSS, stopped/restarted the service on the same port/data path, and
  both Alice and Bob read the same id/body at frontier 3. A subsequent
  `wave-server status` reported the same canonical id/frontier. Random account
  passwords were environment-only; the test certificate and data were confined
  to mode-0700 `/tmp` state.
- T-1101's Done-when now passes in the disposable sandbox. Real pilot
  host/domain/audience/retention choices remain pending; no real endpoint was
  used. External deployment remains T-1106's gated work.
