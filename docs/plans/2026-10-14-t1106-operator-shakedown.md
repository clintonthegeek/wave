# T-1106 — Fresh-operator pilot and restore shakedown

## Status and boundary

Preparation is in progress. The user accepted T-1105's measured evidence for
continued v1 development and deferred the live shakedown until later. No
operator deployment, public endpoint, DNS/firewall change, or real-data restore
is authorized by that acceptance. The pilot runbook is the execution source:
[`docs/PILOT-RUNBOOK.md`](../PILOT-RUNBOOK.md).

## Preparation checklist

- [ ] Review the runbook as a fresh operator; every command must identify its
  working directory, required environment, expected output, and cleanup/retain
  behavior.
- [ ] Confirm the runbook uses only the installed Release package and does not
  rely on developer-only paths, `.demo/`, or agent-held credentials.
- [x] Add a compact pass/fail checklist that captures build identity, service
  endpoint and certificate identity, two-user conversation/edit/reply flow,
  offline/restart recovery, backup archive/checksum, isolated restore, exact
  history and attachment verification, private-child authorization, and
  failure evidence location.
- [x] Ensure backup and restored state use separate paths and ports; the original
  is stopped and preserved throughout the restore check, as specified by T-1102.
- [ ] Mark every command that could touch a public service, DNS, firewall,
  existing user profile, or non-disposable data as an operator checkpoint.
- [x] Record the T-1105 latency and partial-scale evidence beside the checklist,
  with explicit limits: selected full workload incomplete, attachment transfer
  unmeasured, no 566-conversation ceiling, and no accepted latency/restore SLA.

## Later operator gate

When the user schedules the shakedown, a fresh operator follows the finalized
runbook without undocumented assistance. Record command/output evidence for
each checklist item and retain failure state safely. The user then accepts or
rejects the resulting pilot operating envelope and recovery limits. Until that
session occurs, T-1106 remains open and Stage 10 does not pass its operator gate.
