# T-1007 — Connect and switch accounts without environment variables

**Status:** In progress · **Date:** 2026-10-14
**Governing:** T-1007, Stage 9 in [ROADMAP](../../ROADMAP.md), the composition
root in `src/app/main.cpp`, and per-device state ownership in
[schema 0002](../specs/0002-wave-0.1-sqlite-schema.md) §2.

## Objective

Let a user open Wave, select or enter a local/server profile, authenticate to an
existing account, and switch profiles without editing shell configuration. Each
profile owns a separate cache, local read state, outgoing queue and document
producer authority. A password is held only by the active transport in memory;
neither password nor bearer token is persisted.

## Baseline behavior and boundaries

- Before T-1007, `src/app/main.cpp` required `WAVE_ACTOR`; server mode also
  required `WAVE_PASSWORD`. Endpoint selection was `--server`/`WAVE_SERVER`
  and the new conversation host was `WAVE_HOST`.
- Before T-1007, one application-wide `AppDataLocation` contained `wave.db`,
  `local.db` and producer state, independent of the actor or endpoint. The
  profile UI now uses UUID-scoped directories; only CLI/environment automation
  keeps that original root.
- `WebSocketTransport` negotiates login and retains its session token for
  reconnect in memory. It now reports generic, credential-safe connection
  problem categories through `WaveTransport` and `QueuedWaveTransport`.
- `waveshell` must remain free of `Wave::Store`, `Wave::Wire` and profile
  persistence. Session composition and profile selection belong in `src/app`;
  connection failure categories belong on the transport seam.
- Existing CLI/environment automation must keep its current arguments and its
  current legacy data directory. The profile UI uses new per-profile directories
  under the application data root; it neither migrates nor merges the legacy
  demo database.

## Implementation path

1. Add an app-local `ConnectionProfile` and settings-backed catalog containing
   only a stable profile id, display name, actor address, endpoint and explicit
   local/server mode. Store no password, session token or other bearer material.
2. Add a startup dialog for selecting/creating profiles. Local mode is explicit
   and disables endpoint/password controls; server mode requires an endpoint,
   actor and transient password. Save metadata only after the user accepts.
3. Scope app composition to one profile session at a time. Use one stable
   profile-id directory for its `wave.db`, `local.db` and producer state. Destroy
   the current window and transports before opening another profile so two
   sessions cannot concurrently write one profile's producer state.
4. Add a Local-menu “Switch account…” action. It opens the same dialog, leaves
   the current session untouched on Cancel, and replaces it only after a valid
   profile form is accepted. A returning server profile always asks for its
   password again.
5. Add a small transport-neutral connection-problem enum/signal and forward it
   through `QueuedWaveTransport`. Map endpoint unavailable, login refused,
   incompatible protocol and invalid endpoint to actionable, secret-free shell
   status messages. Keep server refusal content constant: tell the user to check
   the endpoint/account/password without claiming which credential was wrong.
6. Preserve `--server`, `--open`, `--capture`, `--self-test`, and the existing
   `WAVE_*` automation path. When automation configuration is present, bypass
   the profile dialog and retain the legacy data path. Do not put passwords on
   the command line or print them in diagnostics.
7. Test profile metadata round-trip and secret absence, local/server dialog
   modes, distinct profile directories and producer identities, and a real
   local-server login from an empty catalog. Exercise wrong credentials and an
   unreachable endpoint, Cancel/switch behavior, profile restart and account
   isolation. Capture a native display of the startup form and record its
   dimensions/scaling.

## Evidence so far

- `ProfileCatalog` persists profile id, label, actor, endpoint, conversation
  host and local/server mode. Its value type has no credential field; the GUI
  password stays in the dialog result and active transport. Server URLs with
  user information, query strings or fragments are rejected so endpoint
  metadata cannot smuggle secrets into settings.
- A fresh GUI profile authenticated as the existing demo Alice account against
  `wave-demo-host`; the authenticated window showed the seeded Welcome and
  private-child conversations. The password was absent from `profiles.ini`.
- An actual GUI wrong-password attempt displayed the generic recovery message;
  Switch account accepted the correct password and opened the same account. Both
  entered passwords were absent from `profiles.ini`. The error capture at
  [`t1007-auth-recovery-xvfb.png`](../images/t1007-auth-recovery-xvfb.png)
  confirms the whole message fits in the status bar.
- A GUI flow created Alice and Bob local profiles, switched accounts, and
  restarted into Bob. Their separate `wave.db` files appeared beneath distinct
  UUID profile roots. `tst_profiles` also opens two `LocalStore`s and proves
  they mint different document producer identities for the same stream. A
  separate GUI check cancelled account switching and confirmed Alice's active
  window remained open.
- Wrong-password and unreachable-endpoint outcomes are tested through the real
  WebSocket transport seam. Shell tests prove actionable, secret-safe feedback
  survives the Offline status refresh and clears after reconnection. The Local
  menu switch action is tested; the GUI cancel check confirmed the existing
  account window remained open.
- `WAVE_ACTOR=automation@example.test wave --self-test` still opens the legacy
  application data root (`wave/wave.db`), without using a profile directory.
  The existing `--server`, `--open` and `--capture` parser path is unchanged.
- The profile dialog was driven and captured in an isolated Xvfb display at
  640×480, 1× device scale; the form itself rendered at 440×344. See
  [`t1007-profile-dialog-xvfb.png`](../images/t1007-profile-dialog-xvfb.png).
  The native display is inaccessible in this environment (`xdpyinfo` cannot
  open `DISPLAY=:1`), so the planned native-display capture and scaling review
  remain outstanding.
- Dev and release builds pass; the final full dev CTest run passes 26/26. The
  unreachable-endpoint test stops its expected reconnect loop after observing
  the generic problem. `git diff --check` is clean.

## Remaining gate

T-1007 remains `[~]` until a user with a native desktop reviews the startup form
and switch flow, records the actual display dimensions/scaling, and confirms the
layout is usable there. This review does not require a new model decision.

## Escalation boundary

No account signup, password/token persistence, OS credential-store selection,
SSO or cross-provider identity mapping is included. If the current transport
cannot provide useful generic login/connection outcomes without exposing
credential details, stop and amend the seam contract before adding a widget-side
transport cast.
