# adr

Architecture decision records. Each one binds future agents. **An ADR is not
advice.** If your change contradicts one, stop and follow the
"When you disagree" section of [`../../AGENTS.md`](../../AGENTS.md).

| # | Title | Status |
|---|---|---|
| [0001](0001-collapse-wave-wavelet-split.md) | Collapse the wave/wavelet split at stage 0 | accepted |
| [0002](0002-federation-substrate-xmpp.md) | Federation substrate: XMPP, not Matrix, not MUC | accepted; `XmppTransport` consequence partly superseded by 0019 |
| [0003](0003-crdt-not-ot.md) | CRDT at stage 4, not operational transformation | **superseded by 0004** |
| [0004](0004-crdt-engine-gated-not-chosen.md) | CRDT engine is gated, not chosen; collabtext pending named fixes | **superseded by 0005** |
| [0005](0005-crdt-alternatives-rejected.md) | CRDT alternatives rejected; the gate itself needs revisiting | accepted |
| [0006](0006-foundation-contracts.md) | Foundation contracts before stage 1 | accepted |
| [0007](0007-gui-reads-through-a-conversation-source.md) | The GUI reads through `ConversationSource`, not storage | accepted |
| [0008](0008-the-open-wave-is-a-document.md) | The open wave is a document | accepted |
| [0009](0009-anchor-identity-detaches-onto-the-block.md) | A within-block anchor is an identity; losing it rehomes the reply onto the block | accepted |
| [0010](0010-stage4-delta-and-inline-reply-atomicity.md) | Stage-4 deltas and atomic inline reply creation | accepted |
| [0011](0011-scoped-document-producers.md) | Scoped document producer identities | accepted |
| [0012](0012-producer-counter-exhaustion-sentinel.md) | Producer counter exhaustion sentinel | accepted |
| [0013](0013-neutral-document-update-surface.md) | Engine-neutral document update surface | accepted |
| [0014](0014-no-pre-adoption-protocol-compatibility.md) | No pre-adoption protocol compatibility obligation | accepted |
| [0015](0015-inline-format-span-identities.md) | Inline formatting uses identity-bounded spans | accepted |
| [0016](0016-offline-queue-and-snapshot-frontier.md) | Offline queue and accepted snapshot frontier | accepted |
| [0017](0017-durable-queue-progress-and-reconnect.md) | Durable queue progress and reconnect | accepted |
| [0018](0018-private-subconversations-are-independent-acl-scopes.md) | Private sub-conversations are independent ACL scopes | accepted |
| [0019](0019-provider-authority-and-xmpp-data-boundary.md) | One home authority; XMPP is control and invalidation | accepted |
| [0020](0020-stage8-typed-extension-boundaries.md) | Stage 8 adds typed extensions without a second state model | accepted |
| [0021](0021-attachment-transfer-seam.md) | Attachment bytes use a dedicated transfer seam | accepted |
| [0022](0022-conversation-search-seam.md) | Search uses a separate actor-scoped read seam | accepted |
| [0023](0023-full-unicode-search-folding.md) | Search uses ICU full Unicode case-folding in the store | accepted |
| [0024](0024-robot-credential-sessions.md) | Robots authenticate through scoped service credentials | accepted |
| [0025](0025-semantic-playback-read-seam.md) | Semantic playback is an authorized read seam | accepted |
| [0026](0026-provider-service-requires-protocol-3.md) | Provider service requires protocol 3 | accepted |
| [0027](0027-rejected-batch-recovery-and-dependency-barriers.md) | Rejected batches recover through explicit replacement/discard barriers | accepted |
| [0028](0028-typed-body-text-replacement-safety.md) | Typed bodies cannot fall back to plain-text replacement | accepted |
| [0029](0029-batch-durability-progress-signal.md) | Batch durability has a payload-free, batch-correlated signal | accepted |
| [0030](0030-replicas-forward-anchored-child-creation-to-home.md) | Replicas forward anchored child creation to the parent home | accepted |

## How to write one

Number is sequential and **never reused**. Filename is
`NNNN-kebab-title.md`. Status is `proposed`, `accepted`, or `superseded`.

Superseding does not edit the old record. The old one gains a line at the top:

```
**Status:** superseded by [ADR 0004](0004-crdt-engine-gated-not-chosen.md) · **Date:** 2026-10-04
```

Superseded records stay readable. Knowing what we chose *against*, and why, is
what stops the same proposal arriving every fourth session.

Sections: Context (the forces), Decision (what was chosen, including the
sub-decisions), Consequences (what this costs, honestly), and Alternatives
rejected (with the reason, or the next agent will re-propose it).
