# ADR 0008 — The open wave is a document

**Status:** accepted · **Date:** 2026-10-05 · **Task:** T-112
**Affects:** stage 1 GUI, `ConversationWriter`, `ConversationSource`, protocol §4.5.1 and §6, schema §2
**Retains:** ADR 0001, ADR 0002, ADR 0005, ADR 0006, ADR 0007.

## Context

T-101 through T-111 built a three-pane window that can post, edit, reply, soft-delete, rename, and manage participants, with the log as the only writer. The stage-1 gate is still "alone and offline, it feels like Wave." The window does not.

What shipped is a chat form. Every block is a row with a fixed author column and permanent Reply and Delete buttons. A composer is docked under the scroll area and only appends to the end of the root thread. The middle pane's display role is the title. Opening a wave calls `markRead`, and the Inbox filter is that flag, so looking at a wave removes it from the list. Playback was specified as a slider from 0 to N. There is no way to create a wave from the shell.

That shape contradicts the model this repo already digested. `docs/reference-notes/wave-model.md` §4: a blip may carry several reply threads, and a same-wave reply was a marker in the blip, not a second message in a log. The protocol already has `InsertIntent` (`before` / `after` / `end`) and one reply thread per anchor block. §4.5.1 called the one-thread rule "how Wave modelled it." Wave did not. Wave got several reply points because a blip contained many lines. We get the same thing by making the block a paragraph and letting the writer place one between its neighbours. Two reply threads on a single paragraph stays a stage-4 relative position (T-404). The operation set does not grow.

Stage 2 is specified as "the same UI" behind a socket. Freezing the chat form there would federate a chat client. The seams, the log, and the CRDT gate are not what is wrong, and this decision does not touch them.

## Decision

- **A block is a paragraph.** The open wave renders a flow, not a transcript. Consecutive root paragraphs by the same author, with no reply between them, share one author gutter. A reply thread indents at its anchor paragraph and collapses to one line. Depth stays a number on a flat list of sibling widgets (ADR 0007, T-103). Replies are never nested widget containers.
- **Editing and inserting happen in the flow.** Click a paragraph to edit it where it sits. A quiet end-of-thread affordance appends. Hover chrome on a paragraph offers reply, delete or restore, and insert-after. There is no docked composer and no always-visible button row. Copying text happens inside the editor.
- **Insert-between uses `InsertIntent`.** `ConversationWriter` gains `createConversation` and `insertInThread`. `appendToRoot` stays the tail append that sends no neighbour, because naming the current last block can go stale between read and write. A new reply thread is still `appendReply` with an anchor block id and no character offset.
- **Participant color is a shell fact.** A stable color derived from the address paints the gutter, the digest, and later the cursor and playback. It is not stored, not a role, and not an authorisation input.
- **The participant header is a face strip.** Add is a popover. Remove is offered for every address the window was told is removable, including one the host will refuse. The widget still receives membership and a capability list, never roles (T-108).
- **Inbox membership is archive, not unread.** `local.db` gains `read_state.archived`. Inbox means "not archived." Unread stays `visible_seq > last_seen_seq` and is paint on the digest: an edit or a participant change sets it exactly as a new paragraph does. Opening a wave does neither. **Done** archives and advances `last_seen_seq` to the visible high-water mark. Both facts stay in `local.db` and out of the log (§3.3).
- **The middle pane is a digest.** `ConversationSummary` carries the latest visible change (excerpt and author). The list draws that, the title, participant color, time, and unread weight.
- **Playback is a read on `ConversationSource`.** `conversation(id, upToSeq)` returns the same `ConversationView` cut at a sequence. The header scrubs, plays, and pauses against that method. The shell still does not see the store (ADR 0007). Scrubbing off the head is read-only. Semantic playback (T-805) changes the step function on this control, not the renderer.
- **The stage-1 gate is a script, not a feeling.** Create a wave, write three paragraphs, reply under the middle one, edit the first, add a participant, press Done, scrub history. The same document renders throughout. Stage 2's "same UI" means this document.

## Consequences

T-109 as originally written (a slider wired at the widget) and T-110 as originally written (unread semantics on an inbox that drops the row when you look) are cancelled. T-116 and T-117 replace them. The shell tests that press always-visible Reply and Delete buttons, and the tests that expect `markRead` on open, get rewritten with the surface they described. That is the cost of having tested the chat form thoroughly.

`ConversationBody` stops destroying every row on each change once playback exists, because a scrub that rebuilds the tree cannot keep scroll position. T-113 may still re-render, and it must not cancel an editor that the arriving change did not answer.

No new operation. No CRDT types in the conversation model. No rich text, gadgets, or private replies pulled forward. `waveshell` still does not link `Wave::Store`.

## Alternatives rejected

- **Keep the chat form and pass the gate after a slider.** Stage 2 would then freeze it. The gate would be a sentence in the roadmap rather than a program you can recognise.
- **Several reply threads per block now.** Faithful to Wave's `<reply>` marker, and it needs a new anchor identity in the operation set before the CRDT exists. Paragraph-blocks already give several reply points on one turn, using `InsertIntent`, which the host already resolves.
- **Character offsets as the inline anchor.** Rejected in the impetus and in `wave-model.md` §4. The offset pathology is the cross-wavelet case, which is stage 6.
- **Mark-read-on-open, with the selection bug patched.** The patch is correct and stays. The product rule that removes a wave from the inbox because you looked at it is the bug underneath it.
- **Pixel-cloning the 2009 client.** Animal avatars and the green playback bar are not the model. The flow, the gutter, the digest, Done, and playback-as-clock are.
