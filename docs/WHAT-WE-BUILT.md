# What we built

We built a native Qt conversation/document application and its own server,
protocol, persistent history, and provider replication layer. It reconstructs
Wave's interaction model: a named shared object whose paragraphs, replies,
participants and embedded data change together. It does not implement Google's
original Wave protocol, import its server, or reproduce its browser UI.

For a deeper assessment of transport flexibility, federation, embedding and
next priorities, read the [architecture and product review](ARCHITECTURE-AND-PRODUCT-REVIEW.md).

Start with the [local demo](DEMO.md). It supplies the infrastructure that the
ordinary executables expect an operator to configure.

## What you can do today

| Capability | Delivered surface and practical limit |
|---|---|
| Persistent shared conversations | Three-pane native desktop UI; New Wave, titles, participant chips, inbox and per-device Done/read state |
| Editable content and inline threads | In-place edits, insertion, replies, soft delete/restore, same-provider live draft previews, and shared text through the adopted CollabText engine |
| History | Replay the same document at a sequence; next edit/contribution/participant controls; snapshots are rebuildable caches |
| Offline operation | Accepted local caches and durable outgoing work, with reconnect/merge handling; the demo supervisor currently stops all processes together |
| Private branches | Create a private child from a root paragraph, choose parent participants or invite by address, and navigate through an authorized anchor link; the server keeps an independent ACL and parent-only users do not receive child membership |
| Federation | Different providers authenticate their own users, forward remote writes to the conversation's home, and replicate authorized history; explicitly configured provider trust; ephemeral drafts are not relayed between providers |
| Search | GUI search over current state and history with actor-scoped results; removed/private content is subject to current authorization |
| Checklists | Create and edit a checklist in the GUI, with native checkboxes and revision-checked typed state in the ordinary log; the demo also seeds one |
| Attachments | Upload a file from the GUI, render its typed reference, and save authorized bytes; immutable blob storage and replay APIs retain the exact content digest |
| Robots | Scoped authenticated credentials and ordinary event-log contributions; developer/server API rather than a robot-management UI |

The seeded demo is useful for exploration; [Stage 9's empty-account walkthrough](STAGE-9-USER-TEST.md)
is the acceptance path for creating content and using the delivered workflows
without seed scripts. Agent automation and captures remain separate from the
user's hands-on result.

## Why the parts exist

**Qt client:** renders conversations through `ConversationSource` and submits
intent through `ConversationWriter`/`WaveTransport`. With `--server`, it talks
WebSockets and retains a local cache plus device state. Without a server it
becomes its own local authority; that mode does not authenticate an account.

**Wave server:** authenticates users, enforces membership and roles, validates
operations, assigns canonical sequence numbers and commits SQLite event history.
Client optimism is immediate presentation; acceptance comes from this host.
Each conversation's home provider is named in its id. An authorized remote
provider maintains replicas; it does not become a second authority for that
conversation.

**CollabText:** supplies shared-text document identities and updates behind the
`Document` adapter. It resolves document changes; it does not decide membership,
conversation ordering, thread structure, or event-log authority.

**QXmpp:** supplies provider discovery, routing, invitations and invalidation
notices. The Wave client is not an XMPP chat-room client. Conversation history
and remote writes travel over a separate mutually authenticated HTTPS provider
service; XMPP notices schedule authoritative reads. End-user Wave authentication
uses the Wave server's credential store, separately from XMPP provider accounts.

**SQLite and blobs:** the home provider's event log is canonical. Conversation
projections, search indexes and snapshots are derived views. `local.db` holds
per-device state and outgoing work; `server.db` holds credentials. Attachment
bytes live outside events, referenced by content digest and protected by the
conversation ACL. Revocation prevents future disclosure; it cannot recall
bytes already delivered to a device.

The six major replaceable seams are `WaveTransport`, `Document`,
`FederationAdapter`, `ConversationSource`, `AttachmentTransfer` and
`ConversationSearch`. Store, engine, widgets and network implementations stay
behind those boundaries. [The core guide](../src/core/README.md) describes them.

## Run a standalone single server

This is enough for two users on one machine; XMPP is optional until you federate.
Use an absolute data path and keep it separate from the demo:

```bash
export WAVE_SERVER_DATA="$PWD/my-wave-server"
export WAVE_HOST=waves.local
python3 - <<'PY'
import getpass, os, subprocess
env = os.environ.copy()
env["WAVE_ADMIN_PASSWORD"] = getpass.getpass("Disposable account password: ")
subprocess.run(["./build-dev/bin/wave-server", "create-user", "me@waves.local", "Me"],
               env=env, check=True)
PY
./build-dev/bin/wave-server listen 8080
```

In a second terminal:

```bash
WAVE_ACTOR=me@waves.local WAVE_PASSWORD=local-example-password \
WAVE_HOST=waves.local ./build-dev/bin/wave --server ws://127.0.0.1:8080
```

Use New Wave to create content. Create a second user with the same server-data
setting, add their address to the wave, and launch that client with separate
`XDG_DATA_HOME`, `XDG_CONFIG_HOME` and `XDG_CACHE_HOME` roots, as the demo does.
Two processes using one cache directory are not separate devices.
The server administration CLI accepts passwords only through the transient
`WAVE_ADMIN_PASSWORD` environment variable, never as command-line arguments.
`wave-server --help` lists available administration commands. `wave --help` lists
client options.

For a secure single-provider endpoint, use `wave-server serve` with
`WAVE_CLIENT_TLS_CERT`, `WAVE_CLIENT_TLS_KEY`, and optional
`WAVE_CLIENT_BIND_ADDRESS`/`WAVE_CLIENT_PORT`. The secure listener fails closed
when the certificate or key is absent. Clients permit plaintext `ws://` only
for loopback addresses; remote endpoints require verified `wss://`.

For a real federated installation you must additionally operate XMPP servers,
provision `wave-provider@<domain>` accounts, configure publicly reachable service
endpoints and TLS identities/authorities, and explicitly trust peer domains.
The normal server composition root reads:

| Setting | Purpose |
|---|---|
| `WAVE_HOST` | Stable authority domain used in conversation ids |
| `WAVE_XMPP_PASSWORD` | Provider service-account credential; enables federation setup |
| `WAVE_XMPP_SERVER_HOST`, `WAVE_XMPP_SERVER_PORT` | Optional explicit XMPP client connection route |
| `WAVE_PROVIDER_ENDPOINT` | Advertised absolute HTTPS service URL |
| `WAVE_PROVIDER_SERVICE_PORT` | Optional service listener/advertised port override |
| `WAVE_PROVIDER_TLS_CERT`, `WAVE_PROVIDER_TLS_KEY` | Provider TLS identity |
| `WAVE_PROVIDER_CLIENT_CA` | Trusted provider client certificate authorities |
| `WAVE_TRUSTED_PROVIDERS` | Comma-separated explicit trust allowlist; default deny |

See the [federation spec](specs/0004-provider-federation.md) and
[server entry point](../src/server/src/main.cpp) for exact contracts. The demo
injects its local certificates directly into library configuration. The normal
server entry point does not currently offer a separate custom XMPP CA file
setting; its XMPP server certificate must be trusted by the configured/system
TLS trust store. Client WebSockets currently listen on loopback, and public
client access needs separately configured secure routing. This repository has
no turnkey public hosting, account onboarding, installer or operations service.

## How much confidence to put in it

Stages 0–8 have recorded automated gates, but a completed engineering queue
is not the same thing as a polished, deployed product. The useful next measure
is whether the [walkthrough](DEMO.md) behaves convincingly on your desktop.
The kit's `verify` command checks a real authenticated remote contribution, CollabText edit and replica
convergence; `start --capture` opens and captures the actual application.
The broader tests cover protocol, replay, isolation, CRDT adoption, offline
recovery, extensions and federation. Neither test counts nor PNG captures
substitute for watching and using the live experience.
