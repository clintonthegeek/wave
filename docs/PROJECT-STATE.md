# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**2026-10-05 — T-111 renames a wave.** Click the title to edit it in place; Enter sends
§4.2's `conversation.rename` — a title and nothing else — and the name moves in the header
and the wave list. **9/9 ctest targets pass; shell 98, store-source 31, mainwindow 6,
seams 13, event-log 40 and foundation 31 QtTest results pass with none skipped; dev/release
builds pass.** **Next is T-108**, adding and removing participants.

**2026-10-05 — T-107 deletes blocks softly.** A Delete affordance on every live block,
Restore in place of Delete on a tombstone, and §4.8's boolean setter with no third
parameter to put content in. **9/9 ctest targets pass; shell 87, store-source 31,
mainwindow 6, seams 13, event-log 40 and foundation 31 QtTest results pass with none
skipped; dev/release builds pass.** **Next is T-111**, renaming a conversation.

**2026-10-05 — T-106 replies, anchored to block ids.** A Reply affordance on every live
block opens an editor in that block's thread; the submitted operation carries an anchor
and nothing else, and the optimistic copy is rendered as a thread anchored to the same
block. **9/9 ctest targets pass; shell 78, store-source 29, mainwindow 6, seams 13,
event-log 40 and foundation 31 QtTest results pass with none skipped; dev/release builds
pass.** **Next is T-107**, soft delete.

## Decisions in force

- ADR 0001: one conversation/participant set until private sub-conversations.
- ADR 0002: XMPP routing; no MUC model; federation remains stage 7.
- ADR 0005: CRDT, not OT; test a pinned delivered engine before choosing it.
- ADR 0006: manifest owns order; Document owns content/within-block positions;
  retries retain final results; CRDT deltas need explicit replay/fallback gates.
- ADR 0007: the GUI reads through `ConversationSource`, never through storage;
  `unread` and `markRead` both live behind that interface.

## Carry forward

- `WAVE_ACTOR` supplies the local identity; the program exits without it. T-201
  brings accounts and should remove the environment variable.
- `waveshell` still does not link `Wave::Store`; only `main.cpp` does.
- `visible_seq` is passed into `LocalStore::isUnreadIn` — what an actor may see is
  an ACL fact, not a `local.db` fact. T-206 narrows it, not the widget.
- `i18n` does its own placeholder substitution: pass arguments into it, never chain
  `QString::arg`. Chaining renders `[[IT8N_ARGUMENT_MISSING]]`, and no test caught it.
- A `QVBoxLayout` spreads surplus height across items; block rows need a trailing
  stretch. Separately, a word-wrapped `QLabel` cannot be sized by a layout — its
  `sizeHint()` answers "how tall for a very narrow width". `ConversationBody` measures
  each body in `resizeEvent` and on a queued pass after a render. Only screenshots showed
  any of this; every assertion was passing.
- `QLayout::getContentsMargins` takes (left, top, right, bottom). Reading it as
  (left, right) made *indented* rows the wrong height, so root rows looked fine.
- Rows created with a visible parent start hidden and `addWidget` does not show them.
  Every row was laid out and never painted. `QLabel` shows itself when text is set on
  an empty label; `QPushButton` has no such accident, so the reply button was laid out,
  measured, given a tooltip, answered to by name in tests — and invisible. Lookup by
  identity cannot see a visibility bug; a screenshot can.
- Model rebuilds emit `selectionInvalidated` *after* `endResetModel`, and the pane
  re-checks membership by conversation id. Both orderings are load-bearing.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Test counts measure covered scenarios, not unbuilt features; check fixtures,
  specs and implementation together. Every assertion needs a diagnosis.
