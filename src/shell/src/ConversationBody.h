// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QList>
#include <QPointer>
#include <QHash>
#include <QSet>
#include <QString>

#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;
class QWidget;

namespace Wave
{

/// One rendered block, as this widget produced it.
///
/// Exposed so a test asserts *what was rendered* rather than re-deriving it from the
/// `ConversationView` it was given. A test that recomputes the expected tree from the
/// input proves the input round-tripped, not that the rendering matched — which is
/// how a renderer that draws nothing passes its own test.
struct RenderedBlock
{
    /// The block's stable id. Present because it is what a reply anchors to and what
    /// a later click edits: content addressing, not an offset.
    BlockId id;
    /// §1.1's local part only, for display. Deriving the local part from an address
    /// is a display concern and lives here, in the widget, not in `Types.h` — which
    /// deliberately has no address parser, because splitting an address decides who a
    /// request is from.
    QString author;
    QString body;
    bool deleted = false;
    /// Nesting depth, 0 for the root thread. A *rendering* of manifest structure: see
    /// the note in `ConversationBody`.
    int depth = 0;
    QList<InlineFormatRun> formattedRuns;
    QList<AttachmentReference> attachments;
    std::optional<ChecklistData> checklist;
    bool unsupported = false;

    friend bool operator==(const RenderedBlock &, const RenderedBlock &) = default;
};

/// Transient paint data. Never folded into a ConversationView or event.
struct RemoteDraftDisplay
{
    QString author;
    QString text;
    int cursor = 0; ///< QString UTF-16 code units; a display caret, not an anchor.
};

/// Renders a `ConversationView`'s blocks, and nothing else.
///
/// ## Nesting is a rendering, never the shape
///
/// AGENTS.md is explicit: structure is separate from content, and replies must not
/// be modelled as nested containers in the canonical shape. This widget honours that
/// by never constructing a nested container at all — every block is a *sibling* in one
/// flat `QVBoxLayout`, and depth is carried in `RenderedBlock` for indentation
/// styling. A `QTreeWidget` whose items contain children would be a nested shape,
/// and the only thing separating it from the canonical model is which side of the
/// screen it is on.
///
/// ## Why flat, in preference to a tree widget
///
/// A tree view's model *is* a tree, and a tree model makes "is this nested?" the
/// default answer for every future question — including "where does a new block go?"
/// and "what happens to this subtree when I delete it?". Stage 1's hard parts are
/// ordering and anchoring, and neither needs a tree to express. If a later stage wants
/// collapse/expand, that is a view concern on top of the same flat list.
///
/// ## Depth comes from the manifest, not from the widget
///
/// Depth is derived from the thread tree — which thread anchors which — and never
/// cached in the source or recomputed from widget geometry. Schema §3.2 says so
/// outright: `thread_order` "deliberately exposes no depth column. Nesting depth is
/// derived from the thread tree at read time, because it is a function of state that
/// can change; a cached depth is a lie waiting for a `block.move`."
class ConversationBody : public QWidget
{
    Q_OBJECT

public:
    explicit ConversationBody(QWidget *parent = nullptr);
    ~ConversationBody() override;

    /// Renders `threads` as one flat list, root thread first.
    ///
    /// The parameter is the thread list rather than the whole view so the widget has
    /// no way to reach for a title or a participant list, and therefore no way to
    /// present something as conversation content that is not.
    void renderThreads(const QList<ThreadSummary> &threads);

    /// The blocks in the order they were rendered. This is the flat list; the order
    /// is the manifest's, resolved by the read side (§1.2's total order).
    QList<RenderedBlock> rendered() const { return m_rendered; }

    /// The delete button for `block`, or nothing — and nothing for a tombstone, because a
    /// button that would only ever restore is not what a reader is looking for. Use
    /// `restoreButtonFor` for that.
    QPushButton *deleteButtonFor(const BlockId &block) const;

    /// The restore button for a tombstone, or nothing.
    QPushButton *restoreButtonFor(const BlockId &block) const;

    /// The reply button for `block`, or nothing. Hidden until the row is hovered or
    /// `revealChrome` is called. A test presses this button, not a coordinate.
    QPushButton *replyButtonFor(const BlockId &block) const;
    /// The plainly named private-reply action, hidden with the other row chrome.
    QPushButton *privateReplyButtonFor(const BlockId &block) const;

    /// Insert a root paragraph immediately after `block`. Same visibility rule as Reply.
    QPushButton *insertButtonFor(const BlockId &block) const;
    /// The Save… action for a rendered attachment, identified by its digest.
    QPushButton *saveAttachmentButtonFor(const QString &digest) const;

    /// The link button for a private child attached to `block`, or nothing if
    /// the current authorized view contains no such child.
    QPushButton *subConversationButtonFor(const BlockId &block,
                                         const ConversationId &conversation) const;

    /// Shows `block`'s Reply, Insert below, and Delete or Restore controls, and hides
    /// every other row's. Hover does this. Tests call it so they are not aiming at pixels.
    void revealChrome(const BlockId &block);

    /// How many blocks are shown. Zero is a legitimate answer for a conversation
    /// whose every block is deleted.
    int blockCount() const { return m_rendered.size(); }

    /// Whether the document accepts edits.
    ///
    /// T-117: a view folded to an earlier sequence is a *historical projection*, and §4.6's
    /// `expected_revision` is what the user was shown — so an edit against a historical view is a
    /// stale revision at best and a lost paragraph at worst. Read-only therefore means two
    /// things, and both are checked: no editor opens, and no hover chrome appears, because a
    /// control that is present and does nothing is worse than one that is absent.
    void setReadOnly(bool readOnly);
    bool isReadOnly() const { return m_readOnly; }
    void setCanWrite(bool canWrite);
    void setCanCreatePrivateReply(bool canCreate);
    void setChecklistItemsEnabled(bool enabled);

    /// The text of the placeholder shown when there are no live blocks.
    QString emptyText() const;

    /// The deepest nesting level rendered, 0 when everything is in the root thread.
    /// Asserted by the shell test so "replies are not rendered as children" has a
    /// number attached.
    int maxDepth() const;

    /// Puts `block` into edit mode, in place, with its current body.
    ///
    /// In place rather than in a separate box because that is the whole of what made
    /// Wave feel like a shared document rather than a chat log: you clicked the sentence
    /// and typed in it. A dialog with the block in it would be a message editor.
    ///
    /// Returns false for a block that is not on screen or is a tombstone. §4.6 rejects
    /// `replace_body` on a deleted block, so offering the affordance would be offering
    /// something the host must refuse.
    bool startEditing(const BlockId &block);

    /// Opens a reply editor in `anchor`'s own thread, immediately below that thread's
    /// blocks.
    ///
    /// **The anchor is the whole of T-106.** There is no position argument and no way to
    /// pass one: §4.5.1 derives the reply's thread from the anchor block's *id*, so
    /// inserting text anywhere else in the conversation cannot move this reply, because
    /// nothing about it refers to a place.
    ///
    /// Returns false when `anchor` is not on screen. Replying to a tombstone is legal
    /// (§4.8) and is *not* refused here — the tombstone is still on screen, and refusing
    /// would be the interesting behaviour to get wrong.
    bool startReplying(const BlockId &anchor);

    /// Leaves edit mode without emitting anything. Used when the conversation closes or
    /// is re-read, where an in-flight edit has already been answered or abandoned.
    void cancelEditing();

    /// Leaves reply mode without emitting anything, on the same terms as
    /// `cancelEditing`. Nothing was sent, so nothing has to be withdrawn.
    void cancelReplying();

    /// The block being edited, or nothing.
    std::optional<BlockId> editingBlock() const { return m_editing; }

    /// The block a reply is being written to, or nothing. Separate from `editingBlock`
    /// because the two are different operations on different objects, and conflating them
    /// is how a reply ends up overwriting the thing it answers.
    std::optional<BlockId> replyingTo() const { return m_replyingTo; }

    /// The text in the reply editor.
    QString replyText() const;

    /// Replaces the text in the open editor without reopening it. Used when a re-render
    /// has to put a draft back, and by tests that are not synthesising keystrokes.
    void setEditingText(const QString &text);
    void setReplyText(const QString &text);

    /// Opens an editor that will become a root paragraph placed after `block`.
    bool startInserting(const BlockId &block);
    void cancelInserting();
    void setInsertText(const QString &text);
    QString insertText() const;
    std::optional<BlockId> insertingBelow() const { return m_insertingBelow; }

    /// The text currently in the editor, for a caller that needs it before the edit
    /// resolves. Empty when nothing is being edited.
    QString editingText() const;
    void setEditingStatus(const QString &text);
    QString editingStatusText() const;
    int editingCursor() const;
    void setEditingCursor(int cursor);

    /// Refreshes only preview labels, preserving any open local editor and caret.
    void setRemoteDrafts(const QHash<QString, QList<RemoteDraftDisplay>> &drafts);
    QString renderedDraftsFor(const BlockId &block) const;
    void setChecklistItemChecked(const BlockId &block, const QString &itemId, bool checked);

    /// The body text shown for `block`, or nothing if it is not on screen. So a test can
    /// assert what the pane *displays* rather than what it was handed.
    QString displayedBody(const BlockId &block) const;

Q_SIGNALS:
    /// The user clicked a live block. Wave opened the blip on a single click, and the
    /// pane decides whether that means "edit" — which it does at stage 1, because there
    /// is nothing else a click could mean yet.
    void blockActivated(const Wave::BlockId &block);

    /// The user committed an edit. Carries the block and its new body; the pane supplies
    /// the revision, because the revision is the *host's* answer about what the user was
    /// shown and only the pane knows which read produced it.
    void editCommitted(const Wave::BlockId &block, const QString &body);
    void checklistItemToggled(const Wave::BlockId &block, const QString &itemId, bool checked);
    void checklistEditRequested(const Wave::BlockId &block);
    void privateReplyRequested(const Wave::BlockId &block);

    /// The user's current block text/caret, not a durable edit.
    void editingChanged(const Wave::BlockId &block, const QString &body, int cursor);
    void editBlurred(const Wave::BlockId &block);

    /// The user abandoned text still in the editor with Escape. A previously
    /// accepted pause edit remains in the log, and an in-flight one may land.
    void editCancelled(const Wave::BlockId &block);

    /// The user asked to reply to `block`. The *pane* opens the editor rather than this
    /// widget doing it itself, because the pane owns conversation-level state — whether
    /// there is a writer, whether the block is still there — and a button that opened its
    /// own editor would bypass all of it.
    void replyRequested(const Wave::BlockId &block);

    /// The user asked to insert a paragraph after `block`, in that block's thread.
    void insertBelowRequested(const Wave::BlockId &block);

    /// A visible link on a parent block was followed. The window owns source
    /// reads and performs the navigation after rechecking current visibility.
    void subConversationRequested(const Wave::ConversationId &conversation);
    void attachmentSaveRequested(const QString &digest, const QString &name, qint64 size);

    /// A reply thread was collapsed or expanded. The pane re-renders; the set of
    /// collapsed thread ids stays here, because it is view state and not a log fact.
    void presentationChanged();

    /// The user asked to delete `block`.
    void deleteRequested(const Wave::BlockId &block);

    /// The user asked to restore a tombstoned `block`.
    ///
    /// §4.8's inverse is a flag flip, not a resurrection: the content was never erased,
    /// so "restore" means "clear the flag". Naming it separately is what stops the word
    /// "delete" implying content loss anywhere in this code.
    void restoreRequested(const Wave::BlockId &block);

    /// A reply was committed. Carries the **anchor** and the body — never a position.
    void replyCommitted(const Wave::BlockId &anchor, const QString &body);

    /// A paragraph was committed to be placed after `after`.
    void insertCommitted(const Wave::BlockId &after, const QString &body);

    /// An insert was abandoned.
    void insertCancelled(const Wave::BlockId &after);

    /// A reply was abandoned.
    void replyCancelled(const Wave::BlockId &anchor);

protected:
    /// The width changed, so every wrapped body has to be re-measured.
    ///
    /// Out of line rather than inline because the reason is not obvious and the comment
    /// is load-bearing: a word-wrapped `QLabel` cannot be sized by a layout, and this is
    /// where the real width finally exists.
    void resizeEvent(QResizeEvent *event) override;

private:
    /// Appends one block's row to the flat layout, indented by `depth`.
    /// `showAuthor` is false when this paragraph continues the previous gutter.
    void appendBlock(const BlockSummary &block, int depth, bool showAuthor);

    /// A one-line control that collapses `thread`. A sibling, not a parent of the replies.
    void appendThreadToggle(const ThreadSummary &thread, int depth);

    /// The row widget showing `block`, or nothing.
    QWidget *rowFor(const BlockId &block) const;

    /// Handles Enter to commit and Escape to cancel inside the editor.
    ///
    /// An event filter rather than a signal: neither `QPlainTextEdit` nor `QTextEdit`
    /// emits `returnPressed` — that is a `QLineEdit` signal — and this is the same
    /// arrangement the composer uses.
    bool eventFilter(QObject *watched, QEvent *event) override;

    /// Re-measures every wrapped body at the width actually available.
    void relayoutRows();
    void updateDraftLabel(const QString &block);

    QVBoxLayout *m_layout = nullptr;
    QList<RenderedBlock> m_rendered;
    /// Rows by block id, so an edit can find the row it belongs to. Keyed by identity for
    /// the same reason the pending blocks are keyed by conversation: a row index is
    /// invalidated by any re-render, and the block it pointed at is not.
    QHash<QString, QWidget *> m_rows;
    QHash<QString, QWidget *> m_actionRows;
    bool m_rendering = false;
    QPointer<QWidget> m_pressedTextWidget;
    std::optional<BlockId> m_pressedTextBlock;
    QPoint m_textPressGlobalPosition;
    bool m_chromeUpdating = false;
    QHash<QString, QLabel *> m_draftLabels;
    QHash<QString, QList<RemoteDraftDisplay>> m_remoteDrafts;
    /// The reply button per block, so the pane and the tests can reach the affordance
    /// rather than the tests synthesising clicks on coordinates.
    QHash<QString, QPushButton *> m_replyButtons;
    QHash<QString, QPushButton *> m_privateReplyButtons;
    QHash<QString, QPushButton *> m_insertButtons;
    /// Thread ids the reader has collapsed. Survives a re-render. Dies with the widget.
    QSet<QString> m_collapsed;
    /// The delete button per block. A tombstone gets a *restore* button instead, and
    /// only one of the two is ever in these maps for a given block.
    QHash<QString, QPushButton *> m_deleteButtons;
    QHash<QString, QPushButton *> m_restoreButtons;
    QHash<QString, QPushButton *> m_subConversationButtons;
    /// The live editor, or nothing. Held so `cancelEditing` and the commit path do not
    /// have to search for it, and so exactly one block can be in edit mode.
    QPlainTextEdit *m_editor = nullptr;
    QWidget *m_editorContainer = nullptr;
    QLabel *m_editorStatus = nullptr;
    QWidget *m_editorRow = nullptr;
    QLabel *m_editorReplaced = nullptr;
    std::optional<BlockId> m_editing;
    /// The reply editor and the anchor it answers.
    QPlainTextEdit *m_replyEditor = nullptr;
    std::optional<BlockId> m_replyingTo;
    QPlainTextEdit *m_insertEditor = nullptr;
    std::optional<BlockId> m_insertingBelow;
    /// T-117. See `setReadOnly`.
    bool m_readOnly = false;
    bool m_canWrite = true;
    bool m_canCreatePrivateReply = true;
    /// Which block's chrome a hover revealed, so leaving read-only hides exactly that row and
    /// returning to the head restores it rather than leaving the document with no hover at all.
    QSet<QString> m_chromeShown;
};

} // namespace Wave
