# T-1011 — Discoverable private replies and local queue recovery

**Status:** In progress · **Date:** 2026-10-14
**Governing:** [ADR 0027](../adr/0027-rejected-batch-recovery-and-dependency-barriers.md),
[T-1001](2026-10-13-t1001-rejected-contribution-recovery.md), and the T-1009
user evidence.

## Objective

Users can find the existing private-reply creation flow and notice when a
terminally rejected local batch blocks later work. Keep privacy and queue
semantics unchanged: audience is explicit, the host authorizes access, rejected
work stays outside accepted history, and dependants never upload automatically.

## Evidence and diagnosis

The user could not find how to create a private reply or choose its recipients.
`ConversationBody` currently adds a small icon-only button to the paragraph row;
the action needs an explicit visible name consistent with the other paragraph
actions.

The retained Stage-9 run has all 21 server events in both Alice's and Bob's
client caches. Alice's 12 outgoing batches are applied. Bob has one terminally
rejected batch and four later pending batches. ADR 0027 intentionally treats the
rejected batch as a barrier. The app already has Local → Recover saved work… and
an actor-scoped recovery dialog, but no obvious conversation-level explanation
or cue reaches the user when the barrier appears.

## Implementation and verification

1. Put a plainly named **Private reply…** action in the root paragraph action
   row and preserve its accessible name and tab order. It opens the existing
   `PrivateReplyDialog`; do not add recipient controls to ordinary public replies.
2. When an actionable recovery item exists, show a visible shell/conversation
   cue with the count and a direct route to the existing recovery dialog. Explain
   that the user's work is retained locally and that dependent work is waiting.
   Do not expose private rejection details or add a “release dependants” action.
3. Keep checklist creation's typed `checklist/v1` contract. Record its poor
   discoverability and bottom-only insertion as planning evidence; do not add
   Markdown parsing or inline-widget grammar here.
4. Test private-reply creation from the real window with selected parent and
   outside-parent readers. Test a rejected batch plus dependent suffix: the cue
   opens recovery, the first item can be replaced/discarded, and no dependent
   reaches the host before the predecessor is accepted.

## Implementation evidence

The root-block control is now labeled **Private reply…** and retains the
existing dialog, audience model and protocol path. A counted status-bar action
appears for actor-scoped recovery work and opens that dialog directly. Shell
tests cover the visible route and restart recovery: discarding a rejected
predecessor keeps dependent contributions available for explicit review. The
existing authenticated integration coverage continues to guard private branch
access. Dev CTest passes 26/26 with loopback enabled; release configure/build
passes.

## User retest

T-1009 stays open until the user creates a private child with the desired
audience and can find the recovery route for Bob's rejected/pending work. The
existing authenticated parent-only privacy test remains required evidence; UI
discoverability does not replace authorization testing.
