# wave

A reconstruction of the Google Wave *experience* — conversation and document
fused into one persistent shared object — on Qt 6, in 2026, without Wave's
protocol or its OT engine.

**Stages 0–8 passed their gates.** For the current implementation and practical
limits, read [What we built](docs/WHAT-WE-BUILT.md). Current state and development
orientation remain in [PROJECT-STATE](docs/PROJECT-STATE.md) and
[ONBOARDING](docs/ONBOARDING.md).

## Build from source

### Dependencies

- **CMake ≥ 3.19**, a **C++20 compiler**, Git, and **ccache** (the `dev` and
  `release` presets use it as the compiler launcher; remove the launcher
  variables in `CMakePresets.json` if you would rather not install it).
- **Qt ≥ 6.8** (developed against 6.11) with **Core, Gui, Widgets, Sql**
  (including the SQLite driver), **Network**, and **WebSockets**; plus **Test**
  when building the dev test suite.
- **KDE Frameworks 6**: ECM, CoreAddons, I18n, IconThemes.
- **ICU** (`uc`).
- **libargon2** development headers (`argon2.h` and `libargon2`) — required by
  `wave-server`; there is deliberately no fallback hasher.
- **Python 3**, **OpenSSL**, and IPv6 loopback (`::1`) for the local demo
  launcher.
- **Patched QXmpp 1.16.3** and the **pinned CollabText Core 0.2.0**. Neither is
  usable from a distribution package: the build expects the exact CollabText
  Core commit and the locally patched QXmpp. Both are built into
  `build-deps/` and kept out of the system prefix.

### Build and test

Build the two pinned dependencies first; each script clones, builds, and
installs into `build-deps/`:

```bash
./scripts/build-qxmpp-patched.sh
./scripts/build-collabtext-pinned.sh

cmake --preset dev \
  -DQXmppQt6_DIR="$PWD/build-deps/qxmpp/lib/cmake/QXmppQt6" \
  -Dcollabtext_DIR="$PWD/build-deps/collabtext/lib/cmake/collabtext"
cmake --build --preset dev -j 10        # always -j 10

QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure
```

`build-collabtext-pinned.sh` verifies the adopted Core tag against its expected
commit (`ffe9875ee35a525f422eff3c1aaee2841f55d962`,
`collabtext-wave-core-2026-10-11`) and refuses anything else. On a machine where
ccache cannot use its default directory, add
`CCACHE_DIR=/tmp/wave-ccache` to the build commands.

The `release` preset configures and builds the same way, without tests:

```bash
cmake --preset release \
  -DQXmppQt6_DIR="$PWD/build-deps/qxmpp/lib/cmake/QXmppQt6" \
  -Dcollabtext_DIR="$PWD/build-deps/collabtext/lib/cmake/collabtext"
cmake --build --preset release -j 10
```

## Try the local demo

After the dev build above:

```bash
./scripts/demo.py
```

The launcher opens Alice and Bob on separate providers with seeded conversations
and isolated data. Ctrl-C stops the demo; running it again preserves your edits.
Add `--carol` for a third, parent-only viewer, and `--extras` to seed six
additional conversations (useful for screenshots and for exploring a busier list).

The [demo guide](docs/DEMO.md) covers dependencies for a fresh machine,
a walkthrough, stop/reset, verification and troubleshooting. This is a local
development demo; public hosting is not configured by the launcher.

## What makes it Wave

> A conversation is not a sequence of messages delivered to mailboxes. It is a
> shared, persistent object that participants are looking at and modifying.

Consequences of taking that seriously: you can reply *inside* the thing being
discussed, old content stays collaboratively editable, adding a participant
grants access to an existing object rather than forwarding a transcript, and
unread means "activity you have not seen" — not "messages after the last one you
looked at".

## The strategy

[`wave-impetus.md`](wave-impetus.md) is the kernel, and it is worth reading in
full. [`ROADMAP.md`](ROADMAP.md) turns it into eight gated stages.

The short version: build the UX downward, protocol-upward-in-time. Six of the
seven indispensable Wave UX properties are achievable before genuine concurrent
text editing, and that gap is the whole opportunity. Federation and CRDT
collaboration arrive behind engine-neutral interfaces with explicit replay and
compatibility tests.

## For agents

Start at [`AGENTS.md`](AGENTS.md). It is the contract. [`TASKLIST.md`](TASKLIST.md)
is the queue and the only place status lives. New to the project: read
[`docs/ONBOARDING.md`](docs/ONBOARDING.md) first.

```bash
cmake --preset dev
cmake --build --preset dev -j 10        # always -j 10
QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure
```

The default build currently registers 25 CTest targets. Run the commands above for
current results; per-suite counts in older notes are historical snapshots.

```
AGENTS.md                  the contract — read first, always
ROADMAP.md                 stages 0–12 and their gates
TASKLIST.md                the queue; [ ] → [~] → [x], never deleted
wave-impetus.md            the strategy
docs/ONBOARDING.md         start here if the project is new to you
docs/PROJECT-STATE.md      where we actually are; meant to be short
docs/specs/                binding: protocol, schema, evolution path
docs/adr/                  decisions that bind future agents
docs/plans/                the how, one per stage or non-trivial task
docs/reference-notes/      digests of the fetched specs, plus reports/
docs/handoff/              newest = this project's state; older = snapshots,
                           and there are also notes to and from other projects
docs/decisions-archive.md  append-only; why a call was made
reference/                 gitignored spec mirror + a tracked index
```

```bash
./scripts/fetch-reference.sh   # ~4.8 MB of specs into reference/
```

## Licence

GPLv3. Google Wave material under `reference/` is Apache-2.0, read-only, and is
never vendored or linked. The archived Apache Wave source is AGPL-3.0 and is
studied, not forked.
