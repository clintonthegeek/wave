# Stage-9 desktop walkthrough

This is a hands-on acceptance test for the everyday workflows. It starts a new
single-provider server and four accounts with empty conversation history. The
test runner leaves the existing `.demo/` installation alone.

## Start

Build the development binaries, then run the prepared environment in a desktop
terminal:

```bash
cmake --preset dev
cmake --build --preset dev -j 10
python3 scripts/stage9.py
```

The script asks for a disposable password for Alice, Bob, Carol and Dave. Enter
the same values into their login dialogs when prompted; they are never printed
or saved by the runner. Four client windows open with separate empty profile
catalogs. For each client choose **Wave server** and enter:

| Profile | Account address | Endpoint | Conversation host |
|---|---|---|---|
| Alice | `alice@stage9.local` | printed `ws://127.0.0.1:<port>` | `stage9.local` |
| Bob | `bob@stage9.local` | same printed endpoint | `stage9.local` |
| Carol | `carol@stage9.local` | same printed endpoint | `stage9.local` |
| Dave | `dave@stage9.local` | same printed endpoint | `stage9.local` |

Use clear names such as “Stage 9 Alice.” Arrange Alice and Bob side by side;
keep Carol and Dave available for the privacy checks. The runner's terminal
accepts `offline`, `online`, `status` and `quit`. `offline` stops only this
throwaway server; `online` starts it again on the same port and data. Do not use
`quit` until the walkthrough is finished. The printed `/tmp/wave-stage9-*`
directory contains only this test's accounts, logs and client profiles; remove
it after the test if you no longer need its evidence.

## Walkthrough

1. **Create through the UI.** In Alice's client choose **New Wave**, name it
   “Stage 9 shared notes,” and add Bob and Carol using the participant strip.
   Dave should have no conversation yet. Type a few sentences in the end-of-wave
   composer and press Enter or its send control; this new paragraph is submitted
   explicitly and does not autosave while you type. Confirm it appears in Alice
   and Bob's views.
2. **Edit and copy text.** Click a paragraph as Alice, replace one word and
   pause for autosave; confirm Bob sees the change. Drag-select a phrase and
   press Ctrl+C. Paste it into a harmless scratch field (for example, the
   composer) and then clear that field without sending. In the same paragraph,
   press Shift+Enter to add a line and Enter to commit. The current UI has no
   format-authoring toolbar; formatted-content preservation is covered by the
   supplied fixture and automated regression.
3. **Use paragraph actions and replies.** Focus a paragraph with Tab, press
   Enter to edit, then Escape to cancel. Tab again to the private-reply and
   paragraph controls; create a reply and press Enter to submit it (Shift+Enter
   adds a line; replies do not autosave while you type), insert a paragraph below,
   delete a paragraph, and restore it. Confirm Bob sees accepted changes and replies
   remain attached to their original paragraph when text is inserted before it.
   Use a narrow window for one pass and check that text wraps and controls remain
   below it.
4. **Check remote deletion.** Have Bob create a reply, then open that reply in
   Bob's editor or focus its action row. From Alice's client delete Bob's reply.
   Confirm Bob remains open/online and the deletion settles without a crash.
   Other replies to the tombstoned anchor should remain reachable.
5. **Upload and retrieve a file.** Alice attaches a small local file. After it
   appears, Bob saves it. Compare source and downloaded bytes with
   `sha256sum`; they should match. Do not use a file containing private data.
6. **Create a checklist.** Scroll to the bottom of the conversation and choose
   **New checklist…**. Alice names it, adds/renames/
   removes an item, then Bob toggles an item. Confirm both clients show the same
   accepted state after a short delay.
7. **Check the private branch.** Alice creates a private reply on a parent
   paragraph, selects Bob, and adds Dave by address. Write a short private
   contribution. Bob and Dave should see/open the child. Carol should see
   neither a child conversation nor an anchor link in the parent. Ask Dave to
   open only the child; he should not need parent membership. Do not add private
   text to the parent composer.
8. **Interrupt only the test server.** Type `offline` in the runner terminal.
   In Alice's open client, make a short edit and wait for the visible pending
   state. Type `online`; confirm the edit reaches Bob after reconnection. The
   server should reuse the same temporary database and port.
9. **Review saved versus unsent work.** Confirm accepted text is visible in Bob's
   window, pending status clears after reconnect, and no unsent composer draft
   was mistaken for accepted history. The automated T-1001 recovery tests cover
   terminal rejection/replacement/discard and dependent work; this runner does
   not add a hidden server-side rejection switch to the user's session.

Close all four clients and type `quit` in the runner terminal. The runner stops
its server and leaves the isolated directory in place for review.

## Report back

Please report the desktop and display size, then answer for each step: pass,
fail, or not tried. For each failure include the exact action and what appeared
on screen. Also say which control was hardest to discover, whether narrow-window
text/actions stayed readable, and which existing limitation you are happy to
accept. Your feedback is the required Stage-9 gate; automated tests and the
agent's screenshots are recorded separately.
