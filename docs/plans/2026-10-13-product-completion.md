# Product-completion execution plan

Date: 2026-10-13. Adopted by T-911 at the user's request.

This plan is the execution guide for Stages 9–12. [TASKLIST](../../TASKLIST.md)
owns status and exact task cards; [ROADMAP](../../ROADMAP.md) owns stage order.
The [assessment](../ARCHITECTURE-AND-PRODUCT-REVIEW.md) explains why this queue
exists. Its two code-review risks are hypotheses to reproduce, not established
new failures. Accepted ADRs/specs remain binding; this plan does not change the
operation set, home authority, typed formats or privacy model.

## How to start a task

1. Read PROJECT-STATE, TASKLIST and the task's ROADMAP stage, then the task's
   named ADR/spec and relevant prior plan. Follow AGENTS.md's remaining reading
   order. Confirm git status/log; do not overwrite user changes.
2. Find the first open task whose dependencies and earlier stage gate have
   actually passed. A later task is not easier permission to skip the first one.
   T-1000 is the first implementation task after this plan is committed.
3. Change only that task to `[~]`. In a short update state the task, intended
   behavior and its gate. Ordinary reversible implementation is already
   authorized; do not ask the user to approve reading code or repairing a bug.
4. Before a multi-step implementation, create a task-specific plan under
   `docs/plans/` naming exact call sites, existing contracts, small steps,
   fixtures, real-window gestures and failure checks. Link it from the task.
   Do not just copy the task card into a plan. A new schema/interface/operation
   decision requires its governing spec/ADR and compatibility route first.
5. Reproduce before fixing. Drive a shown real window backed by accepted events
   and authenticated hosts where the workflow involves them. Keep test data in
   temporary directories, using isolated identities/caches/ports. Never reset
   the user's `.demo` state or disrupt a real service as a test shortcut.
6. Implement the smallest complete behavior in the card. Use seam injection at
   the composition root. Keep engine/store/network types out of widgets/Core;
   shared state changes go through the writer and canonical log.
7. Verify focused behavior and the shared acceptance requirements below. Write
   evidence, update the short state entry/archive, commit with the task ID and
   push. Mark `[x]` only after its actual Done-when clause passes. Gate tasks
   requiring user feedback remain open even when automation is green.

## Shared acceptance requirements

For runtime changes, run the applicable focused tests and the required builds:

```sh
cmake --preset dev
cmake --build --preset dev -j 10
QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure
cmake --preset release
cmake --build --preset release -j 10
```

Use the pinned configured dependency paths as documented in AGENTS.md; do not
weaken required dependencies or seam checks to make configuration pass. If the
normal ccache directory is not writable, use a writable task-specific directory.
Stop only your own isolated test services. If federation ports are occupied,
record the conflict and arrange isolated routing; do not kill the user's demo.
Report the current total, failures and skips; historical “25/25” is a baseline,
not a hardcoded required count after adding tests.

For a changed user workflow, also:

- Drive actual mouse/keyboard/file-dialog gestures through the same widgets and
  writer as the application. Direct `beginEditing()` or fake-source calls alone
  do not establish that a click works. Narrow unit tests are useful supplements.
- Verify accepted results in another authorized client and the replayed log,
  plus relevant rejection/offline/restart behavior. Inspect history ids/hashes
  or exact file bytes where those are the contract; do not assert only a label.
- Show and inspect the native window or an actual native virtual display, save
  representative captures, and record display dimensions/scaling. An offscreen
  assertion proves neither readable geometry nor a completed human experience.
- Test unauthorized paths at the server/wire boundary for privacy features.
  Lack of a painted child widget is not proof that no child bytes were delivered.
- Every QVERIFY has a useful diagnosis. Await observable conditions rather than
  guessing a sleep duration. Include a failing-before regression for reproduced
  defects, and describe when no defect could be reproduced.

Documentation-only work needs link, ordering and diff checks; rerunning the
whole product suite is not evidence for a documentation decision. Never claim
an unavailable build, missing native test or user review passed. Record the
exact failing command or missing condition and keep the affected task open.

## When to involve the user

| Situation | Agent should do first | Then ask for |
|---|---|---|
| Existing bug, ordinary layout or error handling | Reproduce, repair, verify, document | No routine permission; report the result |
| Ambiguous gesture or audience wording | Show current behavior and two concrete options, preferably a tiny working example | A specific UX choice if existing contracts cannot decide it |
| Interface/schema/format or canonical behavior change | Trace governing ADR/spec, write proposed amendment and compatibility/replay tests | Deeper planning on the exact unresolved decision; no production change yet |
| Real deployment/network access | Prepare complete sandbox configuration/runbook; identify endpoints and effects | Target machine/domain/trust details and authorization for actual external changes |
| Retained-data migration, erasure or failover | Inventory affected state, backup/recovery path and irreversible effects | Explicit release/data policy and deeper adversarial testing |
| Stage gate | Complete authorized implementation, automated/native evidence and runnable test script | User/operator hands-on testing and a recorded result |
| Stage-12 idea | Prepare options, constraints, one recommendation and an acceptance proposal | Which direction to adopt or defer |

A useful escalation says: “T-____ is blocked on ____. The current ADR says
____. I prepared ____ and verified ____. Please choose ____ or ____, and test
____. Until then I can complete ____.” Name/link the governing instruction when
it is the reason for pausing. Do not send an unbounded “what should I do?” ask,
request credentials in chat, or call elapsed time approval.

Separate missing information from authorization: domain/profile details can be
asked early while preparing a local runbook; user-owned deployment changes wait
for explicit authorization. No unsolicited messaging to other people is part of
these tasks. Ask the user to designate/run an operator test rather than emailing
or contacting operators yourself.

If the user finds a defect during a gate, preserve their exact steps, add a
new linked repair task (never delete historical tasks), and leave the gate open.
Make its dependency explicit. Fix/retest the failure and ask for the narrow
remaining check; do not repeat unrelated tests without a reason. The user may
explicitly accept a known bounded limitation; record it without pretending the
missing capability was delivered. Waiving a binding stage requirement needs an
explicit updated roadmap decision, not an agent's inference.

## Stage 9 gate

T-1009 prepares a script using initially empty, separately isolated accounts.
No API-only seeding for the workflows being accepted. Starting a configured test
server and creating accounts by supported operator means is allowed; the user
must create the conversation/content through the UI. Include:

1. Connect Alice and Bob through the profile flow, create a conversation and
   add Bob. Edit plain and formatted content; copy selected text and navigate
   actions using the keyboard. Formatting-preservation fixtures may be supplied
   separately because a full formatting-authoring toolbar is not promised here.
2. Reply/insert/delete/restore, with Bob observing updates. Exercise a remote
   deletion while an editor/action is active. Verify usable narrow-window layout.
3. Upload a file, save it as Bob and compare its digest. Create a checklist,
   rename/add/remove an item, and toggle it from the other client.
4. Add Carol to the parent, then create a private child with Bob. Confirm Carol
   cannot discover its existence; Bob follows the authorized link. Test child-only
   access with an isolated account and no parent fetch. Capture privacy evidence
   through automation, without asking the user to inspect protocol dumps.
5. Interrupt only the test network, queue a change, reconnect and observe
   convergence. Demonstrate a rejected contribution with recoverable input,
   and replay an earlier accepted state. Explain saved versus unsent text.
6. Have the user repeat the principal workflows on their desktop, without the
   agent steering every click. Ask what was confusing and whether text/actions
   were readable. Record their observations and resolve blocking defects.

Do not expand the gate to every proposed Stage-12 feature. T-1009's evidence
must distinguish agent automation, native captures and actual user feedback.

## Stage 10 gate

T-1100 must identify the complete state inventory from current code rather than
assuming filenames from old docs cover producer state or blobs. Plan a stopped
service backup first and an isolated restore with the original authority identity;
never run two writable copies of the same producer state concurrently.

T-1106 gives a fresh operator the supported runbook. They deploy, create two
accounts, connect securely, create content/private reply/file, restart, recover
an outage, back up and restore into isolated paths, and verify retained history
and authorized bytes. Record which machine/domain they used and who performed
which checks. Exact target workload and retained-data expectations need user
input before the supported envelope is accepted. Until supplied, benchmarks
remain synthetic measurements, not a user-approved service guarantee.

## Stage 11 gate

T-1200 can use separate isolated network environments for reproducibility; the
final T-1204 needs independently configured providers and user/designated
operators. The same administrator or codebase is not an independent protocol
implementation. State these distinctions in evidence.

Use normal supported configuration and verify XMPP and provider TLS identity
independently. Include invitation, concurrent edit, uncertain receipt retry,
lost invalidation, link/home outage, process restart and private membership
revocation. Home unavailability must leave edits pending rather than generate
local canonical sequences. Do not infer byte erasure from revocation.

Do not increase this stage into open federation, alternate authority or a new
server implementation. Publish wire conformance vectors; ask for an independent
consumer before planning that separate implementation.

## Stage 12 decision packet

For each planning-only card, deliver a small decision document containing:

1. A concrete user workflow and evidence from dogfood/pilot work.
2. Current behavior, accepted constraints and exact changed boundary.
3. Two or three options including retaining/deferring the current behavior,
   with implementation/operational costs, privacy/concurrency risks and unknowns.
4. A recommended option and a disposable demonstration if it clarifies a choice.
5. Proposed ADR/spec changes, retained-data compatibility and adversarial tests.
6. The specific decision and hands-on test needed from the user.

The user may pick none. Mark a planning task complete only when the choice or
explicit deferral is recorded; then add implementation tasks for selected work.
Do not claim a prototype delivers the production feature or start publishing
new interfaces while the decision is pending.
