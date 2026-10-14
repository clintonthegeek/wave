// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"
#include "wave/ConversationWriter.h"
#include "wave/WaveTransport.h"

#include "ConversationBody.h"
#include "ParticipantBar.h"
#include "PlaybackBar.h"

#include <QWidget>
#include <QHash>
#include <QTimer>

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;

namespace Wave
{

class ConversationBody;
class ConversationComposer;
class ConversationWriter;
class AttachmentTransfer;

/// The right pane: the header and the document.
///
/// The end of the root thread is a quiet field inside the scroll column, not a
/// composer docked under it (ADR 0008). `composer()` is that field.
///
/// ## Structure is rendered, never nested
///
/// `ConversationBody` draws every block as a *sibling* row and carries nesting depth
/// as a number. `AGENTS.md` forbids modelling replies as nested containers in the
/// canonical shape; a widget tree is the one place that rule is hardest to enforce,
/// because a nested `QWidget` looks exactly like the structure it is forbidden to
/// encode. So the pane holds a flat list and an indent.
///
/// ## The header is part of the conversation, not content
///
/// Title, participants and creator are rendered here rather than as blocks, because
/// `CreateConversation` and `RenameConversation` carry them (§4.1, §4.2) and there is
/// no operation that turns a title into a block. Making the header a special first
/// block would invent an ordering relationship the log does not have.
class ConversationPane : public QWidget
{
    Q_OBJECT

public:
    explicit ConversationPane(QWidget *parent = nullptr);
    ~ConversationPane() override;

    /// Shows `view`. An empty optional means "no conversation is open, or it is
    /// not visible to this user" — §3.1 requires the same answer for both, so the
    /// pane cannot tell them apart and must not pretend to.
    void setConversation(std::optional<ConversationView> view);

    /// The conversation currently shown, or nothing.
    std::optional<ConversationView> conversation() const { return m_view; }

    /// The participant line as rendered, and its tooltip. Asserted by the shell
    /// test so "how many people are in this" is a fact about the widget rather
    /// than about the string a test recomputed.
    QString renderedParticipants() const;
    QString renderedCreator() const;

    /// True when a conversation is open. Distinguishes "open and empty" from
    /// "nothing open", which the empty state needs.
    bool hasConversation() const { return m_view.has_value(); }

    /// The title text currently rendered. Exposed so a test can assert what the
    /// user sees without reaching into a private label, and so the i18n string
    /// used by the test is the same one the widget uses.
    QString renderedTitle() const;

    /// The "nothing open" text currently shown.
    QString emptyStateText() const;

    /// The rendered body, for assertions about what a user can see. Exposed rather
    /// than reaching for a child by object name, because the tests must assert on the
    /// widget's own account of itself.
    ConversationBody *body() const { return m_body; }

    /// The composer, bound to the same conversation as the body.
    ConversationComposer *composer() const { return m_composer; }

    /// Membership, and the two operations that change it. T-108.
    ParticipantBar *participantBar() const { return m_participants; }

    /// Play, pause and the scrubber. T-117.
    PlaybackBar *playbackBar() const { return m_playback; }

    /// Whether the open view is at the conversation's head.
    ///
    /// The fact every write decision hangs off while T-117's playback exists: a view folded to
    /// an earlier sequence is a historical projection, and §4.6's `expected_revision` is what the
    /// reader was shown — so editing one is a stale revision at best. The pane asks this rather
    /// than tracking a flag, because the answer is in the view it was just handed and a remembered
    /// flag would be a second copy of it.
    bool isAtHead() const { return m_atHead; }

    /// The Done button — T-116, and the only control in this pane that writes read state.
    ///
    /// Enabled by a conversation being open, not by the pane having a writer: filing a wave away
    /// is a fact about this device and not a privilege, so a read-only content client can still
    /// curate its own Inbox.
    ///
    /// Exposed so a test presses *this* rather than calling something more private. Pressing
    /// it emits `doneRequested`; the pane does not perform the write itself, because filing a
    /// wave away is a fact about this actor's device and the source is what owns that. A pane
    /// holding a `ConversationSource` to do it would be the dependency ADR 0007 exists to keep
    /// out of the widget layer.
    QPushButton *doneButton() const { return m_done; }

    /// §4.3: grants `participant` `role` in the open conversation.
    ///
    /// Not optimistic, unlike a contribution or a reply. A participant the host refused must
    /// not appear in the header, and a name in the header that the log does not hold is a
    /// stronger lie than a block that is briefly late: the header is what people use to decide
    /// who they are talking to.
    ///
    /// A **rejection** (a malformed address, §1.1) keeps the typed address in the field. A
    /// **refusal** (not an owner, §4.3) clears it, because a refusal must carry no detail about
    /// why and leaving the address there would invite the same attempt again.
    void addParticipant(const Actor &participant, Role role = Role::Participant);

    /// §4.4: removes `participant` from the open conversation.
    void removeParticipant(const Actor &participant);

    /// A short, user-facing account of the last refused or rejected membership change, or
    /// empty. Reported rather than swallowed: §3.1 refuses removing the last owner, and this
    /// bar offers that button on purpose.
    QString membershipError() const { return m_membershipError; }

    /// Gives the pane a writer to send through. Held, not owned; null makes the pane
    /// read-only.
    ///
    /// Separate from the constructor because the writer comes from the store layer and
    /// the *window* wires it: a pane that constructed its own writer would be reaching
    /// past the injection point that ADR 0007 established.
    void setWriter(ConversationWriter *writer);
    ConversationWriter *writer() const { return m_writer; }
    void setAttachmentTransfer(AttachmentTransfer *transfer);
    QPushButton *attachFileButton() const { return m_attachFile; }

    /// Which participants this user may be offered removal for, or an empty list for none.
    ///
    /// A **client-side capability**, not an authorisation decision. It comes from how this
    /// client is configured — stage 1 has one identity and no accounts, so in practice it is
    /// "everybody" or "nobody" — and never from the view. The bar is deliberately not told
    /// roles, so it cannot work out for itself who is allowed to remove whom.
    void setRemovableParticipants(const QStringList &addresses);
    QStringList removableParticipants() const { return m_removableParticipants; }

    /// Who a pending block is displayed as. Optional, and never defaulted: an unknown
    /// author renders as no name rather than as a fabricated one, because a block
    /// attributed to the wrong person is worse than an unattributed one.
    void setLocalActor(const Actor &actor);

    /// How many blocks are shown for the *open* conversation that are not yet in the log.
    ///
    /// Zero in the steady state; asserted by tests to prove an optimistic block was
    /// withdrawn rather than left behind, since a leftover would be a block in the
    /// rendering that the log never heard about. Scoped to the open conversation, so
    /// switching waves reports honestly instead of counting another wave's.
    int pendingCount() const
    {
        if (!m_view.has_value())
            return 0;
        // Replies are blocks too. Counting only root contributions reported "nothing
        // pending" while an optimistic reply was still on screen beside the committed one.
        return m_pending.value(m_view->id.value).size()
               + m_pendingReplies.value(m_view->id.value).size();
    }

    /// Appends `body` optimistically and submits it, withdrawing it if the host
    /// refuses.
    ///
    /// The optimistic copy is rendered *before* the submission, not after. That is
    /// `AGENTS.md`'s rule — "local actions apply and render immediately, never block the
    /// user on a server round-trip" — and stage 1's transport answering synchronously
    /// does not make the order irrelevant: stage 2 is the same code with an answer that
    /// arrives later, and code that renders on response cannot be made optimistic
    /// without being rewritten.
    ///
    /// On refusal the text is restored into the composer and the block is withdrawn, so
    /// a user who loses nothing can retry.
    void submitContribution(const QString &body);
    void chooseAttachmentFile();
    /// Processes a path returned by the file chooser; paths remain local UI data.
    void uploadAttachmentFile(const QString &path);
    void saveAttachment(const QString &digest, const QString &name, qint64 size);

    /// The block currently being edited, or nothing.
    std::optional<BlockId> editingBlock() const { return m_editing; }

    /// Opens `block` for editing, recording the revision the view holds for it.
    ///
    /// Public because it is a real operation and not a test affordance: the body's click
    /// calls it, and so can anything else that knows which block a user means.
    void beginEditing(const BlockId &block);

    /// Commits an edit with `body`, sending §4.6's
    /// `ReplaceBody(expected_revision, body)` for the revision recorded by
    /// `beginEditing`.
    ///
    /// Takes the block explicitly rather than reading `m_editing`, because the commit
    /// *ends* the edit and a caller that forgot which block it was editing would then be
    /// committing to nothing — silently, which is the failure mode this whole feature is
    /// about avoiding.
    void commitEdit(const BlockId &block, const QString &body);
    void toggleChecklistItem(const BlockId &block, const QString &itemId, bool checked);
    void createChecklist();
    void editChecklist(const BlockId &block);
    void submitChecklist(const std::optional<BlockId> &block, const ChecklistData &data);
    void createPrivateReply(const BlockId &block);

    /// Abandons an edit. Nothing was sent, so nothing is withdrawn.
    void cancelEdit(const BlockId &block);

    /// Opens a reply editor anchored to `block`.
    void beginReply(const BlockId &block);

    /// Sends `body` as a reply to `anchor`.
    ///
    /// §4.5.1: `anchor_block_id` alone, and the store derives the reply's thread from the
    /// anchor's id. **No position appears in this call.** That is not a simplification —
    /// it is the property T-106 exists to establish, and a signature with an offset in
    /// it would let the next caller reach for one.
    void commitReply(const BlockId &anchor, const QString &body);

    /// Abandons a reply. Nothing was sent.
    void cancelReply(const BlockId &anchor);

    /// Opens an editor that inserts a paragraph after `block` in its thread.
    void beginInsertBelow(const BlockId &block);

    /// Sends `body` as a block placed immediately after `after`.
    void commitInsertBelow(const BlockId &after, const QString &body);

    /// Abandons an insert. Nothing was sent.
    void cancelInsertBelow(const BlockId &after);

    /// The block a reply is being written to, or nothing.
    std::optional<BlockId> replyingTo() const { return m_replyingTo; }

    /// Sends §4.8's `block.set_deleted { block_id, deleted: true }` for `block`.
    ///
    /// Optimistic like everything else here: the block is struck through immediately and
    /// withdrawn if the host refuses. §4.8 retains the content, so "delete" in this code
    /// means *marked*, and the optimistic rendering says exactly that rather than making
    /// the text vanish — a disappearing block would tell the user the wrong thing about
    /// what the log holds.
    ///
    /// Anchored replies are untouched by this, and that is the spec's whole point: Wave
    /// destroyed inline replies in the same action, and keeping them is what lets this
    /// button exist at all without taking a conversation apart.
    void softDelete(const BlockId &block);

    /// Clears `block`'s tombstone flag — §4.8's inverse, sent as a setter with
    /// `deleted: false`.
    ///
    /// Not "undo". Undo restores the flag to its value *before* the event; this sets it to
    /// false, which differs on a block that was already deleted before the delete being
    /// undone. The spec separates those two cases deliberately, and conflating them here
    /// would put the difference back in the client where it cannot be seen.
    void restoreBlock(const BlockId &block);

    /// A short, user-facing account of the last failed delete or restore, or empty.
    QString deletionError() const { return m_deletionError; }

    /// Whether the title is currently editable. A real fact about the widget, and the
    /// one the shell test asserts rather than looking for a line edit by object name.
    bool isRenaming() const { return m_renameField != nullptr; }

    /// Opens the title for editing, seeded with what is shown.
    ///
    /// Public because the affordance is a real thing a user can do — clicking the title —
    /// and the pane, not the window, is what owns the title.
    void beginRename();

    /// Sends §4.2's `conversation.rename` with `title`.
    ///
    /// Optimistic, like every other local action: the header shows the new title before
    /// the submission returns, and puts the old one back if the host refuses. A rename that
    /// waits for an answer feels like the application did not hear you, and the whole
    /// point of this task is that renaming feels instant.
    void commitRename(const QString &title);

    /// Abandons a rename. Nothing was sent.
    void cancelRename();

    /// A short, user-facing account of the last failed rename, or empty.
    QString renameError() const { return m_renameError; }

    /// The title currently shown, which during a rename is what the field holds rather
    /// than what the log does. `renderedTitle()` answers what the user sees.
    QString titleBeforeRename() const { return m_titleBeforeRename; }

    /// The text shown for `block`, or nothing if it is not on screen.
    QString displayedBody(const BlockId &block) const;

Q_SIGNALS:
    /// The user pressed Done on the open conversation.
    ///
    /// Carries the id rather than being read off the pane, so the receiver cannot act on a
    /// different conversation than the one the user was looking at — the same rule as every
    /// other id-carrying signal in this file.
    void doneRequested(const Wave::ConversationId &conversation);

    /// T-117: the reader scrubbed to `seq`, or Play walked to it. The pane does not fetch the
    /// view — it has no source (ADR 0007) — so this is a *request* and the window performs it.
    ///
    /// Signal rather than a slot, so nothing inside the widget can answer it: the pane is not
    /// allowed to decide what a sequence renders to, because that decision needs the events.
    void playbackPositionRequested(const Wave::Seq &seq);
    void semanticEventRequested(Wave::SemanticEventKind kind, const Wave::Seq &after);

    /// The user followed a private child link from the parent. The window asks
    /// `ConversationSource` for the current authorized view before opening it.
    void subConversationRequested(const Wave::ConversationId &conversation);

private:
    ConversationWriter *m_writer = nullptr;
    AttachmentTransfer *m_attachmentTransfer = nullptr;
    QPushButton *m_attachFile = nullptr;
    QPushButton *m_createChecklist = nullptr;

    struct RemoteDraft
    {
        Actor author;
        DraftPreview preview;
    };
    /// Current conversation only; cleared on navigation, playback and disconnect.
    QHash<QString, QList<RemoteDraft>> m_remoteDrafts;
    std::optional<DraftPreview> m_publishedDraft;
    void publishLocalDraft(const BlockId &block, const QString &body, int cursor);
    void withdrawLocalDraft();
    void onRemoteDraft(const Actor &author, const DraftPreview &draft);
    void onRemoteWithdraw(const Actor &author, const ConversationId &conversation,
                          const BlockId &block);
    void refreshRemoteDrafts();

    struct AutoSave
    {
        ConversationId conversation;
        BlockId block;
        Revision expected;
        QString body;
    };
    QString m_autoSaveBatchId;
    QTimer m_pauseTimer;
    std::optional<AutoSave> m_autoSave;
    std::optional<Revision> m_waitingForAcceptedRevision;
    QString m_lastAcceptedEditorText;
    QString m_lastObservedEditorText;
    bool m_finishOnAccepted = false;
    void onEditingChanged(const BlockId &block, const QString &body, int cursor);
    void flushPauseEdit();
    void onAutoEditResolved(const ConversationId &conversation, const BlockId &block,
                            ConversationWriter::Submission verdict, bool staleRevision);
    void resumeAfterAcceptedRevision();
    void closeEditAfterSave();

    /// The revision of the block being edited, as last read.
    ///
    /// Held here and nowhere else, and this is the whole of §4.6's conflict detection:
    /// `expected_revision` is what the user was shown, so it has to come from the view
    /// that was rendered — not from a counter, and not from a revision the widget
    /// invented. A default of `NoRevision` here would be a client asserting the block
    /// does not exist, and the host would correctly reject it.
    ///
    /// A re-read does not move this. The editor was opened against one revision, and
    /// sending a later one would be claiming the user had seen text they had not.
    /// The one exception is `m_adoptEditingRevision`: a conflict editor opened before
    /// the winning edit had reached the view, which adopts the newer revision once.
    std::optional<Revision> m_editingRevision;

    /// The block being edited, or nothing. Present so a test can assert that an editor
    /// is open, and so a re-render knows there is one to close.
    std::optional<BlockId> m_editing;

    /// True only for the editor T-205 reopened after `StaleRevision`, and only while
    /// that editor is still aimed at the revision the host just rejected. The next
    /// view that carries a different revision for the same block adopts it, once.
    /// A normal edit never sets this.
    bool m_adoptEditingRevision = false;

    void buildUi();
    void showNothing();

    /// Re-renders committed blocks plus every pending one. Called after either changes,
    /// so the two can never disagree about what is on screen.
    void renderBody();

    /// Slots for the body's signals. Thin, and named separately from the public entry
    /// points so the wiring is visible where it happens.
    void onBlockActivated(const BlockId &block);

    /// The user asked to mark `block` deleted, or to clear the flag. One handler for
    /// both, because §4.8 is one operation with a boolean and splitting it would put a
    /// decision here that the spec has already made.
    void onSetDeleted(const BlockId &block, bool deleted);
    void onEditCommitted(const BlockId &block, const QString &body);
    void onEditCancelled(const BlockId &block);

    /// The revision the open view holds for `block`, or nothing when the block is not on
    /// screen. §4.6's `expected_revision` comes from here and nowhere else.
    std::optional<Revision> revisionFor(const BlockId &block) const;

    /// §4.6: the host rejected `expected` as stale. The block on screen stays the
    /// host's. The editor comes back with `body`, aimed at whatever revision the view
    /// holds now, so a retry is not sent against the revision that just failed.
    void presentStaleEdit(const BlockId &block, Revision expected, const QString &body);
    void presentRefusedEdit(const BlockId &block, const QString &body, const QString &reason);

    /// A submission for `conversation` has been answered. Withdraws the optimistic
    /// block and reports `reason`, or clears the error when it is empty.
    ///
    /// Ignored for a conversation that is not on screen: an answer about a wave the user
    /// has since closed must not disturb the one they are looking at. Same class of bug
    /// as a selection silently following a row.
    void onSubmissionResolved(const ConversationId &conversation, const QString &reason);
    void onBatchSettled(const ConversationId &conversation, const QString &batchId,
                       ConversationWriter::Submission verdict, const QString &reason);

    /// The pending blocks for `id`. Non-const because it creates the entry on first
    /// write, which is why callers that only read use `pendingCount()` instead.
    struct PendingContribution
    {
        QString body;
        QString batchId;
        QList<AttachmentReference> attachments;
        bool attachmentContribution = false;
        /// Set when the paragraph is placed after a named block. Empty means the
        /// tail of the root thread, which is what the end-of-thread field sends.
        std::optional<BlockId> after;

        friend bool operator==(const PendingContribution &, const PendingContribution &) = default;
    };

    QList<PendingContribution> &pendingFor(const ConversationId &id);

    QLabel *m_title = nullptr;
    /// Membership, and the add/remove affordances. Was a single italic summary label, which
    /// could describe who is in a conversation but not change it. Kept the name so the existing
    /// object name in the tests still means the same thing.
    ParticipantBar *m_participants = nullptr;
    /// T-117's transport for history. Holds the two ends of the scrubber and a timer; never a
    /// document.
    PlaybackBar *m_playback = nullptr;

    /// Whether the open view is the conversation's head, derived from the view in `setConversation`
    /// and never remembered separately.
    bool m_atHead = true;
    /// Files the open conversation away. T-116; enabled by a conversation being open and
    /// labelled from `ConversationView::archived`. Deliberately *not* gated on `m_writer`: it
    /// does not write through the writer, it asks the source to change local read state.
    QPushButton *m_done = nullptr;
    QLabel *m_creator = nullptr;
    ConversationBody *m_body = nullptr;
    ConversationComposer *m_composer = nullptr;
    QStackedWidget *m_stack = nullptr;
    QWidget *m_openPage = nullptr;
    QWidget *m_emptyPage = nullptr;

    std::optional<ConversationView> m_view;
    /// Blocks shown but not yet in the log, **keyed by conversation**.
    ///
    /// Keyed rather than a single list because a submission outlives the conversation
    /// being on screen: the user can switch away and back while it is in flight, and an
    /// unkeyed list would either lose the optimistic block or show it in the wrong wave.
    /// This is the same rule as `ConversationListModel` re-checking membership by
    /// conversation id rather than by row — a row index is not an identity.
    ///
    /// Held here rather than in the composer because the body is what has to agree with
    /// them: `ConversationBody` renders the conversation, so the optimistic copy belongs
    /// beside it and nowhere else.
    QHash<QString, QList<PendingContribution>> m_pending;

    /// A reply composed but not yet answered, keyed by conversation like `m_pending`.
    ///
    /// It carries its *anchor*, which is the whole point: the optimistic copy has to be
    /// rendered under the block it answers, and a pending block with no anchor could only
    /// be appended somewhere arbitrary — which is the failure mode of anchoring by
    /// position all over again.
    struct PendingReply
    {
        BlockId anchor;
        QString body;
        QString batchId;
    };
    QHash<QString, QList<PendingReply>> m_pendingReplies;

    /// An edit that has been sent and not yet settled, keyed by conversation.
    ///
    /// Not rendered. An edit is not optimistic: the paragraph on screen stays the one
    /// the host holds, and this record exists so a late answer can still tell the user
    /// and hand their text back. One editor, so one entry.
    struct PendingEdit
    {
        BlockId block;
        Revision expected;
        QString body;
        QString batchId;
    };
    QHash<QString, PendingEdit> m_pendingEdits;

    struct PendingChecklistToggle
    {
        BlockId block;
        QString itemId;
        bool previous = false;
    };
    QHash<QString, PendingChecklistToggle> m_pendingChecklistToggles;
    struct PendingChecklistEdit
    {
        BlockId block;
        ChecklistData data;
        QString batchId;
    };
    QHash<QString, PendingChecklistEdit> m_pendingChecklistEdits;
    QHash<QString, ChecklistData> m_recoverableChecklistEdits;
    QHash<QString, ChecklistData> m_recoverableChecklistCreations;
    std::optional<ChecklistData> m_pendingChecklistCreation;
    QString m_pendingChecklistCreationBatchId;

    /// A stale edit whose answer arrived while its conversation was not on screen.
    ///
    /// Shown when that conversation is opened again. Dropping it would make the
    /// notification optional, which is the thing T-205 exists to forbid, and showing
    /// it over the conversation the user is looking at is the bug the early return
    /// below is there to prevent.
    QHash<QString, PendingEdit> m_unseenStaleEdits;

    std::optional<BlockId> m_replyingTo;
    std::optional<BlockId> m_insertingBelow;

    /// Why the last `block.set_deleted` failed, or empty.
    QString m_deletionError;

    /// The title as the log last held it, while a rename is in flight.
    ///
    /// Held so a refusal can put back exactly what was there. Not re-read from the view at
    /// refusal time: by then the view may have been replaced by a re-read that carries the
    /// *old* title again, and "restore what the log holds" would then be a second guess
    /// rather than the fact. The fact is what the user was looking at when they typed.
    QString m_titleBeforeRename;

    /// The editable title, or null when the title is a label. Swapped in and out rather
    /// than always-present-and-hidden, because a hidden line edit in the layout still takes
    /// its space and its focus policy — the same class of bug as the invisible Reply
    /// button, one level up.
    QLineEdit *m_renameField = nullptr;

    /// Why the last rename failed, or empty.
    QString m_renameError;

    /// Why the last membership change failed, or empty.
    QString m_membershipError;

    /// Which participants the local user may be offered removal for.
    ///
    /// A *client-side capability*, not an authorisation judgement: it comes from how this
    /// window was configured, never from the view. `ParticipantBar` is documented on why it is
    /// not given roles.
    QStringList m_removableParticipants;

protected:
    /// Clicks on the title become `beginRename`. The filter also covers the line edit's
    /// events while it is in place, which is why it is installed once at construction rather
    /// than swapped with the widget.
    bool eventFilter(QObject *watched, QEvent *event) override;
    /// Who to attribute an optimistic block to. The conversation's creator is a
    /// reasonable guess and *not* a reliable one — the person typing is not always the
    /// person who created the wave — so it is displayed as the local user where one is
    /// known, and the real author appears when the host's answer replaces the pending
    /// block.
    Actor m_localActor;
};

} // namespace Wave
