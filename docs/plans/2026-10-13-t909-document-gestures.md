# T-909 — Real document gestures and remote deletion

The user found that Alice cannot click the paragraph text to edit, hover actions
consume the reading width, and Bob crashes when Carol deletes his reply. These
are product defects within ADR 0008, not changes to operations or authorization.

Reproduce using actual mouse/key events against visible windows, replacing the
misnamed “click” test that calls `beginEditing` directly. Keep action chrome out
of the paragraph width, and investigate the remote tombstone crash with a
backtrace and a live-client regression. Preserve accepted logs and the user's
demo installation. Full dev tests, release build, actual gesture screenshots,
and live deletion/convergence checks are required.

## Findings and repair

- The paragraph label's press was consumed for text selection, while the body
  filter only recognized the row's own `blockId`. Resolve label presses through
  the row, consume the handled press, hide the replaced label, and size the
  editor using font metrics and the plain-text document's line count.
- Inline actions shared the horizontal text layout. Move them into their own
  flat sibling row below the paragraph. Preserve the text width on real hover,
  and include that sibling when locating an in-flow insertion editor.
- The user's core dump (PID 1475852) contains over 40,000 frames of
  `revealChrome` → `QWidget::setVisible` → synthetic enter/leave → `eventFilter`.
  This is recursive hover layout, ending in `QTextEngine::resolveFormats`.
  Defer hover transitions by block identity and suppress filter reentry during
  visibility changes and row teardown. No cached widget pointer survives a
  queued hover callback.
- Once real editing worked, Beta rejected an authorized foreign draft frame,
  and the consumer interpreted refusal as a failed session. Drop authorized
  replica previews/withdrawals after entitlement and actor ACL checks; retain
  refusal for unknown/unauthorized objects. This release still does not forward
  ephemeral drafts across providers. Protocol §9.4 now states that boundary.

## Verification

`clickingABlockOpensAnEditorOnIt` now clicks the actual text label, types and
closes the visible editor. The hover test uses a real mouse move and checks
that the label's width is unchanged and the actions appear below it.

`demoTextClicksHoverAndRemoteReplyDeletion` launches the actual two-provider
host with isolated stores and three real windows. Alice changes Sunday to
Monday; Bob edits through Beta; Bob replies and Carol deletes three replies,
including one open in Bob's editor. It waits for Bob's accepted reply identity
rather than confusing the optimistic paragraph with the committed one.
Each cache must contain the accepted deletion and each window must have no
live reply and remain online. An emptied unanchored reply thread may disappear
under protocol §4.8; a tombstone need not remain painted in that case.

The gesture scenario passes offscreen and on a native XCB desktop in Xvfb
(6.459 seconds); its native capture was inspected. The entire shell suite
passes 186/186 QtTest results. Dev/release configure/build pass.
The final ordinary required command
`QT_QPA_PLATFORM=offscreen ctest --test-dir build-dev --output-on-failure`
passes 25/25 in 108.61 seconds, including the accepted-identity wait correction.
The inspected native capture is `docs/images/document-actions.png`.

The user's demo was not stopped or reset. While it held `::1:5269`, initial
isolated runs used a temporary socket-port shim to redirect only test S2S
bind/connect calls to 45269/45270; production data and protocol remained real.
After the demo stopped, the final suite uses the ordinary required command
without that shim. No test installation modifies `.demo/`.
