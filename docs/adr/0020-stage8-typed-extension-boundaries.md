# ADR 0020 — Stage 8 adds typed extensions without a second state model

**Status:** Accepted · **Date:** 2026-10-13 · **Task:** T-800
**Amends:** Stage-8 extension points in protocol §§4, 4.5.3, 9.2 and 10.
**Binding detail:** [`spec 0005`](../specs/0005-stage8-typed-extensions.md)

## Context

The roadmap commits to five Stage-8 features: attachments, search, robots,
gadgets and semantic playback. Its short descriptions leave important gaps:
what enters the canonical log, how private sub-conversations remain isolated,
what can be inverted, and how a client reads a format it cannot interpret.
Starting the implementations first would invite each feature to create its own
state and authorization rules.

Wave has no installed client/provider population and no retained deployment data.
We can establish a clean protocol boundary for the feature portfolio without
carrying mixed-version or alpha-data compatibility paths.

## Decision

- All five roadmap features remain selected, implemented in the listed value
  order: T-801 attachments, T-802 search, T-803 robots, T-804 gadgets, then
  T-805 semantic playback. Each task has its own end-to-end acceptance gate.
- The canonical conversation event log remains the only source of shared state.
  Attachment and checklist data are typed body content carried by existing
  insert/replace/delta operations. Search and semantic playback are rebuildable
  reads. A robot is an authenticated, scoped actor whose accepted actions use
  the ordinary membership, role, operation and event rules.
- Stage 8 does not add a conversation operation. If implementation proves an
  additional operation necessary, its task must amend protocol 0001 and add
  replay, ACL and inversion vectors before code.
- The first executable Stage-8 release is protocol 3 and is enabled only after
  all five feature gates and the shared Stage-8 demo pass (T-806). Clients and
  providers upgrade together. A version-2-only client is refused before
  membership or content; provider-service requests require the version-3
  marker. There is
  no rolling mixed-version promise, event rewrite or migration for unused data.
- Attachments are immutable content-addressed bytes referenced by typed nodes;
  committed bytes remain available for historical replay. Search and semantic
  indexes are rebuildable and apply current ACL before disclosing any result.
  The first gadget is a closed declarative checklist schema; document content
  never grants script or network authority.
- Private children remain independent ACL scopes in every extension. Parent
  access never grants child access, and every read path filters before returning
  identifiers, counts, metadata or content.

## Consequences

- T-800 binds the selection and contract in spec 0005. T-801–T-805 implement one
  feature each and add the named integration test target before claiming its
  gate. Stage 8 is complete only when all five gates and the shared demo pass.
- Any new blob, search, robot or gadget interface must be specified before
  implementation and must remain behind the project's service or UI seams.
  Store-specific or engine-specific types do not reach the conversation model.
- No attachment garbage collection may delete bytes referenced by accepted
  history. Orphan staging data may be collected after its fixed grace period.
- There is no arbitrary HTML, executable gadget plugin, client-only ACL, or
  separate event store for extensions.

## Alternatives rejected

- **Add a new operation for each feature.** The selected features fit the
  existing body operation set or are reads/authentication policy. Another
  operation would enlarge the closed protocol without a demonstrated need.
- **Store attachment bytes in event payloads.** That duplicates large content
  across history pages and changes event size/hash semantics. Immutable blobs
  are separately transferred and authorized through a log reference.
- **Put search or semantic indexes in canonical state.** Indexes are derivable
  from replay and must be discardable without changing conversation state.
- **Execute arbitrary gadget code.** A document is shared data; executing its
  contents would make membership an implicit code-execution grant.
- **Preserve old-reader compatibility for unused formats.** It has no consumer
  or data benefit and would add an untested path. The coordinated protocol-3
  boundary is explicit and testable.
