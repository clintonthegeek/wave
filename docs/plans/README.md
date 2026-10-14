# plans

Implementation plans, one per non-trivial task or stage. A plan is the *how*;
the binding constraints live in [`../specs/`](../specs) and
[`../adr/`](../adr).

Format: `YYYY-MM-DD-<task-id>-<slug>.md`, dated by when the plan was written.

Not every task needs one. If a task is small enough that the task line in
`TASKLIST.md` says everything, write no plan. If you find yourself writing code
against something you had to work out in your head first, that working-out
belongs here.

A plan that has been executed gets a completion footer: what actually happened,
and anything discovered that contradicted the plan. Plans are not deleted.

For a task that another agent may pick up cold, name the present implementation,
the exact code entry points, the governing ADR/spec, the ordered changes, the
edge cases, and the checks that show the user-visible gate passed. Distinguish
existing behavior from proposed behavior, and record the command or artifact
that proved completion. Keep task status in `TASKLIST.md` and the current
handoff in `PROJECT-STATE.md`; a plan is neither of those.

For post-engine work, begin with the [product-completion execution plan](2026-10-13-product-completion.md).
It supplies the shared acceptance and user-escalation rules for Stages 9–12;
individual non-trivial tasks still need concrete call-site and test plans.
