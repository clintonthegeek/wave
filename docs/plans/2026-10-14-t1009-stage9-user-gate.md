# T-1009 — Stage-9 hands-on workflow gate

**Status:** Passed · **Date:** 2026-10-14
**Governing:** T-1009 and Stage 9 in [ROADMAP](../../ROADMAP.md), the
[Stage-9 execution gate](2026-10-13-product-completion.md#stage-9-gate),
and the current [`DEMO.md`](../DEMO.md) operator guidance.

## Objective

Give the user a repeatable, empty single-provider setup with four newly created
accounts and isolated client data roots. The user creates all conversations and
content through the desktop UI. Gather their observations separately from
existing automated and native-window evidence; close only after the user reports
the result and any blocking defects are repaired and retested.

## Prepared environment

`python3 scripts/stage9.py` builds no content and does not touch `.demo/`. It
prompts for four disposable account passwords, creates accounts through
`wave-server create-user` using transient `WAVE_ADMIN_PASSWORD` environment input,
starts one loopback-only `wave-server` against a fresh unique data directory, and
launches four ordinary `wave` clients with distinct XDG roots. Each client opens
the real profile dialog with an empty profile catalog. The runner supports
`offline`, `online`, `status`, and `quit` commands in its terminal; offline/online
stop and restart only this disposable test server. Data and logs remain in the
printed `/tmp/wave-stage9-*` directory after exit.

## User walkthrough

See [STAGE-9-USER-TEST.md](../STAGE-9-USER-TEST.md) for exact profile values,
steps, checks, and a short feedback form. The user's account profiles,
conversation, replies, attachments, checklist and private child must be created
through visible UI gestures; do not pre-seed those workflows through a test API.

## Evidence to retain

- The launcher's syntax/help and secure password input path; a fresh disposable
  server starts empty and accepts the four accounts.
- Existing real-window automation for Stage-9 repair tasks, full required tests,
  and native layout captures. Keep these under “agent evidence.”
- The user’s exact steps, display/platform, pass/fail observations, confusing
  controls, and any accepted limitations under “user evidence.” No user result is
  recorded yet.

## Agent evidence so far

- `python3 -m py_compile scripts/stage9.py` passes. The runner was exercised
  end-to-end in an isolated offscreen session: it prompted for four throwaway
  passwords, created the accounts without putting password values in argv or
  output, launched four normal clients with distinct XDG roots, stopped and
  restarted only its server at the same port, and exited cleanly on `quit`.
  Reopening `wave-server` on that temporary data path reported zero
  conversations. The test directory was then removed.
- `WAVE_ADMIN_PASSWORD` is accepted as an alternative secret input for
  `wave-server create-user`; the existing positional-password form remains for
  compatibility. A temporary-directory smoke test verified creation, user
  readback and loopback listener startup, without logging the password.
- Dev configure/build, release configure/build and loopback-enabled full dev
  CTest passed 26/26. A regular sandboxed CTest invocation cannot bind local
  integration ports, so the full suite was rerun with loopback permission.
- Existing T-1001 real-window recovery coverage exercises refused/rejected work,
  replacement, discard barriers, and recoverable dependent content. The
  hands-on script does not pretend it has a server-side rejection toggle.
- `tst_socket::privateMembershipStaysScopedAcrossReconnectAndParentHistory`
  exercises a real authenticated socket: a parent-only reader's membership omits
  the child and a child-only member's membership omits the parent; each guessed
  history request receives only the constant refusal. The user reports what the
  actual client windows show, without inspecting protocol dumps.

## User evidence — 2026-10-14

The user ran the desktop walkthrough at **1080×1920**. OS and scaling mode were
not reported. Preserve this evidence separately from agent tests:

- Remote deletion of a paragraph Bob was editing passed without a crash.
- Editing an existing paragraph autosaves after a pause and streams accepted
  changes to the other client. New paragraphs/replies require explicit Enter;
  they are submitted as operations, not autosaved as editor updates.
- Autosave's source refresh drops focus from the paragraph text editor. The user
  also finds the initial select-all behavior unsafe, because one typed character
  can replace the whole paragraph. At a narrow window size, the edit-status label
  overlaps the text editor.
- Hover actions disappear as the pointer crosses the gap between a paragraph and
  its separate action row. Keyboard traversal works, but paragraph selection has
  no clear visual treatment.
- The checklist creator exists at the bottom of the conversation, but was hard
  to discover; Markdown `[ ]` is not parsed as a checklist. The current checklist
  is a typed block, not inline paragraph syntax.
- The private-reply/recipient workflow was not discoverable, so the private
  privacy step was not completed. Do not infer a privacy failure from a workflow
  the user could not launch.
- On server interruption, Alice and Bob experienced asymmetric submission and
  apparent recovery problems. Read-only inspection of retained data found 21
  canonical events, all present in both Alice and Bob's local caches; Alice had
  12 applied outgoing batches. Bob had one rejected batch followed by four
  pending batches. ADR 0027's dependency barrier explains why those later Bob
  batches were safely withheld; the **Local → Recover saved work…** entry exists
  but is too difficult to discover. The runner log showed a server restart, and
  no application crash text. The available shell could not attach to the user's
  still-open windows/processes.
- The attachment is present in the retained server store. The user did not report
  a digest comparison, so exact-byte retrieval remains unverified. Checklist
  mutation/toggle, full private ACL workflow and successful recovery of Bob's
  blocked queue also remain unverified.
- The user asked that the larger canvas be reconsidered after the demo validates
  the engine. Keep this as later brainstorming, alongside insertion of checklists
  among paragraphs and possible lightweight inline widgets. Lack of authorship
  indication during live edits is explicitly an open product question, not yet a
  bug report.

T-1010 and T-1011 capture the actionable defects. Do not reset or modify the
retained `/tmp/wave-stage9-rkad0c01` run; it is the user's review evidence.

## User retest — 2026-10-14

The user reports that the repaired flows work and passes Stage 9. They add one
accepted limitation: a private reply has no visible indication of its parent
relationship except that clicking the indicator in the parent opens the child.
This is a discoverability/canvas improvement for T-1301, not a gate blocker.
The earlier checklist and attachment evidence gaps remain historical details of
the initial walkthrough; the user considers the overall demo a pass.

## Escalation boundary

Do not close T-1009 on test counts or captures alone. Preserve the session data;
do not modify the user's local queue while investigating. If a blocker appears,
add a linked repair task and keep T-1009 open until the repair is retested and
the user completes the remaining check.
