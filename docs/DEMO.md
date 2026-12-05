# Try Wave locally

Wave is a native Qt desktop application for a conversation that is also an
editable shared document. This kit gives you two actual client windows, two
independent provider stacks, and something to explore immediately.

From the repository root, with the dev build available:

```bash
./scripts/demo.py
```

Add `--extras` to seed six additional conversations alongside the two the
walkthrough uses. Alice's window connects to `alpha.localhost`; Bob's connects to
`beta.localhost`. Both automatically open **Welcome — shared across providers**.
Their window titles identify the local account; participant chips show the group; their status bars report server
connection state. Arrange the windows side by side. If you have no graphical
desktop, use the capture command below instead.

This is an authenticated capture of the actual application with the fresh seed:

![Alice's real Qt client showing the shared document, inline reply, checklist and private branch](images/local-demo.png)

## First build

On the current development machine, these commands reuse the configured
dependency paths:

```bash
cmake --preset dev
cmake --build --preset dev -j 10
./scripts/demo.py
```

The launcher needs Python 3, OpenSSL, IPv6 loopback, and an available `::1:5269`.
It runs on Linux and uses `flock` to prevent two supervisors using the same data.
All other listener ports are chosen automatically. It does not edit DNS,
`/etc/hosts`, system services, or your normal Wave configuration.

For a single-provider secure-service check that uses the installed server and
separate WSS client processes, follow the **Verify the packaged WSS/restart
path** procedure in the [pilot runbook](PILOT-RUNBOOK.md#verify-the-packaged-wssrestart-path).
It provisions disposable accounts and does not use the federation demo state.

On another machine, install Qt (Core, Gui, Widgets, Sql with SQLite driver,
Network and WebSockets; Test for dev tests), KDE Frameworks 6 (ECM, CoreAddons,
I18n and IconThemes), ICU, Argon2 development headers, CMake, a C++20 compiler,
and ccache. The project currently requires Qt >= 6.8 and is developed on 6.11.
You also need the **exact adopted CollabText Core package**, described in the
[Stage-4 integration plan](plans/2026-10-10-t406-collabtext-integration.md), and patched
QXmpp; a stock QXmpp package is insufficient for the demonstrated S2S path.

```bash
./scripts/build-qxmpp-patched.sh
./scripts/build-collabtext-pinned.sh
cmake --preset dev \
  -DQXmppQt6_DIR="$PWD/build-deps/qxmpp/lib/cmake/QXmppQt6" \
  -Dcollabtext_DIR="$PWD/build-deps/collabtext/lib/cmake/collabtext"
cmake --build --preset dev -j 10
```

The CollabText helper verifies and builds the adopted pinned Core commit. If
ccache cannot write its normal cache in a restricted environment,
prefix the build command with `CCACHE_DIR=/tmp/wave-ccache`.

## Ten-minute walkthrough

1. **Edit the object.** In Alice's window, click the picnic paragraph and change
   “Sunday” to “Monday”. Pause typing: edits to an existing paragraph autosave after about 750 ms; Enter
   also commits, Escape closes the editor. Watch Bob's same paragraph change.
   Try editing in Bob's window too. His submission travels through Beta to Alpha, where the
   canonical history is committed, then returns to the replicas.
2. **Reply where the subject is.** Hover a paragraph or Tab to it to reveal **Reply**,
   **Insert below**, and **Delete** in a separate row below the text, keeping its
   reading width unchanged. Press Enter on a focused paragraph to edit it, or Tab
   through its actions without using the mouse. Reply and press Enter; typed reply
   text stays in its editor until submitted and is not autosaved. New paragraphs
   are submitted from the composer and are not autosaved either. The contribution
   appears beneath that paragraph in both windows. Insert a paragraph above it
   elsewhere; the reply remains attached to its block. Delete the anchor:
   it becomes a tombstone and keeps the reply. Restore brings it back.
   Cross-provider draft previews are not currently relayed: Bob sees accepted
   autosaves, not Alice's provisional keystrokes. To see same-provider live
   drafts and privacy directly, start with `./scripts/demo.py --carol`.
   Carol's extra window connects to Alpha, sees Alice's provisional text in the
   parent, and has neither the private-child list entry nor its anchor link.
3. **Use a shared widget.** Tick an item under **Try the demo**. The other
   window should show the accepted checkbox state. The checklist is typed data
   in the same history as text, not a separate widget database.
4. **Look backward.** Drag the playback slider left. Find the earlier picnic
   paragraph mentioning Saturday; later it changes to Sunday. **Play** walks
   the history, and the small buttons offer **Next edit**, **Next contribution**,
   and **Next participant change** via their tooltips. Return to the rightmost
   position to edit again. Historical views are read-only.
5. **Search what used to be there.** Search for `Saturday` in the left pane.
   The search includes current state and history, so the seeded older text
   should appear even though the current paragraph says Sunday (or Monday).
6. **Create and open a private branch.** Alice can create a private reply from a
   root paragraph, select parent participants, and invite additional addresses.
   Choose Bob and give it a short title. Only Alice and Bob should receive its
   list entry and anchor link; Carol remains a parent-only participant. The
   headless verifier logs in as Carol and confirms her membership inventory
   contains only the parent. The existing ACL tests cover other routes; this one
   check alone is not proof of every security property.
7. **See per-person inbox state.** In Bob's window click **Done**; this files
   that wave and advances Bob's read cursor. Opening a wave alone does not mark
   it done. Make another contribution in Alice's window and inspect Bob's Inbox
   for renewed activity. Alice's read state is independent.
8. **Create your own.** Use **New Wave** in Alice's window, name it, and add
   `bob@beta.localhost` via the participant strip's add chip. Bob should receive
   the same conversation and its history through his own provider.

The repaired hover controls preserve the paragraph's width. This native
capture follows real Alice/Bob edits and three Carol deletion gestures:

![Hover actions below the paragraph after the three-client gesture test](images/document-actions.png)

The supervisor stops providers and clients together. A dedicated interactive
network-interruption control is not included in this kit; offline/reconnect
behavior is exercised by `tst_offline_window` and the interruption cases in
`tst_socket`. Closing a window is not proof of offline editing.

After rebuilding a running demo, stop its old clients with Ctrl-C in the
launching terminal and run the launcher again to load the new binaries. This
preserves accepted conversations. Stop the demo before running federation
CTest targets, which also use the local S2S port `::1:5269`.

## Stop, restart, reset, verify

Keep the launching terminal open. **Ctrl-C** stops the supervisor, clients and
providers. Closing both client windows also stops the providers. Accepted data
is retained. Running the same command again reopens it, without reseeding or
replacing your edits. Ports and short-lived TLS certificates are recreated.

```bash
./scripts/demo.py status
./scripts/demo.py verify             # no windows; adds one accepted Bob contribution
./scripts/demo.py start --capture    # real client windows, PNG captures, then exit
./scripts/demo.py --extras           # richer seed: six additional conversations
./scripts/demo.py reset              # when stopped: remove only the .demo installation
./scripts/demo.py                    # fresh seed after reset
```

Run `verify` twice to exercise reopening the saved logs. It waits for authorized
replicas, authenticates Bob over Beta's consumer WebSocket, appends through the
remote write path, edits that new block with a CollabText update minted from a
fresh authenticated client cache, checks all three committed frontiers converge, and logs in as
Carol to check child exclusion. Captures are `.demo/alice.png` and
`.demo/bob.png` (plus `.demo/carol.png` with `--carol`); logs are beside them. Capture success proves startup/rendering,
not every gesture in the walkthrough. Use `--build-dir build-release` to run
the release binaries after building that preset.

## What is running and where data lives

The Python supervisor runs one **demo host process** and two separate production
`wave` client processes. The host constructs two independent production server
stacks in that process, each with its own event store, user store, transport,
WebSocket listener, HTTPS service and replica synchronizer. Two embedded QXmpp
servers and a local S2S routing proxy provide the otherwise external XMPP
infrastructure. XMPP S2S and mutual TLS HTTPS really cross sockets; these are
not two clients attached to one store. Process-failure isolation between the
providers is not demonstrated by this arrangement.

```text
Alice Qt client -- WebSocket --> Alpha: canonical home of seeded conversations
                                  |  XMPP: discovery and invalidation
                                  |  mutual TLS HTTPS: authorized history/writes
Bob Qt client   -- WebSocket --> Beta: authorized replicas; forwards Bob's writes
```

Everything is under the gitignored `.demo/` tree:

| Path | Meaning |
|---|---|
| `alpha.localhost/wave.db` | Canonical event log for the seeded conversations |
| `beta.localhost/wave.db` | Beta's replicas, and canonical log for waves Bob creates at Beta |
| each provider's `server.db` | Hashed user credentials and sessions |
| each provider's `attachments/` | Content-addressed attachment bytes |
| `clients/alice/`, `clients/bob/` | Separate XDG data/config/cache roots; client `wave.db` caches and `local.db` device state |
| `host.log`, `alice.log`, `bob.log` | Startup and runtime diagnostics |
| `endpoints.json` | Current automatically assigned WebSocket ports |

Demo credentials are deliberately known: `alice@alpha.localhost` / `demo-alice`,
`bob@beta.localhost` / `demo-bob`, and `carol@alpha.localhost` / `demo-carol`.
The XMPP account password is also a demo-only constant. All listeners are
loopback-only. This is a local demonstration, not a public deployment preset.

If startup fails, read `.demo/host.log` first. `::1:5269` already in use means
another demo or XMPP listener is running. A TLS/discovery timeout can indicate
an unpatched QXmpp build. If a window fails, read its client log; “could not
connect to display” means use a desktop session or `start --capture`. Stop and
reset only when you intend to discard the demo installation.

See [What we built](WHAT-WE-BUILT.md) for the scope and standalone server setup.
