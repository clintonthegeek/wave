# T-1104 — Pending work and service diagnostics

## Contract

Make the local client status useful during ordinary disconnects and local
storage failures, and make operator logs safe when the affected conversation is
private. Preserve ADR 0027's exact-retry, immutable-batch, dependency-barrier,
and recoverable-discard semantics. Do not change protocol refusals, add remote
telemetry, or raise any limit.

## Implementation path

1. Keep the task `[~]` while implementing. Audit local status, queue persistence,
recovery UI, and production logging. Add a local status explanation that keeps
connection state, pending count, and recovery count visible together; a
connection problem must not replace the pending-work view.
2. Surface safe, actionable local outcomes for a full/unwritable queue and
   storage failure. Preserve editor text when durable enqueue fails. Do not
   report unsaved text as queued. Keep server authorization refusals constant.
3. Remove private conversation IDs, batch IDs, credentials, payloads and raw
   backend error strings from production logs. Keep bounded generic diagnostic
   categories and useful sequence/frontier values where they are safe.
4. Add focused tests for pending status under disconnect, quota/storage failure
   text recovery, existing connection/authentication messages, and log privacy
   under a private-child failure. Reuse existing tests where they already prove
   the behavior; do not duplicate broad end-to-end coverage.
5. Extend `docs/PILOT-RUNBOOK.md` with queue/disk bounds, the meaning of pending
   versus accepted/rejected/recovery work, and a symptom → safe check/action
   table. Never instruct operators to edit/delete a database or clear a queue.
6. Run dev/release builds and full CTest. Record exact evidence here, update the
   current `PROJECT-STATE.md` entry and append the decision/evidence to
   `docs/decisions-archive.md`. Mark `[x]` only if T-1104's Done-when passes.

## Existing bounds to document

- One encoded outgoing batch: 16 MiB maximum.
- Total pending/in-flight encoded operations per device: 64 MiB maximum.
- Pending/in-flight batches per device: 10,000 maximum.
- These limits count encoded operation bytes, not total SQLite file size;
  applied/terminal rows and attachment storage are separate.

## Gate and escalation

Done when forced disk/queue/connection/authentication failures have useful
local explanations, text remains recoverable, and logs disclose no secrets or
unauthorized child identifiers. The runbook must map each symptom to a safe
check. Any automatic conflict resubmission, receipt expiry, or limit increase
stays out of scope and needs policy review.

## Evidence

Completed 2026-10-14. The status bar keeps connection trouble visible beside
pending and recovery counts. A 17 MiB batch is refused with a fixed-size-limit
explanation and creates no queue row; the existing injected SQLite insert
failure test verifies composer text remains available and no row is claimed as
queued. The authentication/endpoint UI test verifies constant actionable
guidance, including while disconnected. The cache failure log test injects an
invalid event tagged with a private-child marker and verifies neither that ID
nor event text is logged. Production warning paths for cache, queue, local
transport, Done and navigation no longer log conversation/filter IDs, batch
IDs, payloads or backend-provided error text.

Validation: `cmake --preset dev`, `CCACHE_DISABLE=1 cmake --build --preset dev
-j 10`, `cmake --preset release`, `CCACHE_DISABLE=1 cmake --build --preset
release -j 10`, and `QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev
--output-on-failure` all pass; CTest reports 27/27. `git diff --check` passes.
