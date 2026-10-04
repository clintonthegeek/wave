# Reference corpus

Everything in this directory except `README.md` is a **local, gitignored mirror**
of third-party specifications. Re-fetch it on any machine with:

```bash
./scripts/fetch-reference.sh
```

Nothing here is committed, and **nothing here may be imported, vendored, or
linked against in shipped code.** These are read-only inputs. Where we need a
behaviour from one of these specs, we restate it in our own words in
`docs/reference-notes/` or `docs/specs/`, and that restatement becomes the
binding document.

Verified 2026-10-04.

---

## Tier 1 — Google Wave specifications (read these before designing anything)

Fetched from the Apache Software Foundation's retained copy of the incubator
repository. These are the primary sources for the concepts Wave is built on.

| File | What it defines | Why we care |
|---|---|---|
| `wave-specs/wavespec.rst` | Federation Protocol: waves, wavelets, providers, hosts, documents, operations | The host/participant/replica model is the one part of Wave we intend to reproduce faithfully (stage 7) |
| `wave-specs/convspec.rst` | Conversation Model: blips, threads, the conversation manifest, inline replies, private replies | The manifest-as-separate-document decision is load-bearing for our whole model |
| `wave-specs/client-server-protocol.rst` | Client/server protocol: the websocket-style request/response framing | The stage-2 sync API is a deliberate simplification of this |
| `wave-specs/operational-transform.rst` | Why Wave used a client/server OT with a **single authoritative host** | Explains the lock-free optimistic-UI property, and why we are *not* doing this first |
| `wave-specs/access-control.rst` | Role-based wavelet access (`BOTH`, `EDIT`, `READ`, `DENY`) | Reference for our stage-6 ACL work |
| `wave-specs/attachments.rst` | Attachment blobs and their lifecycle | Reference for stage 8 (typed document nodes) |
| `wave-specs/google-wave-architecture.rst` | Google's own description of the service layering | Sanity-check on our component boundaries |
| `wave-specs/waveidspec.rst` | `waveletid+domain@example.com` id grammar | Reference for our stage-7 `uuid@host` ids |
| `wave-specs/waveschema.rnc` | RELAX NG schema for the federation wire format | Only needed if we ever speak the old protocol |
| `wave-specs/faq.html`, `wave-specs/model-code-walk.html` | Apache Confluence wiki: the "why isn't this HTML?" answer, and a code-level tour of the OT stack | Useful intuition; the wiki is the only surviving prose |

**Not cloned:** `https://github.com/apache/incubator-retired-wave`. It is
AGPL-3.0 and retired. We study it, we do not fork it and we do not link it. If
you need to consult it, clone it outside this repo (e.g. `~/src/ref/`) and
leave it there.

## Tier 2 — XMPP (the intended federation/identity substrate)

| File | Use |
|---|---|
| `xmpp/xep-0060-pubsub.html` | PubSub — named nodes, publishers, subscribers, event broadcasts. The best structural match to "subscribe to changes in a hosted object" |
| `xmpp/xep-0313-mam.html` | Message Archive Management — server-side archived history, synchronised retrieval |
| `xmpp/xep-0198-stream-management.html` | Stanza ack + resumption; candidate for reconnect handling |
| `xmpp/xep-0334-smacks.html` | XMPP management of the server-server stream |
| `xmpp/xep-0045-muc.html` | MUC. Read specifically to understand what we are *rejecting* as the canonical data model |

## Tier 3 — Matrix (the alternative we are deferring)

| File | Use |
|---|---|
| `matrix/matrix-client-server-api.html` | The full client/server API (~3 MB). Custom event types make `com.example.wave.*` plausible |
| `matrix/matrix-spec-index.html` | Index, for locating other appendices |

Matrix's room-state resolution is **not** a collaborative-text conflict
resolver. Re-read `docs/adr/0002-federation-substrate-xmpp.md` before revisiting.

## Tier 4 — Google blog posts (historical context only)

| File | Use |
|---|---|
| `blog/google-2009-launch.html` | The original product framing — conversation + document fusion, inline replies, playback |
| `blog/google-2010-shutdown.html` | The 2010 wind-down. Useful only as a reminder that a project can be technically successful and still die on adoption |

---

## Local references (not fetched, already on this machine)

- **CRDT engine:** `~/dev/collabtext` — `Buffer` (RGA-style text CRDT), `IdList`
  (ordered-list CRDT), `OpStream` (transport-agnostic op boundary), plus an
  identity/signing module. Specs in `~/dev/collabtext/docs/`. This is the
  intended substitute for OT at stage 4; Yjs is the fallback if it does not fit.
- **Qt 6.11.2**, ECM 6, KDE Frameworks 6 — installed system-wide.
- **KDE sources:** `~/src/kde/src/<repo>` if present (for reference lookups on
  widget behaviour). Do not clone from invent.kde.org.

## Reading order for a new agent

1. `wave-impetus.md` — the strategy this project follows
2. `docs/reference-notes/wave-model.md` — the distilled model, and what we keep
3. `docs/adr/0004-crdt-engine-gated-not-chosen.md` — current position on the CRDT engine
4. `docs/adr/0002-federation-substrate-xmpp.md` — why XMPP and not Matrix/MUC
5. `docs/reference-notes/conversation-and-federation.md` — deep digest, incl. the
   corrections register against `wave-model.md`
6. `docs/reference-notes/sync-and-xmpp.md` — client/server protocol and the XEPs
7. The Tier 1 spec you need for the task in front of you

## One thing the digests found that is easy to miss

**`wave-specs/wavespec.html` contains Appendix B: the `federation.protodevel`
protocol-buffer definitions.** `wavespec.rst` only `include::`s them, so the
reStructuredText we fetch has **no wire format at all**. The HTML render does.
Read it before designing any stage-7 wire format.