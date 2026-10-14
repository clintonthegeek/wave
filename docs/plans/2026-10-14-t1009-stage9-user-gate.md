# T-1009 — Stage-9 hands-on workflow gate

**Status:** In progress · **Date:** 2026-10-14
**Governing:** T-1009 and Stage 9 in [ROADMAP](../../ROADMAP.md), the
[Stage-9 execution gate](2026-10-13-product-completion.md#stage-9-gate),
and the current [`DEMO.md`](../DEMO.md) operator guidance.

## Objective

Give the user a repeatable, empty single-provider setup with four newly created
accounts and isolated client data roots. The user creates all conversations and
content through the desktop UI. Gather their observations separately from
existing automated and native-window evidence; keep this task open until the
user reports the result.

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

User evidence remains pending. Do not mark complete before the user reports the
desktop walkthrough result and any blocking repair is retested.

## Escalation boundary

Do not close T-1009 on test counts, captures, or an absent response. Ask the user
to run the prepared desktop walkthrough and report the feedback form. If they
find a blocking defect, add a linked repair task and keep T-1009 open until the
repair is retested and the user completes the remaining check.
