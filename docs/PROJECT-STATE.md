# PROJECT-STATE

Read this first; detail belongs in decisions-archive.md, not this file.
New here: [ONBOARDING.md](ONBOARDING.md).

## Current focus

**2026-10-05 — T-101 built the stage-1 three-pane shell** over a new fourth seam,
`ConversationSource` (ADR 0007): navigation and search left, wave list and inbox
middle, open conversation right, all wired to a read model that
`EmptyConversationSource` answers honestly with no conversations.
**8/8 ctest targets pass; shell 26, mainwindow 6, seams 13, event-log 40 and
foundation 31 QtTest results pass with none skipped; dev/release builds pass.** No
block is rendered yet — that is T-103. **Next is T-102**, the block model and
`StoreConversationSource`.

## Decisions in force

- ADR 0001: one conversation/participant set until private sub-conversations.
- ADR 0002: XMPP routing; no MUC model; federation remains stage 7.
- ADR 0005: CRDT, not OT; test a pinned delivered engine before choosing it.
- ADR 0006: manifest owns order; Document owns content/within-block positions;
  retries retain final results; CRDT deltas need explicit replay/fallback gates.
- ADR 0007: the GUI reads through `ConversationSource`, never through storage;
  `unread` is answered behind the interface and never recomputed in a widget.

## Carry forward

- `waveshell` deliberately does not link `Wave::Store`. T-102 adds
  `StoreConversationSource`; if it needs to, the boundary is wrong.
- `NavigationSectionsModel::registered()` omits `CreatedByMe` until the summary
  carries a creator — a control that filters to nothing is worse than no control.
- Model rebuilds emit `selectionInvalidated` *after* `endResetModel`, and the pane
  re-checks membership by conversation id. Both orderings are load-bearing.
- Startup replay is the correctness baseline; verified-cache optimization is later.
- Test counts measure covered scenarios, not unbuilt features; check fixtures,
  specs and implementation together. Every assertion needs a diagnosis.
