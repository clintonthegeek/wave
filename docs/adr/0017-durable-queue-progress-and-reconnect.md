# ADR 0017: Durable queue progress and reconnect

**Status:** Accepted · **Date:** 2026-10-12 · **Task:** T-503
**Amends:** `WaveTransport` client-side progress contract; does not change the
wire protocol, operation set, canonical event format, or ADR 0016 queue rules.

## Context

ADR 0016 makes a committed local batch recoverable before network submission
and requires catch-up before upload. The current queue decorator persists a
batch, immediately submits it, and forwards a retryable socket failure as if
the UI's submission had ended. The WebSocket transport also connects only when
the application starts. That leaves no sender after process restart or link
recovery, and gives the shell no transport-neutral event for refreshing its
durable pending count.

## Decision

- A durable queue decorator may retain a retryable batch without emitting a
  final `batchResolved`. The writer's optimistic action remains pending in the
  open window; a queue/storage failure or terminal host receipt still resolves
  it normally. Retryable failures retain the exact id and bytes and never
  manufacture an accepted event.
- Add `WaveTransport::pendingWorkChanged()` as a local progress signal. A
  decorator emits it after a durable queue transition; readers may refresh
  their queue count. The signal carries no operation content and is not a wire
  frame or an authorization claim.
- On every authenticated session the cache obtains the host's current
  membership, requests and verifies each authorized conversation prefix, and
  only then may the queue submit that conversation's batches. An empty request
  response is a valid catch-up barrier. A history mismatch or refused cache
  delivery blocks that conversation's sender.
- The sender has at most one in-flight batch per conversation. It retries exact
  stored bytes in creation order, advances only after an applied receipt, and
  stops later dependent batches after a retryable, rejected, or refused result.
  A retryable result waits for another authenticated catch-up cycle.
- A WebSocket transport that was explicitly started reconnects after an
  unexpected disconnect with bounded backoff and authenticates with its session
  token. An explicit `disconnectFromHost()` stops reconnect attempts. Protocol
  negotiation failure and host refusal also stop automatic attempts until the
  caller starts a new connection.

## Consequences

- `WaveTransport` gains one local-only signal. Implementations and consumers
  rebuild together; no protocol negotiation or stored-format migration is
  needed.
- The queue can distinguish a retryable delivery interruption from a final
  host decision without teaching `ConversationWriter` about storage or sockets.
- Catch-up completion is observed only after `LogCache` has processed the
  delivery, including an empty response. Queue replay remains below the
  conversation model and uses the same transport seam.
- A terminal batch remains visible in the durable local queue for conflict
  handling, and dependent batches do not leapfrog it.

## Alternatives rejected

- **Upload on `Online` alone:** membership and accepted history have not yet
  been refreshed, so a queued delta can be applied against stale context.
- **Retry from the old cached prefix after a mismatch:** it can fork the local
  view and violate the host's canonical history.
- **Expose queue records to the GUI:** the shell would learn storage details
  and risks presenting unaccepted operations as canonical events.
- **Require a user to restart the application after a transient outage:** it
  makes the stage-5 reconnect gate depend on manual recovery and leaves durable
  work idle indefinitely.
