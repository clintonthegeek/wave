# What Wave is now, and what it could become

Assessment date: 2026-10-13. Task: T-910. Code baseline: `afae17b`.

## Judgment

We have built a substantial collaboration engine with a native desktop front end. The useful unit is a persistent shared conversation/document: people edit the same paragraphs, discuss them in anchored threads, change membership, and revisit its history. The log records changes to that object rather than merely storing delivered messages.

The engine is further along than the product. Collaborative text, offline queues, private authorization scopes, provider replication, attachments, search, robot credentials and a typed checklist have implementations and acceptance evidence. Several have no complete user workflow. Passing the original engineering queue means those scoped contracts were delivered; it does not establish that the application is discoverable, deployable or pleasant for everyday work.

My recommendation is to finish one coherent small-team product experience before adding another distributed subsystem. The strongest longer-term direction is a shared conversation/document service usable both as a standalone application and inside groupware. The current boundaries support that direction, but an embeddable UI and a supported integration SDK still need work.

This is our own protocol and implementation. It does not interoperate with the original Google/Apache Wave protocol, turn an XMPP room into a Wave, or automatically interoperate with ordinary XMPP chat clients.

## What is actually delivered

| Area | What exists | What a user can access today / remaining limit |
|---|---|---|
| Shared object | Titles, membership/roles, ordered blocks and independently modeled threads | New Wave, rename, participant chips, edit/insert/reply/delete/restore |
| Collaborative text | Adopted CollabText engine, durable document identities and validated text updates | Native paragraph editing; a pause/commit workflow, rather than a mature continuous rich-text editor |
| Live activity | Ephemeral draft text and displayed caret hints | Same-provider previews; no cross-provider draft relay or comprehensive presence experience |
| Inline anchors | Block identity and persistent within-block identities; lost identities detach onto the block | Ordinary paragraph replies are exposed; no complete selection-to-reply authoring workflow |
| History | Canonical events, deterministic replay, rebuildable snapshots, semantic event selection | Playback slider and next-edit/contribution/participant navigation; no polished change review or general user-facing undo |
| Asynchronous use | Inbox/Done and unread based on activity; device-local state | Functional navigation; Done/read state is per device rather than a synchronized personal mailbox |
| Offline use | Verified cache, durable outgoing batches, exact retries, catch-up-before-upload and conflict handling | Cached reads and pending-work status; not a promise that every open unsent editor buffer survives process death |
| Private conversations | Separate objects, independent ACLs and lifecycle, authorized anchor links | Existing branches render/navigate; creation and complete membership workflows need UI |
| Federation | One authoritative home, remote replicas, forwarded writes and recovery | The demo uses two real provider stacks; operational configuration is explicit and trust is default-deny |
| Search | Current and historical body search, Unicode normalization, actor-scoped results | Search UI exists; query scopes, paging and change-review integration are limited |
| Attachments | Typed digest references, immutable blobs, authenticated transfer and historical availability | Metadata rendering; no complete upload/download/open workflow |
| Automation | Scoped robot credentials, normal participant admission and canonical robot-authored events | Protocol/server capabilities; no useful bundled assistant, SDK tutorial or management UI |
| Gadgets | Closed declarative checklist schema and ordinary logged state updates | Native toggles for existing checklists; no checklist creation/item editor or general gadget ecosystem |
| Formatting | Typed content, preserved historical formats and inline formatting projection | Rendering exists; no complete bold/italic/link authoring surface |

Evidence: [practical overview](WHAT-WE-BUILT.md), [task acceptance records](../TASKLIST.md), [protocol](specs/0001-wave-0.1-protocol.md), [typed extension contract](specs/0005-stage8-typed-extensions.md), and [shell implementation](../src/shell/src/ConversationBody.cpp). “Exists” here does not mean every combination has been manually exercised.

## The architecture in plain terms

The home server authenticates people, checks membership and roles, validates a batch, assigns canonical sequence numbers and commits events. Replaying that log reconstructs conversation state. Projections, snapshots and search indexes are disposable derived views. Attachment bytes are outside the event stream; typed references in accepted history determine their authorized use.

A client keeps an accepted cache and separate device state. Its writer builds operations through a transport interface. Its source supplies views to the shell. A durable queue sits below the transport interface. Optimistic UI can show intent immediately; only the home's acceptance makes it canonical. The CRDT handles document content; it does not grant access, assign conversation order or authorize membership.

The important dependency separation is real: Core links Qt Core, the shell links Core and Widgets, and the shell does not link the store. Engine and QXmpp types stay outside those interfaces. A required seam test checks header dependencies. This is valuable architecture, although it does not prove unlimited interchangeability of implementations.

```mermaid
flowchart LR
    A[Qt client: view, writer, cache, queue] <-->|WebSocket| B[Local Wave provider]
    B <-->|HTTPS with mutual TLS: history and writes| C[Conversation home provider]
    B <-->|XMPP: discovery and notices| C
    C --> D[Canonical events and immutable blobs]
    B --> E[Verified replicas]
```

When a conversation is local to B, B is also its home; no second provider is needed. Without a server, the application can use a local authority directly. That standalone mode is different from an authenticated hosted account.

## Is it transport agnostic?

**The model and GUI are transport independent within a defined Wave contract. XMPP is not currently an alternative client transport.**

There are three distinct communication jobs:

1. Client operations, accepted events, membership announcements and drafts use `WaveTransport`. Local and WebSocket implementations are delivered. A durable decorator adds queueing without changing the writer.
2. Provider discovery, invitations and lossy invalidation use XMPP/QXmpp. `FederationAdapter` is a deliberately narrow invalidation interface, not a generic federation engine.
3. Provider history, membership inventory, forwarded batches and attachment service use mutually authenticated HTTPS. These are server-side services, separate from client transport and from XMPP notices.

Consequently, a single-provider installation does not need XMPP. A replacement client transport—local IPC, for example—is architecturally reasonable if it preserves asynchronous delivery, authentication, batch receipts, event ordering/hash verification, authorization and connection behavior. It must also supply any separate attachment/search capabilities the product expects.

Replacing XMPP discovery/notifications is also technically possible without teaching the document model a new substrate. However, XMPP is the accepted federation binding, so shipping a different binding needs a superseding design decision and conformance tests. It is not a runtime “select any federation protocol” feature.

The system remains Qt-based: its public interfaces use QObject signals and Qt value types. Transport independent does not mean language neutral or portable to a browser without an implementation of the wire protocol and document adapter.

Evidence: [composition root](../src/app/main.cpp), [transport interface](../src/core/include/wave/WaveTransport.h), [ADR 0019](adr/0019-provider-authority-and-xmpp-data-boundary.md), and [federation contract](specs/0004-provider-federation.md). ADR 0019 supersedes the older suggestion that Stage 7 would deliver `XmppTransport`.

## How federation works—and what it does not solve

Take a conversation created by Alice at Alpha, with Bob at Beta:

1. Its ID names Alpha as its immutable home. Alpha admits Bob through an ordinary logged membership change, subject to provider trust policy.
2. Beta discovers Alpha's Wave endpoint through authenticated XMPP discovery. Invitation notices are advisory: admission already occurred at the home.
3. The providers authenticate independently over mutual TLS. Beta attests its own authenticated actors; Alpha still checks the actor's current membership and role.
4. Beta fetches authorized complete history into a verified replica. It checks contiguous sequences and the hash chain before committing a page.
5. Bob connects to Beta. His edits are forwarded with unchanged actor, batch identity and operation bytes. Alpha alone accepts and sequences them. Beta copies the accepted events.
6. An XMPP invalidation prompts catch-up. Login/reconnect and periodic reconciliation also check authoritative history, so a missed notice loses immediacy rather than accepted data.

This is already federation between configured implementations, not just a future design. The demo and independent-provider tests exercise it. It is a trusted-provider network with one home per object, not decentralized multi-writer authority. If Alpha is unavailable, Beta may serve authorized verified cached history under the specified stale-membership rules, but new edits cannot become accepted until Alpha returns.

For deployment across actual organizations, each operator needs a stable provider domain, accounts, reachable services, XMPP routing/service accounts, TLS identities, certificate trust and explicit peer policy. Public client access also needs secure routing: the ordinary WebSocket listener is loopback. The normal CLI is less complete than the demo's injected library configuration, including custom XMPP trust configuration. We do not yet have a turnkey install and runbook covering all of this.

Providers can read data delivered to their members. There is no end-to-end encryption, delivered-byte recall, portable identity, home migration or multi-home failover. A hash chain verifies consistency against the expected history; it does not make a trusted home incapable of misconduct. Parent/child ACLs remain independent, including on replica and search paths.

An existing XMPP server can provide the control substrate, but it cannot replace the Wave service. Independent interoperability also remains unproven: both providers today run our implementation. A second implementation and shared wire vectors would be stronger evidence than two instances of the same code.

Moving Wave into Matrix would be a substantive authority/identity mapping project. Matrix federates room event graphs with its own state resolution, which differs from this project's single canonical home sequence. It would not automatically replace document merging. I would keep the shipped design unless a concrete deployment requirement justifies revisiting the accepted decision. [Matrix specification](https://spec.matrix.org/latest/)

## Could this be part of a groupware program?

Yes. This is one of the most promising uses: meeting notes, project discussions, shared decisions and task discussions can be the same persistent object instead of separate chat messages and documents.

There are three useful integration levels:

| Integration | Reuse | Required work |
|---|---|---|
| Companion application | Existing client/server, launched or opened from groupware | Stable conversation links, launch/open arguments and identity/session handoff |
| Native Qt module | Core/store/transport/document components, shared conversation UI | Export an embeddable conversation widget, host navigation/actions/settings, define component lifetime and identity boundaries |
| Shared backend for another UI | Wave protocol/service semantics and canonical server | Supported client SDK, document codec/adapter, auth integration and a new frontend |

The current public shell exposes `MainWindow`, a full `QMainWindow`; its panes are private. It is a library for application composition and testing, **not yet a supported drop-in conversation widget**. Qt separates main-window composition from central widgets; extracting a reusable `ConversationView`/controller while retaining the current window as a wrapper is a natural next step, but requires changing the present shell API deliberately. [Qt main-window documentation](https://doc.qt.io/qt-6/mainwindow.html)

A groupware host should own its chrome and external object links. Wave should continue to own conversation history, membership, anchors and shared document mutations. Calendar or task associations need an explicit typed contract or an external mapping, not ad hoc state written around the event log. A useful first integration would link one meeting to one conversation and expose a scoped robot that adds the meeting agenda; it need not recreate a full groupware suite.

Sharing a process is possible for local authority. Sharing server authentication is not delivered: Wave's credential store is separate from XMPP provider accounts, and neither is automatically the groupware's login. SSO/account mapping and private-scope enforcement are integration work. The repository is GPL-3.0-or-later; any packaging plan must account for that license rather than treating these libraries as license-free SDK components.

## Where it is flexible—and where it is deliberately fixed

The replaceable pieces are network delivery, view sources, search, blob transfer and the document implementation. They provide strong places to add a different frontend or backend. Replacing SQLite is possible through an implementation project, but there is no generic SQL-backend selector. Replacing CollabText also has to preserve accepted update/position formats and historical replay; the interface is a boundary, not a guarantee that engine history is interchangeable.

The model intentionally fixes one home authority per conversation, logged shared state, server authorization, stable reply identity, separate structure/content and typed data. Gadgets are a closed declarative registry with a checklist implementation; arbitrary executable plugins, HTML documents or collaborative spreadsheets are not hiding behind that label. New content types need schema, validation, replay/inversion, authorization and reader behavior before they are real extensions.

This makes the project suitable for focused collaboration products. It is not yet a general distributed application framework, document editor suite or supported third-party platform. Exposing APIs as a maintained SDK would require examples, packaging, versioning and compatibility commitments. Protocol 3 currently assumes coordinated client/provider upgrades; the earlier no-installed-population policy cannot simply be repeated once real teams accumulate history.

## Gaps and improvement priorities

### Finish the user journeys

The highest-value omissions are attachment upload/download, private-reply creation with an explicit participant picker, checklist creation/item editing, and discoverable rich-text/selection-reply commands. Add a real account/server connection flow rather than environment variables. Distinguish same-provider live previews from federated accepted edits in the interface. Make shortcuts, focus, selection/copy and error recovery understandable.

These are product tasks, not proof that the underlying security or replication layers are missing. Each should be accepted through the actual window against a real host, with another participant observing the result.

### Inspect potentially fragile paths before daily use

Two concrete code-review findings deserve targeted follow-up. They are **not reproduced new failures in this assessment**:

- The formatted-body renderer places `blockId` directly on `QTextBrowser`, but the click event filter stops at the first widget with that property and only activates an object named `blockRow`. This differs from the plain-label path repaired in T-909. Formatted paragraph click/edit needs its own gesture test.
- The asynchronous failure path explicitly withdraws pending root contributions without restoring their text to the composer, while a single reply is restored to its anchored editor. That appears to leave rejected contribution recovery weaker than reply recovery. Reproduce a server refusal during an actual contribution and preserve recoverable text.

Sources: [row rendering and event filter](../src/shell/src/ConversationBody.cpp) and [submission failure handling](../src/shell/src/ConversationPane.cpp). Formatting preservation when editing typed bodies and link navigation also need gesture-level checks; rendering alone does not establish safe authoring.

### Make collaboration legible

The text engine can merge changes, but users need to understand who changed what. Improve contributor attribution, recent-change highlighting, diffs, navigation to unread changes and conflict/pending explanations. Decide which edits autosave, what Escape cancels and whether user-facing undo reverses an accepted operation or only the current local buffer. Replay and invertibility do not themselves supply a complete undo policy.

Cross-provider draft awareness is a distinct feature still absent. If added, it needs bounded ephemeral delivery, exact-object ACL enforcement, withdrawal/session-expiry behavior and no durable history. It should not be disguised as another canonical edit stream.

### Establish an operating envelope

Build a supported single-provider pilot with secure remote client access, credential handling, service supervision, coherent backups of events/blobs/credential/producer state, restore verification, diagnostics and upgrade procedures. Then document two real providers on separate machines/networks. Measure recovery and error behavior rather than assuming the local demo proves public deployment.

Measure large conversations, long histories, many users and attachment volumes. The body currently rebuilds widget rows on render, and provider history pages are small with per-request connection closure. Those are identifiable pressure points, not measured bottlenecks. Profile before replacing them. Blob transfers are bounded but not a complete resumable streaming UX. Indefinite history/blob retention is also a policy and capacity issue: soft deletion is not erasure, and compaction is outside the current contract.

### Build confidence beyond feature counts

T-909's actual three-client gestures caught failures that earlier fixture/direct-method checks missed. Keep that standard. Cover formatted content, keyboard-only use, narrow windows, long paragraphs, typing during remote edits/deletes, revoked access, process restart and network interruption through the real UI. Review accessibility, high-DPI rendering and selection/copy. Qt portability alone is not evidence for supported Windows/macOS packages; validate each platform before claiming it.

The last completed behavioral baseline is 25/25 required CTest targets, dev/release builds, and the native/offscreen gesture evidence in [T-909](plans/2026-10-13-t909-document-gestures.md). This assessment did not rerun those tests or conduct a security audit, load test or full UI sweep. Existing acceptance evidence is useful but scoped.

## Recommended next sequence

1. **Daily-use product pass:** address the two recovery/gesture risks, complete attachments/private/checklist workflows, add connection onboarding and run a sustained small-team dogfood trial. Gate: people accomplish these tasks without seed scripts or developer help.
2. **Supported single-provider pilot:** secure deployment, backup/restore, diagnostics, upgrades and measured limits. Gate: a fresh operator deploys it and restores real pilot data from the runbook.
3. **Choose the primary product direction:** standalone collaboration app or embedded groupware module. For embedding, extract a supported widget/controller and demonstrate one meeting/project integration without importing store details into the UI.
4. **Operational federation:** run separately administered providers, prove outage/revocation/recovery on real networks, improve trust/account tooling and eventually prove independent wire interoperability.
5. **Selective new capabilities:** cross-provider awareness, richer change review, useful robots and more typed widgets, chosen from actual usage. Portable identity, home migration, encryption and failover each require a fresh architectural decision rather than being treated as routine UI work.

No new implementation roadmap is adopted by this report. These are recommendations for the next queue. The central opportunity is to make the existing shared-object model useful in daily work; the clearest current shortfall is the distance between implemented capabilities and complete, trustworthy user workflows.
