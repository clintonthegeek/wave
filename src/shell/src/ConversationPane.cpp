// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationPane.h"

#include "ConversationBody.h"
#include "ConversationComposer.h"
#include "ChecklistEditorDialog.h"
#include "PrivateReplyDialog.h"

#include "wave/ConversationWriter.h"
#include "wave/Document.h"
#include "wave/AttachmentTransfer.h"

#include <KLocalizedString>

#include <QFont>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QDialog>
#include <QCryptographicHash>
#include <QMimeDatabase>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QPointer>
#include <QUuid>

#include <algorithm>

namespace Wave
{

namespace
{

/// The notice that stands in for the block list.
QString emptyNotice()
{
    return i18n("Select a wave to read it.");
}

} // namespace

ConversationPane::ConversationPane(QWidget *parent)
    : QWidget(parent)
{
    m_pauseTimer.setSingleShot(true);
    m_pauseTimer.setInterval(750);
    connect(&m_pauseTimer, &QTimer::timeout, this, &ConversationPane::flushPauseEdit);
    buildUi();
    m_body->setCanWrite(false);
    showNothing();
}

ConversationPane::~ConversationPane() = default;

bool ConversationPane::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_title && event->type() == QEvent::MouseButtonRelease) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            // Only a press that started on the title counts. A drag that began in the body
            // and finished here has selected something, and turning that into a rename would
            // throw the selection away and put an editor on screen.
            if (m_title->rect().contains(mouse->position().toPoint())
                && mouse->position().toPoint()
                       == QPoint(m_title->mapFromGlobal(mouse->globalPosition().toPoint()))) {
                beginRename();
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ConversationPane::buildUi()
{
    setObjectName(QStringLiteral("conversationPane"));

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("conversationPaneStack"));

    // --- the empty page -------------------------------------------------------
    m_emptyPage = new QWidget(m_stack);
    auto *emptyLayout = new QVBoxLayout(m_emptyPage);
    emptyLayout->setContentsMargins(24, 24, 24, 24);
    auto *emptyLabel = new QLabel(emptyNotice(), m_emptyPage);
    emptyLabel->setObjectName(QStringLiteral("conversationEmptyLabel"));
    emptyLabel->setAlignment(Qt::AlignCenter);
    emptyLabel->setWordWrap(true);
    emptyLayout->addWidget(emptyLabel);

    // --- the open page --------------------------------------------------------
    m_openPage = new QWidget(m_stack);
    auto *openLayout = new QVBoxLayout(m_openPage);
    openLayout->setContentsMargins(16, 12, 16, 12);
    openLayout->setSpacing(6);

    m_title = new QLabel(m_openPage);
    m_title->setObjectName(QStringLiteral("conversationTitle"));
    QFont titleFont = m_title->font();
    titleFont.setPointSize(titleFont.pointSize() + 3);
    titleFont.setBold(true);
    m_title->setFont(titleFont);
    // A long title elides rather than forcing the splitter wider: the
    // conversation pane is the flexible one, and a title is not a layout
    // decision.
    m_title->setWordWrap(true);
    // Click to rename. The title is also the conversation's identity, so this is where a
    // user reaches for it, and the pointing-hand cursor is what makes that legible before
    // the click happens.
    //
    // An event filter rather than a subclass, for the same reason `ConversationBody` uses
    // one: `QLabel::mousePressEvent` is protected, so connecting to it means subclassing a
    // widget this file builds and throws away — more machinery than one click is worth.
    //
    // The click is consumed so a click does not begin a text selection instead of a rename.
    // Dragging still selects, which is how a title gets copied.
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_title->setCursor(Qt::PointingHandCursor);
    m_title->setToolTip(i18n("Click to rename this wave."));
    m_title->installEventFilter(this);

    // A widget rather than a label, from T-108. The label could say who is in the
    // conversation; it could not change it. Its object name is unchanged so every existing
    // assertion still refers to the same thing — `renderedParticipants()` reads through to the
    // bar rather than to a `QLabel::text()` that no longer exists.
    m_participants = new ParticipantBar(m_openPage);
    m_participants->setObjectName(QStringLiteral("conversationParticipants"));

    // Kept so a later header can name the creator without a new widget, and hidden:
    // the document starts at the title. "Started by" was a chat transcript's byline.
    m_creator = new QLabel(m_openPage);
    m_creator->setObjectName(QStringLiteral("conversationCreator"));
    m_creator->hide();

    // Done, per ADR 0008 and T-116: the action that files a wave away, and the only one that
    // writes read state.
    //
    // Deliberately *not* in the docked composer and not in the document flow: Done is a
    // statement about the whole conversation, not about a paragraph, so it belongs with the
    // title and the face strip. And deliberately not automatic — the old rule was "opening
    // advances the cursor", which meant reading a wave removed it from the Inbox.
    //
    // Enabled by a conversation simply being open — **not** by `m_writer`. That was the first
    // gate written and it was wrong: Done does not write through the writer at all, it asks the
    // *source* to change read state on this device, so a writer says nothing about whether it can
    // work. Filing a wave away is a local fact (schema §2) and not a privilege, which means a
    // read-only *content* client should still be able to curate its own Inbox.
    //
    // Its label follows `ConversationView::archived`, because a button that has to guess whether
    // a wave is already filed is a button that guesses.
    m_done = new QPushButton(m_openPage);
    m_done->setObjectName(QStringLiteral("conversationDoneButton"));
    m_done->setText(i18n("Done"));
    m_done->setToolTip(i18n("File this wave away. It leaves the Inbox and stays in All waves. "
                            "It does not remove it for anybody else, and it does not recall "
                            "anything they have already been sent."));
    m_done->setFocusPolicy(Qt::NoFocus);
    m_done->setCursor(Qt::PointingHandCursor);
    connect(m_done, &QPushButton::clicked, this, [this] {
        if (m_view.has_value())
            Q_EMIT doneRequested(m_view->id);
    });

    openLayout->addWidget(m_title);
    openLayout->addWidget(m_participants);
    // Align the button within a compact header. The scrolling document below
    // owns spare vertical space; a stretch here splits the header from the body.
    openLayout->addWidget(m_done, 0, Qt::AlignRight);
    m_done->show();

    // Play, pause and the scrubber, on their own line under the header. T-117.
    //
    // A transport for history is a header concern rather than a document one: it is about the
    // conversation as a whole, not about a paragraph, and putting it inside the scroll column
    // would make it scroll away with the text and drag a fixed control out of step with a
    // document that is being scrubbed.
    m_playback = new PlaybackBar(m_openPage);
    m_playback->setObjectName(QStringLiteral("conversationPlayback"));
    connect(m_playback, &PlaybackBar::positionRequested, this,
            &ConversationPane::playbackPositionRequested);
    connect(m_playback, &PlaybackBar::semanticEventRequested, this,
            &ConversationPane::semanticEventRequested);
    openLayout->addWidget(m_playback);
    m_playback->show();
    openLayout->addSpacing(8);

    // --- the body -------------------------------------------------------------
    //
    // A scrolling area, because a conversation is a long column of contributions and
    // the pane is the flexible one. `ConversationBody` itself is flat and
    // non-scrolling; scrolling is this pane's business so that the header stays put
    // while the body moves.
    auto *scroll = new QScrollArea(m_openPage);
    scroll->setObjectName(QStringLiteral("conversationBodyScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    // Wave let the reading column breathe rather than scrolling with a visible
    // trough, and a horizontal bar here would mean something is too wide.
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    // The body and the end-of-thread field share one column inside the scroll.
    // A field pinned under the scroll is a chat box: spare height has to sit
    // below the field, or the last paragraph is pushed to the bottom of the pane.
    auto *column = new QWidget(scroll);
    column->setObjectName(QStringLiteral("conversationColumn"));
    auto *columnLayout = new QVBoxLayout(column);
    columnLayout->setContentsMargins(0, 0, 0, 0);
    columnLayout->setSpacing(8);

    m_body = new ConversationBody(column);
    m_body->setObjectName(QStringLiteral("conversationBody"));
    columnLayout->addWidget(m_body, 0);

    m_composer = new ConversationComposer(nullptr, column);
    m_composer->setObjectName(QStringLiteral("conversationComposer"));
    connect(m_composer, &ConversationComposer::sendRequested,
            this, &ConversationPane::submitContribution);
    m_attachFile = new QPushButton(i18n("Attach file…"), column);
    m_attachFile->setObjectName(QStringLiteral("attachFileButton"));
    m_attachFile->setToolTip(i18n("Upload a file and add it as a separate attachment paragraph."));
    m_attachFile->setAccessibleName(i18n("Attach a file to this conversation"));
    m_attachFile->setCursor(Qt::PointingHandCursor);
    connect(m_attachFile, &QPushButton::clicked, this, &ConversationPane::chooseAttachmentFile);
    columnLayout->addWidget(m_attachFile, 0, Qt::AlignLeft);
    m_createChecklist = new QPushButton(i18n("New checklist…"), column);
    m_createChecklist->setObjectName(QStringLiteral("createChecklistButton"));
    m_createChecklist->setToolTip(i18n("Add a shared checklist to this conversation."));
    connect(m_createChecklist, &QPushButton::clicked, this, &ConversationPane::createChecklist);
    columnLayout->addWidget(m_createChecklist, 0, Qt::AlignLeft);
    columnLayout->addWidget(m_composer, 0);
    columnLayout->addStretch(1);

    scroll->setWidget(column);
    openLayout->addWidget(scroll, 1);

    connect(m_body, &ConversationBody::blockActivated, this, &ConversationPane::beginEditing);
    connect(m_body, &ConversationBody::editCommitted, this, &ConversationPane::commitEdit);
    connect(m_body, &ConversationBody::checklistItemToggled,
            this, &ConversationPane::toggleChecklistItem);
    connect(m_body, &ConversationBody::checklistEditRequested,
            this, &ConversationPane::editChecklist);
    connect(m_body, &ConversationBody::privateReplyRequested,
            this, &ConversationPane::createPrivateReply);
    connect(m_body, &ConversationBody::editCancelled, this, &ConversationPane::cancelEdit);
    connect(m_body, &ConversationBody::editingChanged, this,
            &ConversationPane::onEditingChanged);
    connect(m_body, &ConversationBody::editBlurred, this, [this](const BlockId &block) {
        if (m_editing == block)
            flushPauseEdit();
    });
    connect(m_body, &ConversationBody::replyRequested, this, &ConversationPane::beginReply);
    connect(m_body, &ConversationBody::replyCommitted, this, &ConversationPane::commitReply);
    connect(m_body, &ConversationBody::replyCancelled, this, &ConversationPane::cancelReply);
    connect(m_body, &ConversationBody::insertBelowRequested, this, &ConversationPane::beginInsertBelow);
    connect(m_body, &ConversationBody::insertCommitted, this, &ConversationPane::commitInsertBelow);
    connect(m_body, &ConversationBody::insertCancelled, this, &ConversationPane::cancelInsertBelow);
    // The body defers the signal until the click has returned, so this can be
    // direct: the re-render deletes the toggle, and that must not happen inside
    // the toggle's own clicked handler.
    connect(m_body, &ConversationBody::presentationChanged, this, &ConversationPane::renderBody);
    connect(m_body, &ConversationBody::subConversationRequested,
            this, &ConversationPane::subConversationRequested);
    connect(m_body, &ConversationBody::attachmentSaveRequested,
            this, &ConversationPane::saveAttachment);
    connect(m_body, &ConversationBody::deleteRequested, this,
            [this](const BlockId &block) { onSetDeleted(block, true); });
    connect(m_body, &ConversationBody::restoreRequested, this,
            [this](const BlockId &block) { onSetDeleted(block, false); });

    // T-108. The bar reports an intention; the pane decides whether it is allowed to act on
    // it and through which writer, because a widget holding an operation would be the second
    // place in this codebase that could assemble one.
    connect(m_participants, &ParticipantBar::addRequested, this, [this](const Actor &who) {
        addParticipant(who);
    });
    connect(m_participants, &ParticipantBar::removeRequested, this, [this](const Actor &who) {
        removeParticipant(who);
    });

    m_stack->addWidget(m_emptyPage);
    m_stack->addWidget(m_openPage);
    outer->addWidget(m_stack);
}

void ConversationPane::setConversation(std::optional<ConversationView> view)
{
    const bool changed = m_view.has_value() != view.has_value()
                         || (m_view && view && m_view->id != view->id);
    const bool newAtHead = !view || view->headActivity.value <= view->lastActivity.value;
    if (changed || !newAtHead) {
        withdrawLocalDraft();
        m_remoteDrafts.clear();
        m_pauseTimer.stop();
        m_waitingForAcceptedRevision.reset();
        m_finishOnAccepted = false;
    }
    m_view = std::move(view);

    if (!m_view) {
        showNothing();
        return;
    }

    // A re-read closes an open rename editor, and it closes it **first**.
    //
    // The order is load-bearing. `cancelRename` puts back `m_titleBeforeRename`, so calling
    // it after setting the title would overwrite the log's answer with the name the user was
    // looking at before they started typing — and a re-read caused by somebody else's rename
    // would then be silently discarded. The editor has to go before the new title lands,
    // not after it.
    //
    // It closes because the view *is* the log's answer and this is now that answer. An
    // editor left open over it would let the next thing the user typed rename the wave back,
    // which is not a conflict they chose.
    if (m_renameField)
        cancelRename();
    m_renameError.clear();

    // §4.2: a conversation that has never been renamed has an empty title. Saying
    // "Untitled" here would be a display convention the log does not share, and
    // the moment a name arrives the pane would change it under the user.
    m_title->setText(m_view->title);

    // T-117: at the head or not, derived from the view rather than remembered.
    //
    // **First, before anything reads it.** It used to sit beside the Done button, which is
    // halfway down `setConversation` — so `m_participants->setWritable(...)` above it was handed
    // the *previous* view's answer and left the face strip writable while scrubbing. A flag that
    // other decisions depend on has to be computed before the first of them, and the only way to
    // guarantee that is to put it at the top rather than to remember the order.
    //
    // `headActivity` is the conversation's high-water mark for this actor and `lastActivity` is
    // where this view is cut, so the two being equal is the definition of "the head" — a fact in
    // the value rather than a flag the pane has to keep true.
    m_atHead = !m_view.has_value()
               || m_view->headActivity.value <= m_view->lastActivity.value;
    refreshRemoteDrafts();

    const QStringList participants = m_view->participants;

    // Membership and nothing else. `ConversationSource` documents `participants` as
    // "membership, not roles: the GUI has no authorisation decisions to make", so the bar is
    // handed addresses and a capability list and nothing else.
    m_participants->setParticipants(participants, m_removableParticipants);
    // Off the head the strip is readable and not writable. A chip's menu that opens onto a Remove
    // which cannot be sent is a control offering something it will refuse.
    m_participants->setWritable(m_writer != nullptr && m_atHead);
    m_membershipError.clear();
    m_creator->clear();

    // Done follows `archived`, from the view rather than from a remembered flag: a button that
    // has to guess whether the wave is already filed is a button that guesses, and the guess
    // would be about read state — which ADR 0007 puts behind the source for the same reason it
    // puts `unread` there.
    //
    // A filed wave says so and stops being pressable, rather than disappearing. Hiding it would
    // move the header's layout around under the user, and a control that vanishes once its job
    // is done cannot answer "is this filed?" at all.
    if (m_done) {
        m_done->setText(m_view->archived ? i18n("Filed") : i18n("Done"));
        // Off the head, Done is disabled as well as the document: filing away a wave while looking
        // at a state that is not there would file away a past nobody is looking at.
        m_done->setEnabled(!m_view->archived && m_atHead);
    }

    if (m_playback) {
        m_playback->setRange(m_view->headActivity, m_view->lastActivity);
        m_playback->setAtHead(m_atHead);
    }
    m_body->setCanCreatePrivateReply(!m_view->subConversationAnchor.has_value());

    // The blocks, in the manifest's order, with nesting as indentation. Re-rendered
    // whole on every change: the list is small and a diff would be a second thing to
    // keep in step with the view.
    renderBody();

    // A conflict editor opened before the winning edit was in the view is still aimed
    // at the revision the host rejected. This re-read is the reload. It moves the
    // revision once, and only then: a later re-read must not retarget an editor the
    // user is now typing into, any more than it would a normal one.
    if (m_adoptEditingRevision && m_atHead && m_editing) {
        const std::optional<Revision> now = revisionFor(*m_editing);
        if (now.has_value() && (!m_editingRevision.has_value() || *now != *m_editingRevision)) {
            m_editingRevision = now;
            m_adoptEditingRevision = false;
            publishLocalDraft(*m_editing, m_body->editingText(), m_body->editingCursor());
        }
    }
    resumeAfterAcceptedRevision();

    // Off the head the document is read-only, before the composer is offered: a
    // `ConversationComposer` with a conversation id is an invitation to append, and an append
    // against a historical view is a lost paragraph rather than a conflict.
    m_body->setReadOnly(!m_atHead);
    // Built as one optional rather than a conditional over `std::nullopt_t`: the two have no
    // common type and the ternary would silently pick one.
    std::optional<ConversationId> appendable;
    if (m_atHead)
        appendable = m_view->id;
    // Told separately, because emptying the conversation cannot say *why*: the composer would
    // otherwise greet a reader who is looking at the past with "Open a wave to add to it."
    m_composer->setAtHead(m_atHead);
    m_composer->setConversation(appendable);
    if (m_attachFile)
        m_attachFile->setEnabled(m_writer != nullptr && m_atHead);
    if (m_createChecklist)
        m_createChecklist->setEnabled(m_writer != nullptr && m_atHead);
    m_stack->setCurrentWidget(m_openPage);

    // After the composer is told which conversation this is. `setConversation` on the
    // composer clears its error when the id changes, and this is the sentence that
    // must survive that. The body is already the new view, so the editor aims at the
    // revision now on screen.
    if (m_unseenStaleEdits.contains(m_view->id.value)) {
        const PendingEdit edit = m_unseenStaleEdits.take(m_view->id.value);
        presentStaleEdit(edit.block, edit.expected, edit.body);
    }
}

void ConversationPane::setWriter(ConversationWriter *writer)
{
    if (m_writer == writer)
        return;

    withdrawLocalDraft();
    m_pauseTimer.stop();
    m_autoSave.reset();
    m_autoSaveBatchId.clear();
    m_waitingForAcceptedRevision.reset();
    m_remoteDrafts.clear();
    m_body->setRemoteDrafts({});
    if (m_writer)
        m_writer->disconnect(this);

    m_writer = writer;
    if (m_attachFile)
        m_attachFile->setEnabled(m_writer != nullptr && m_atHead);
    if (m_createChecklist)
        m_createChecklist->setEnabled(m_writer != nullptr && m_atHead);
    m_body->setCanWrite(writer != nullptr);
    // The composer holds its own pointer, because `isWritable()` is a question it must
    // answer without reaching into the pane. Two references to one writer, not two
    // writers.
    m_composer->setWriter(writer);

    // The late half of optimistic rendering: a submission the host had not answered when
    // it was made resolves here, and its optimistic block is withdrawn either way.
    //
    // Inert at stage 1, whose transport answers synchronously, and load-bearing at stage
    // 2. It is written now because it is the second half of the same rule as the render
    // in `submitContribution` — adding it later is how a block ends up permanently on
    // screen after a refusal nobody was told about.
    if (m_writer) {
        connect(m_writer, &ConversationWriter::batchSettled, this, &ConversationPane::onBatchSettled);
        connect(m_writer, &ConversationWriter::subConversationSettled, this,
                [this](const ConversationId &parent, const ConversationId &,
                       const BlockId &, ConversationWriter::Submission verdict,
                       const QString &reason) {
                    if (!m_view || m_view->id != parent)
                        return;
                    if (verdict == ConversationWriter::Submission::Applied) {
                        m_composer->reportError(QString());
                        m_composer->reportStatus(i18n("Private reply created. Only the selected participants were invited."));
                    } else {
                        m_composer->reportError(reason);
                        m_composer->reportStatus(i18n("No private reply was created and no invitations were sent."));
                    }
                });
        connect(m_writer, &ConversationWriter::bodyEditBatchSubmitted, this,
                [this](const ConversationId &conversation, const BlockId &block,
                       const QString &batchId) {
                    if (m_autoSave && m_autoSave->conversation == conversation
                        && m_autoSave->block == block)
                        m_autoSaveBatchId = batchId;
                    auto pendingEdit = m_pendingEdits.find(conversation.value);
                    if (pendingEdit != m_pendingEdits.end() && pendingEdit->block == block)
                        pendingEdit->batchId = batchId;
                    auto pendingChecklist = m_pendingChecklistEdits.find(conversation.value);
                    if (pendingChecklist != m_pendingChecklistEdits.end()
                        && pendingChecklist->block == block)
                        pendingChecklist->batchId = batchId;
                    if (m_view && m_view->id == conversation) {
                        if (m_autoSave && m_autoSave->conversation == conversation
                            && m_autoSave->block == block)
                            m_body->setEditingStatus(i18n("Sending to the host; it is not saved to the wave yet."));
                        else if (pendingEdit != m_pendingEdits.end() && pendingEdit->block == block)
                            m_composer->reportStatus(i18n("Sending to the host; it is not saved to the wave yet."));
                    }
                });
        connect(m_writer, &ConversationWriter::batchDurablyQueued, this,
                [this](const ConversationId &conversation, const QString &batchId) {
                    if (!m_view || m_view->id != conversation)
                        return;
                    if (m_autoSave && m_autoSave->conversation == conversation
                        && m_autoSaveBatchId == batchId) {
                        m_body->setEditingStatus(i18n("Saved on this device. Waiting to retry with the host; "
                                                      "it is not in the shared wave yet."));
                        return;
                    }
                    const auto contributions = m_pending.value(conversation.value);
                    const auto replies = m_pendingReplies.value(conversation.value);
                    const bool isContribution = std::any_of(
                        contributions.cbegin(), contributions.cend(),
                        [&batchId](const PendingContribution &item) { return item.batchId == batchId; });
                    const bool isReply = std::any_of(
                        replies.cbegin(), replies.cend(),
                        [&batchId](const PendingReply &item) { return item.batchId == batchId; });
                    const auto edit = m_pendingEdits.constFind(conversation.value);
                    if (isContribution || isReply || (edit != m_pendingEdits.cend() && edit->batchId == batchId))
                        m_composer->reportStatus(i18n("Saved on this device. Waiting to retry with the host; "
                                                      "it is not in the shared wave yet."));
                });
        connect(m_writer, &ConversationWriter::optimisticBatchStarted, this,
                [this](const ConversationId &conversation, const QString &batchId, bool isReply) {
                    if (!isReply && m_pendingChecklistCreation
                        && m_pendingChecklistCreationBatchId.isEmpty())
                        m_pendingChecklistCreationBatchId = batchId;
                    if (isReply) {
                        auto &items = m_pendingReplies[conversation.value];
                        const auto pending = std::find_if(items.rbegin(), items.rend(),
                                                          [](const PendingReply &item) { return item.batchId.isEmpty(); });
                        if (pending != items.rend())
                            pending->batchId = batchId;
                    } else {
                        auto &items = pendingFor(conversation);
                        const auto pending = std::find_if(items.rbegin(), items.rend(),
                                                          [](const PendingContribution &item) { return item.batchId.isEmpty(); });
                        if (pending != items.rend())
                            pending->batchId = batchId;
                    }
                    if (m_view && m_view->id == conversation)
                        m_composer->reportStatus(i18n("Sending to the host; it is not saved to the wave yet."));
                });
        connect(m_writer, &ConversationWriter::recoveryBatchStored, this,
                [this](const OperationBatch &batch) {
                    if (batch.operations.isEmpty())
                        return;
                    const auto *insert = std::get_if<InsertBlock>(&batch.operations.first());
                    if (!insert)
                        return; // Body-edit recovery has no optimistic block overlay.
                    if (insert->anchorBlock) {
                        m_pendingReplies[batch.conversation.value].append(
                            PendingReply{*insert->anchorBlock, insert->body, batch.batchId});
                    } else {
                        PendingContribution pending;
                        pending.body = insert->body;
                        if (insert->positionIntent && insert->positionIntent->namesNeighbour())
                            pending.after = insert->positionIntent->neighbour();
                        pending.batchId = batch.batchId;
                        pendingFor(batch.conversation).append(pending);
                    }
                    if (m_view && m_view->id == batch.conversation)
                        renderBody();
                });
        connect(m_writer, &ConversationWriter::draftPreviewed, this,
                &ConversationPane::onRemoteDraft);
        connect(m_writer, &ConversationWriter::draftWithdrawn, this,
                &ConversationPane::onRemoteWithdraw);
        connect(m_writer, &ConversationWriter::draftConnectionLost, this, [this] {
            m_remoteDrafts.clear();
            m_body->setRemoteDrafts({});
            m_publishedDraft.reset();
        });
        connect(m_writer, &ConversationWriter::bodyEditResolved, this,
                &ConversationPane::onAutoEditResolved);
    }
}

void ConversationPane::setAttachmentTransfer(AttachmentTransfer *transfer)
{
    m_attachmentTransfer = transfer;
    if (m_attachFile) {
        m_attachFile->setToolTip(m_attachmentTransfer
            ? i18n("Upload a file and add it as a separate attachment paragraph.")
            : i18n("File transfer is not configured for this client."));
    }
}

void ConversationPane::onBatchSettled(const ConversationId &conversation, const QString &batchId,
                                      ConversationWriter::Submission verdict, const QString &reason)
{
    const QString key = conversation.value;
    if (m_pendingChecklistCreation && m_pendingChecklistCreationBatchId == batchId) {
        const ChecklistData attempted = *m_pendingChecklistCreation;
        m_pendingChecklistCreation.reset();
        m_pendingChecklistCreationBatchId.clear();
        if (verdict == ConversationWriter::Submission::Applied)
            m_recoverableChecklistCreations.remove(key);
        else
            m_recoverableChecklistCreations.insert(key, attempted);
        if (m_view && m_view->id == conversation) {
            if (verdict == ConversationWriter::Submission::Applied) {
                m_composer->reportStatus(i18n("Checklist added to the wave."));
            } else {
                m_composer->reportError(reason);
                m_composer->reportStatus(i18n("Checklist not saved. Choose New checklist to reopen your draft."));
            }
        }
        return;
    }
    auto checklistEdit = m_pendingChecklistEdits.find(key);
    if (checklistEdit != m_pendingChecklistEdits.end()
        && checklistEdit->batchId == batchId) {
        const PendingChecklistEdit attempted = checklistEdit.value();
        m_pendingChecklistEdits.erase(checklistEdit);
        if (verdict == ConversationWriter::Submission::Applied)
            m_recoverableChecklistEdits.remove(key);
        else
            m_recoverableChecklistEdits.insert(key, attempted.data);
        if (m_view && m_view->id == conversation) {
            if (verdict == ConversationWriter::Submission::Applied) {
                m_composer->reportStatus(i18n("Checklist changes saved to the wave."));
            } else {
                m_composer->reportError(reason);
                m_composer->reportStatus(i18n("Checklist not saved. Choose Edit checklist to reopen your draft."));
            }
        }
        return;
    }
    auto contributions = m_pending.find(key);
    if (contributions != m_pending.end()) {
        auto item = std::find_if(contributions->begin(), contributions->end(),
                                 [&batchId](const PendingContribution &pending) {
                                     return pending.batchId == batchId;
                                 });
        if (item != contributions->end()) {
            const PendingContribution settled = *item;
            contributions->erase(item);
            if (contributions->isEmpty())
                m_pending.erase(contributions);
            if (m_view && m_view->id == conversation) {
                renderBody();
                if (verdict != ConversationWriter::Submission::Applied) {
                    if (settled.attachmentContribution) {
                        m_composer->reportError(reason);
                        m_composer->reportStatus(i18n("The attachment was uploaded but not added to the wave. "
                                                      "The unreferenced upload will expire."));
                    } else {
                        m_composer->restoreText(settled.body);
                        m_composer->reportError(reason);
                        m_composer->reportStatus(i18n("Not accepted. Your paragraph is back in the composer; edit or send it again."));
                    }
                } else {
                    m_composer->reportStatus(settled.attachmentContribution
                        ? i18n("Attachment added to the wave.") : i18n("Added to the wave."));
                }
            }
            return;
        }
    }

    auto replies = m_pendingReplies.find(key);
    if (replies != m_pendingReplies.end()) {
        auto item = std::find_if(replies->begin(), replies->end(), [&batchId](const PendingReply &pending) {
            return pending.batchId == batchId;
        });
        if (item != replies->end()) {
            const PendingReply settled = *item;
            replies->erase(item);
            if (replies->isEmpty())
                m_pendingReplies.erase(replies);
            if (m_view && m_view->id == conversation) {
                renderBody();
                if (verdict != ConversationWriter::Submission::Applied) {
                    if (m_body->startReplying(settled.anchor)) {
                        m_body->setReplyText(settled.body);
                        m_replyingTo = settled.anchor;
                    }
                    m_composer->reportError(reason);
                    m_composer->reportStatus(i18n("Not accepted. Your reply is back in its thread editor."));
                } else {
                    m_composer->reportStatus(i18n("Reply added to the wave."));
                }
            }
            return;
        }
    }

    // Edits, checklist toggles and membership writes still have their dedicated
    // single-operation UI state; preserve their existing settlement behavior.
    if (!m_pending.contains(key) && !m_pendingReplies.contains(key))
        onSubmissionResolved(conversation, reason);
}

void ConversationPane::onEditingChanged(const BlockId &block, const QString &body, int cursor)
{
    publishLocalDraft(block, body, cursor);
    if (m_editing != block || body == m_lastObservedEditorText)
        return;
    m_lastObservedEditorText = body;
    if (body != m_lastAcceptedEditorText)
        m_body->setEditingStatus(i18n("Not saved yet. It saves after a short pause; Enter saves now. "
                                      "Shift+Enter adds a line. Escape discards unsent text."));
    else
        m_body->setEditingStatus(i18n("Saved to the wave. Enter saves and exits; Shift+Enter adds a line."));
    m_pauseTimer.start(750);
}

void ConversationPane::flushPauseEdit()
{
    if (!m_editing || !m_view || !m_atHead || !m_writer || !m_editingRevision
        || m_autoSave || m_waitingForAcceptedRevision || m_adoptEditingRevision)
        return;
    const QString body = m_body->editingText();
    if (body == m_lastAcceptedEditorText) {
        if (m_finishOnAccepted)
            closeEditAfterSave();
        return;
    }
    if (m_writer->isBusy()) {
        m_pauseTimer.start(200);
        return;
    }

    m_autoSave = AutoSave{m_view->id, *m_editing, *m_editingRevision, body};
    m_autoSaveBatchId.clear();
    m_body->setEditingStatus(i18n("Sending to the host; it is not saved to the wave yet."));
    withdrawLocalDraft();
    m_writer->replaceBody(m_view->id, *m_editing, *m_editingRevision, body);
    // A missing transport or actor can reject before it emits an outcome.
    if (m_autoSave && m_writer->submission() != ConversationWriter::Submission::InFlight)
        onAutoEditResolved(m_autoSave->conversation, m_autoSave->block,
                           m_writer->submission(), m_writer->lastWasAStaleRevision());
}

void ConversationPane::onAutoEditResolved(const ConversationId &conversation, const BlockId &block,
                                          ConversationWriter::Submission verdict, bool staleRevision)
{
    if (!m_autoSave || m_autoSave->conversation != conversation || m_autoSave->block != block)
        return;
    const AutoSave sent = *m_autoSave;
    m_autoSave.reset();
    if (!m_view || m_view->id != conversation || m_editing != block)
        return;

    if (verdict == ConversationWriter::Submission::Applied) {
        m_lastAcceptedEditorText = sent.body;
        m_waitingForAcceptedRevision = sent.expected;
        m_autoSaveBatchId.clear();
        m_body->setEditingStatus(i18n("Saved to the wave."));
        m_composer->reportError(QString());
        resumeAfterAcceptedRevision();
        return;
    }

    m_pauseTimer.stop();
    m_finishOnAccepted = false;
    if (staleRevision) {
        const QString latest = m_body->editingText();
        presentStaleEdit(block, sent.expected, latest);
        m_lastObservedEditorText = latest;
        return;
    }
    if (verdict == ConversationWriter::Submission::Failed && !m_autoSaveBatchId.isEmpty())
        m_body->setEditingStatus(i18n("Saved on this device. Waiting to retry with the host; "
                                      "it is not in shared history yet."));
    else
        m_body->setEditingStatus(i18n("Not saved. Your text remains here; check the error below."));
    m_composer->reportError(i18n("This edit has not been saved. Your text remains in the editor."));
}

void ConversationPane::resumeAfterAcceptedRevision()
{
    if (!m_waitingForAcceptedRevision || !m_editing)
        return;
    const auto current = revisionFor(*m_editing);
    if (!current || current->value <= m_waitingForAcceptedRevision->value)
        return;
    m_editingRevision = current;
    m_waitingForAcceptedRevision.reset();
    if (m_body->editingText() != m_lastAcceptedEditorText)
        QMetaObject::invokeMethod(this, [this] { flushPauseEdit(); }, Qt::QueuedConnection);
    else if (m_finishOnAccepted)
        closeEditAfterSave();
}

void ConversationPane::closeEditAfterSave()
{
    withdrawLocalDraft();
    m_pauseTimer.stop();
    m_body->cancelEditing();
    m_editing.reset();
    m_editingRevision.reset();
    m_finishOnAccepted = false;
    m_autoSaveBatchId.clear();
    m_lastAcceptedEditorText.clear();
    m_lastObservedEditorText.clear();
}

void ConversationPane::publishLocalDraft(const BlockId &block, const QString &body, int cursor)
{
    if (!m_writer || !m_view || !m_atHead || m_editing != block || !m_editingRevision)
        return;
    if (body.size() > DraftPreviewMaxChars) {
        // The transport cannot carry this state. Remove the last short preview
        // now, or other readers would keep seeing text the editor has replaced.
        withdrawLocalDraft();
        return;
    }
    DraftPreview draft{m_view->id, block, *m_editingRevision, body,
                       qBound(0, cursor, static_cast<int>(body.size()))};
    if (m_publishedDraft && m_publishedDraft->conversation == draft.conversation
        && m_publishedDraft->block == draft.block && m_publishedDraft->baseRevision == draft.baseRevision
        && m_publishedDraft->text == draft.text && m_publishedDraft->cursor == draft.cursor)
        return;
    if (m_publishedDraft && (m_publishedDraft->conversation != draft.conversation
                             || m_publishedDraft->block != draft.block))
        withdrawLocalDraft();
    m_writer->publishDraft(draft);
    m_publishedDraft = std::move(draft);
}

void ConversationPane::withdrawLocalDraft()
{
    if (!m_publishedDraft)
        return;
    if (m_writer)
        m_writer->withdrawDraft(m_publishedDraft->conversation, m_publishedDraft->block);
    m_publishedDraft.reset();
}

void ConversationPane::onRemoteDraft(const Actor &author, const DraftPreview &draft)
{
    if (!m_view || !m_atHead || draft.conversation != m_view->id)
        return;
    auto &entries = m_remoteDrafts[draft.block.value];
    const auto found = std::find_if(entries.begin(), entries.end(),
                                    [&author](const RemoteDraft &entry) { return entry.author == author; });
    if (found == entries.end())
        entries.append(RemoteDraft{author, draft});
    else
        found->preview = draft;
    refreshRemoteDrafts();
}

void ConversationPane::onRemoteWithdraw(const Actor &author, const ConversationId &conversation,
                                         const BlockId &block)
{
    if (!m_view || conversation != m_view->id)
        return;
    auto it = m_remoteDrafts.find(block.value);
    if (it == m_remoteDrafts.end())
        return;
    it->removeIf([&author](const RemoteDraft &entry) { return entry.author == author; });
    if (it->isEmpty())
        m_remoteDrafts.erase(it);
    refreshRemoteDrafts();
}

void ConversationPane::refreshRemoteDrafts()
{
    QHash<QString, QList<RemoteDraftDisplay>> display;
    if (m_view && m_atHead) {
        for (auto it = m_remoteDrafts.begin(); it != m_remoteDrafts.end();) {
            const BlockSummary *block = nullptr;
            for (const ThreadSummary &thread : m_view->threads) {
                for (const BlockSummary &candidate : thread.blocks) {
                    if (candidate.id.value == it.key()) {
                        block = &candidate;
                        break;
                    }
                }
                if (block)
                    break;
            }
            if (!block || block->deleted) {
                it = m_remoteDrafts.erase(it);
                continue;
            }
            it->removeIf([block](const RemoteDraft &entry) {
                return entry.preview.baseRevision != block->revision;
            });
            if (it->isEmpty()) {
                it = m_remoteDrafts.erase(it);
                continue;
            }
            QList<RemoteDraftDisplay> previews;
            for (const RemoteDraft &entry : std::as_const(*it))
                previews.append(RemoteDraftDisplay{entry.author.address, entry.preview.text,
                                                   entry.preview.cursor});
            display.insert(it.key(), previews);
            ++it;
        }
    }
    m_body->setRemoteDrafts(display);
}

void ConversationPane::onSubmissionResolved(const ConversationId &conversation, const QString &reason)
{
    const auto pendingChecklist = m_pendingChecklistToggles.find(conversation.value);
    if (pendingChecklist != m_pendingChecklistToggles.end()) {
        const PendingChecklistToggle toggle = pendingChecklist.value();
        m_pendingChecklistToggles.erase(pendingChecklist);
        if (!reason.isEmpty() && m_view.has_value() && m_view->id == conversation) {
            m_body->setChecklistItemChecked(toggle.block, toggle.itemId, toggle.previous);
            m_composer->reportError(reason);
        }
        if (m_view.has_value() && m_view->id == conversation)
            m_body->setChecklistItemsEnabled(true);
    }
    // Only for the conversation on screen. An answer about a wave the user has since
    // closed must not clear a pending block belonging to the one they are looking at —
    // which is the same class of bug as a selection following a row.
    if (!m_view.has_value() || m_view->id != conversation) {
        // Not this screen. A stale edit is kept until its conversation is opened;
        // any other settlement of that edit is over, and there is no one to tell
        // without writing on the wave they are looking at.
        if (m_pendingEdits.contains(conversation.value)) {
            if (m_writer && m_writer->lastWasAStaleRevision())
                m_unseenStaleEdits.insert(conversation.value, m_pendingEdits.take(conversation.value));
            else
                m_pendingEdits.remove(conversation.value);
        }
        return;
    }

    // Contributions and replies are both optimistic, and a late answer withdraws both.
    // Checking only `m_pending` left a reply on screen after the host had accepted it:
    // the sender then saw the paragraph twice, once from the cache and once from the
    // copy this function declined to drop. Found by the stage-2 gate.
    const QString key = conversation.value;
    const bool hadContribution = m_pending.contains(key) && !m_pending.value(key).isEmpty();
    const QList<PendingContribution> contributions = m_pending.value(key);
    const QList<PendingReply> replies = m_pendingReplies.value(key);
    const bool hadEdit = m_pendingEdits.contains(key);

    // `StaleRevision` is an edit's answer (§4.6). It is not the answer to a paragraph
    // still waiting, and withdrawing that paragraph here would drop a block the host
    // has not spoken about. The flag is set in the writer before this signal.
    if (hadEdit && m_writer && m_writer->lastWasAStaleRevision()) {
        const PendingEdit edit = m_pendingEdits.take(key);
        presentStaleEdit(edit.block, edit.expected, edit.body);
        return;
    }

    if (!hadContribution && replies.isEmpty()) {
        if (!hadEdit)
            return;

        // The edit was the only thing in flight, so this answer is its answer.
        // A final rejection restores the exact submitted draft in the same editor;
        // an accepted result is the only state allowed to say it was saved.
        const PendingEdit edit = m_pendingEdits.take(key);
        if (reason.isEmpty()) {
            m_composer->reportError(QString());
            m_composer->reportStatus(i18n("Saved to the wave."));
        } else if (m_writer && m_writer->lastWasAStaleRevision()) {
            presentStaleEdit(edit.block, edit.expected, edit.body);
        } else {
            presentRefusedEdit(edit.block, edit.body, reason);
        }
        return;
    }

    if (hadContribution)
        m_pending.remove(key);
    m_pendingReplies.remove(key);
    renderBody();

    if (reason.isEmpty()) {
        m_composer->reportError(QString());
        m_composer->reportStatus(i18n("Saved to the wave."));
        return;
    }

    // A refused reply goes back under the block it answered. `commitReply` does this
    // when the host answers during the call; a socket answers later, and this is the
    // only place that answer arrives. One reply is the case the editor can show.
    if (replies.size() == 1 && m_body->startReplying(replies.first().anchor)) {
        m_body->setReplyText(replies.first().body);
        m_replyingTo = replies.first().anchor;
    }

    // A root contribution has no anchor-specific editor to reopen. Put its authored
    // text back in the composer after withdrawing the optimistic copy; the user must
    // choose whether to edit, retry or discard it. The durable local recovery surface
    // is a separate concern: ADR 0017 keeps queue records below the shell boundary.
    if (contributions.size() == 1 && !contributions.first().attachmentContribution)
        m_composer->restoreText(contributions.first().body);

    m_composer->reportError(reason);
}

void ConversationPane::presentStaleEdit(const BlockId &block, Revision expected, const QString &body)
{
    // `beginEditing` reads the revision the view holds *now*. If the winning edit has
    // already folded, that is the revision a retry must send. If it has not, the view
    // still names `expected`, and `m_adoptEditingRevision` takes the newer one from
    // the next re-read — once, and only for this editor.
    beginEditing(block);
    const bool opened = m_editing.has_value() && *m_editing == block;
    if (opened) {
        m_body->setEditingText(body);
        publishLocalDraft(block, body, m_body->editingCursor());
    }
    m_adoptEditingRevision = opened && m_editingRevision.has_value() && *m_editingRevision == expected;

    // The block underneath is still the host's text. Saying the user's words are
    // "in the conversation below" was the stage-1 sentence, and it was false: the
    // edit was rejected. The words are in the editor, when the editor could open.
    m_composer->reportError(opened
                                ? i18n("Someone else changed this block first. Nothing was overwritten. "
                                       "Your text is back in the editor.")
                                : i18n("Someone else changed this block first. Nothing was overwritten."));
    m_composer->reportStatus(opened
        ? i18n("Not saved. Your rejected text remains in the editor; Enter retries after the current text is reviewed.")
        : i18n("Not saved. The rejected text could not be reopened in this view."));
}

void ConversationPane::presentRefusedEdit(const BlockId &block, const QString &body,
                                          const QString &reason)
{
    beginEditing(block);
    const bool opened = m_editing.has_value() && *m_editing == block;
    if (opened) {
        m_body->setEditingText(body);
        publishLocalDraft(block, body, m_body->editingCursor());
    }
    m_composer->reportError(opened
        ? i18n("%1 Your draft is back in the editor; no change was saved.", reason)
        : reason);
    m_composer->reportStatus(opened
        ? i18n("Not saved. Your rejected text remains in the editor; Enter retries after the current text is reviewed.")
        : i18n("Not saved. The rejected text could not be reopened in this view."));
}

std::optional<Revision> ConversationPane::revisionFor(const BlockId &block) const
{
    if (!m_view.has_value())
        return std::nullopt;

    // Searched in the view, not cached. A cached revision is the number the user was
    // shown, and it must be that number and no other: §4.6's whole conflict detection is
    // a client asserting what it believed, and a revision kept across a re-read would be
    // asserting something stale while looking precise.
    for (const ThreadSummary &thread : m_view->threads) {
        for (const BlockSummary &row : thread.blocks) {
            if (row.id == block)
                return row.revision;
        }
    }
    return std::nullopt;
}

void ConversationPane::beginEditing(const BlockId &block)
{
    // A fresh editor is aimed at the revision taken below, not at a conflict's
    // one-shot reload. `presentStaleEdit` sets the flag again after this returns.
    m_adoptEditingRevision = false;

    if (!m_atHead)
        return;

    // One editor. A reply or an insert left open beside a block editor is how a new
    // paragraph overwrites the sentence it was written against. The pane's record has
    // to follow the body, or the next re-render puts the abandoned draft back.
    m_body->cancelReplying();
    m_replyingTo.reset();
    m_body->cancelInserting();
    m_insertingBelow.reset();

    if (!m_writer) {
        m_composer->reportError(i18n("This client is read-only."));
        return;
    }

    // The revision is taken *before* the editor opens, because the editor is where the
    // user stops looking at the view. Taking it afterwards would record whatever the view
    // says now, which is a different and weaker claim.
    const std::optional<Revision> revision = revisionFor(block);
    if (!revision.has_value()) {
        m_composer->reportError(i18n("That block is no longer here, so it cannot be edited."));
        return;
    }

    withdrawLocalDraft();
    m_editing.reset();
    m_editingRevision.reset();
    if (!m_body->startEditing(block)) {
        m_composer->reportError(i18n("A deleted block cannot be edited (§4.8), though its replies still resolve."));
        return;
    }

    m_editing = block;
    m_editingRevision = revision;
    m_pauseTimer.stop();
    m_waitingForAcceptedRevision.reset();
    m_finishOnAccepted = false;
    m_autoSaveBatchId.clear();
    m_lastAcceptedEditorText = m_body->editingText();
    m_lastObservedEditorText = m_lastAcceptedEditorText;
    m_body->setEditingStatus(i18n("Saved to the wave. Edit the text; changes save after a pause. "
                                  "Enter saves; Shift+Enter adds a line; Escape discards unsent text."));
    publishLocalDraft(block, m_body->editingText(), m_body->editingCursor());
    m_composer->reportError(QString());
    m_composer->reportStatus(i18n("Enter adds a paragraph; Shift+Enter adds a line."));
}

void ConversationPane::cancelEdit(const BlockId &)
{
    withdrawLocalDraft();
    m_pauseTimer.stop();
    if (m_autoSave)
        m_composer->reportError(i18n("An edit already sent to the host may still be saved."));
    else if (m_waitingForAcceptedRevision)
        m_composer->reportStatus(i18n("The last edit is saved. Escape discarded only newer unsent text."));
    else if (m_body->editingText() != m_lastAcceptedEditorText)
        m_composer->reportStatus(i18n("Unsent text discarded. The last saved edit remains in the wave."));
    m_waitingForAcceptedRevision.reset();
    m_finishOnAccepted = false;
    m_lastAcceptedEditorText.clear();
    m_lastObservedEditorText.clear();
    m_autoSaveBatchId.clear();
    m_editing.reset();
    m_editingRevision.reset();
    m_adoptEditingRevision = false;
}

void ConversationPane::commitEdit(const BlockId &block, const QString &body)
{
    if (!m_atHead)
        return;

    if (m_editing == block && (m_autoSave || m_waitingForAcceptedRevision)) {
        // Enter while a pause edit is in flight asks to finish after that
        // answer. Keep the editor and its text until the host's revision is
        // known; sending now would submit against the old revision.
        m_finishOnAccepted = true;
        m_pauseTimer.stop();
        resumeAfterAcceptedRevision();
        return;
    }
    if (m_editing == block && body == m_lastAcceptedEditorText) {
        closeEditAfterSave();
        return;
    }

    withdrawLocalDraft();
    m_pauseTimer.stop();
    m_body->cancelEditing();
    m_lastAcceptedEditorText.clear();
    m_lastObservedEditorText.clear();

    const std::optional<Revision> revision = m_editingRevision;
    const std::optional<ConversationId> conversation = m_view.has_value()
                                                           ? std::optional<ConversationId>(m_view->id)
                                                           : std::nullopt;
    m_editing.reset();
    m_editingRevision.reset();
    m_adoptEditingRevision = false;

    if (!m_writer || !conversation.has_value() || !revision.has_value()) {
        m_composer->reportError(i18n("That edit could not be sent, so it was not applied."));
        return;
    }

    // Remembered before the submit. A synchronous host answers inside `replaceBody`,
    // and the signal handler is what presents the conflict in that case when the
    // writer emits one. The first synchronous rejection does not emit — `submission()`
    // is how that one is reported — so the record has to be here for both shapes.
    // It is not rendered. The paragraph stays what the host holds.
    m_pendingEdits.insert(conversation->value, PendingEdit{block, *revision, body, {}});
    m_composer->reportStatus(i18n("Sending to the host; it is not saved to the wave yet."));

    const bool accepted = m_writer->replaceBody(*conversation, block, *revision, body);

    // `submitted` / `submissionFailed` may already have consumed the record.
    if (!m_pendingEdits.contains(conversation->value))
        return;

    if (m_writer->submission() == ConversationWriter::Submission::InFlight)
        return;

    const PendingEdit edit = m_pendingEdits.take(conversation->value);
    if (m_writer->lastWasAStaleRevision()) {
        presentStaleEdit(edit.block, edit.expected, edit.body);
        return;
    }
    if (!accepted || m_writer->submission() != ConversationWriter::Submission::Applied) {
        presentRefusedEdit(edit.block, edit.body, m_writer->lastError());
        return;
    }

    m_composer->reportError(QString());
    m_composer->reportStatus(i18n("Saved to the wave."));
    // The source's change signal re-renders. Waiting for it rather than rendering here
    // means the block on screen is the one the host holds, not the one the client hoped
    // for — and it is the same rule as everywhere else in this pane.
}

void ConversationPane::toggleChecklistItem(const BlockId &block, const QString &itemId,
                                            bool checked)
{
    if (!m_atHead || !m_writer || !m_view)
        return;
    const BlockSummary *summary = nullptr;
    for (const ThreadSummary &thread : m_view->threads) {
        const auto found = std::find_if(thread.blocks.cbegin(), thread.blocks.cend(),
            [&block](const BlockSummary &candidate) { return candidate.id == block; });
        if (found != thread.blocks.cend()) {
            summary = &*found;
            break;
        }
    }
    if (!summary || !summary->checklist || summary->canonicalBody.isEmpty())
        return;
    const auto previousItem = std::find_if(summary->checklist->items.cbegin(),
        summary->checklist->items.cend(), [&itemId](const ChecklistItem &item) {
            return item.id == itemId;
        });
    if (previousItem == summary->checklist->items.cend())
        return;
    const bool previousChecked = previousItem->checked;

    const ConversationId conversation = m_view->id;
    m_pendingChecklistToggles.insert(conversation.value,
        PendingChecklistToggle{block, itemId, previousItem->checked});
    m_body->setChecklistItemsEnabled(false);
    QString error;
    auto parsed = BlockBody::fromCanonicalBody(BodyFormat::waveBlocksJson(),
                                                summary->canonicalBody, &error);
    if (!parsed || parsed->hasUnsupportedNodes()) {
        m_pendingChecklistToggles.remove(conversation.value);
        m_body->setChecklistItemChecked(block, itemId, previousChecked);
        m_body->setChecklistItemsEnabled(true);
        m_composer->reportError(i18n("This checklist could not be updated."));
        return;
    }
    QList<TypedNode> nodes = parsed->nodes();
    bool foundItem = false;
    for (TypedNode &node : nodes) {
        if (node.kind != TypedNodeKind::Checklist || !node.checklist)
            continue;
        for (ChecklistItem &item : node.checklist->items) {
            if (item.id == itemId) {
                item.checked = checked;
                foundItem = true;
            }
        }
    }
    if (!foundItem) {
        m_pendingChecklistToggles.remove(conversation.value);
        m_body->setChecklistItemChecked(block, itemId, previousChecked);
        m_body->setChecklistItemsEnabled(true);
        return;
    }
    const QString canonical = BlockBody::fromNodes(BodyFormat::waveBlocksJson(),
                                                    std::move(nodes)).canonicalBody();
    m_writer->replaceTypedBody(conversation, block, summary->revision, canonical,
                               BodyFormat::waveBlocksJson());
    if (m_writer->submission() == ConversationWriter::Submission::Refused) {
        m_pendingChecklistToggles.remove(conversation.value);
        m_body->setChecklistItemChecked(block, itemId, previousChecked);
        m_body->setChecklistItemsEnabled(true);
        m_composer->reportError(m_writer->lastError());
    } else {
        m_composer->reportError(QString());
    }
}

void ConversationPane::createChecklist()
{
    if (!m_atHead || !m_writer || !m_view) {
        m_composer->reportError(i18n("Open a writable conversation before adding a checklist."));
        return;
    }
    if (m_pendingChecklistCreation || m_writer->isBusy()) {
        m_composer->reportError(i18n("Another change is still being checked by the host."));
        return;
    }
    ChecklistEditorDialog dialog(m_recoverableChecklistCreations.value(m_view->id.value), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    submitChecklist(std::nullopt, dialog.checklist());
}

void ConversationPane::editChecklist(const BlockId &block)
{
    if (!m_atHead || !m_writer || !m_view) {
        m_composer->reportError(i18n("Open a writable conversation before editing this checklist."));
        return;
    }
    const BlockSummary *summary = nullptr;
    for (const ThreadSummary &thread : m_view->threads) {
        const auto found = std::find_if(thread.blocks.cbegin(), thread.blocks.cend(),
            [&block](const BlockSummary &candidate) { return candidate.id == block; });
        if (found != thread.blocks.cend()) {
            summary = &*found;
            break;
        }
    }
    if (!summary || !summary->checklist) {
        m_composer->reportError(i18n("This checklist is no longer available."));
        return;
    }
    if (m_pendingChecklistEdits.contains(m_view->id.value) || m_writer->isBusy()) {
        m_composer->reportError(i18n("Another change is still being checked by the host."));
        return;
    }
    const ChecklistData initial = m_recoverableChecklistEdits.value(m_view->id.value,
                                                                    *summary->checklist);
    ChecklistEditorDialog dialog(initial, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    submitChecklist(block, dialog.checklist());
}

void ConversationPane::submitChecklist(const std::optional<BlockId> &block,
                                       const ChecklistData &data)
{
    if (!m_atHead || !m_writer || !m_view)
        return;
    QList<TypedNode> nodes;
    const BlockSummary *summary = nullptr;
    if (block) {
        for (const ThreadSummary &thread : m_view->threads) {
            const auto found = std::find_if(thread.blocks.cbegin(), thread.blocks.cend(),
                [&block](const BlockSummary &candidate) { return candidate.id == *block; });
            if (found != thread.blocks.cend()) {
                summary = &*found;
                break;
            }
        }
        if (!summary || summary->canonicalBody.isEmpty()) {
            m_recoverableChecklistEdits.insert(m_view->id.value, data);
            m_composer->reportError(i18n("This checklist changed before your edit could be saved."));
            m_composer->reportStatus(i18n("Your checklist draft is available from Edit checklist."));
            return;
        }
        QString parseError;
        auto parsed = BlockBody::fromCanonicalBody(BodyFormat::waveBlocksJson(),
                                                    summary->canonicalBody, &parseError);
        if (!parsed || parsed->hasUnsupportedNodes()) {
            m_recoverableChecklistEdits.insert(m_view->id.value, data);
            m_composer->reportError(i18n("This checklist body could not be safely edited."));
            return;
        }
        nodes = parsed->nodes();
        auto checklist = std::find_if(nodes.begin(), nodes.end(), [](const TypedNode &node) {
            return node.kind == TypedNodeKind::Checklist && node.checklist.has_value();
        });
        if (checklist == nodes.end()) {
            m_composer->reportError(i18n("This checklist is no longer available."));
            return;
        }
        checklist->checklist = data;
    } else {
        TypedNode node;
        node.kind = TypedNodeKind::Checklist;
        node.checklist = data;
        nodes.append(node);
    }
    const QString canonical = BlockBody::fromNodes(BodyFormat::waveBlocksJson(),
                                                    std::move(nodes)).canonicalBody();
    QString validationError;
    if (!BlockBody::fromCanonicalBody(BodyFormat::waveBlocksJson(), canonical,
                                      &validationError)) {
        if (block)
            m_recoverableChecklistEdits.insert(m_view->id.value, data);
        else
            m_recoverableChecklistCreations.insert(m_view->id.value, data);
        m_composer->reportError(i18n("Checklist not saved: %1", validationError));
        m_composer->reportStatus(i18n("Your checklist draft is still available to edit."));
        return;
    }

    const ConversationId conversation = m_view->id;
    if (!block) {
        if (m_pendingChecklistCreation || m_writer->isBusy()) {
            m_recoverableChecklistCreations.insert(conversation.value, data);
            m_composer->reportError(i18n("Another change is still being checked by the host."));
            m_composer->reportStatus(i18n("Your checklist draft is available from New checklist."));
            return;
        }
        m_pendingChecklistCreation = data;
        m_pendingChecklistCreationBatchId.clear();
        const auto created = m_writer->appendTypedToRoot(conversation, canonical,
                                                         BodyFormat::waveBlocksJson());
        if (!created || m_writer->submission() == ConversationWriter::Submission::Refused) {
            m_pendingChecklistCreation.reset();
            m_pendingChecklistCreationBatchId.clear();
            m_recoverableChecklistCreations.insert(conversation.value, data);
            m_composer->reportError(m_writer->lastError());
            m_composer->reportStatus(i18n("Checklist not saved. Choose New checklist to reopen your draft."));
        } else {
            m_composer->reportStatus(i18n("Checklist sent to the host."));
        }
        return;
    }

    if (m_writer->isBusy() || m_pendingChecklistEdits.contains(conversation.value)) {
        m_recoverableChecklistEdits.insert(conversation.value, data);
        m_composer->reportError(i18n("Another change is still being checked by the host."));
        m_composer->reportStatus(i18n("Your checklist draft is available from Edit checklist."));
        return;
    }
    m_pendingChecklistEdits.insert(conversation.value, PendingChecklistEdit{*block, data, {}});
    const bool submitted = m_writer->replaceTypedBody(conversation, *block, summary->revision,
                                                       canonical, BodyFormat::waveBlocksJson());
    if (!submitted || m_writer->submission() == ConversationWriter::Submission::Refused) {
        m_pendingChecklistEdits.remove(conversation.value);
        m_recoverableChecklistEdits.insert(conversation.value, data);
        m_composer->reportError(m_writer->lastError());
        m_composer->reportStatus(i18n("Checklist not saved. Choose Edit checklist to reopen your draft."));
    }
}

void ConversationPane::createPrivateReply(const BlockId &block)
{
    if (!m_atHead || !m_writer || !m_view || m_localActor.isNull()) {
        m_composer->reportError(i18n("Open a writable parent conversation before creating a private reply."));
        return;
    }
    if (m_view->subConversationAnchor) {
        m_composer->reportError(i18n("Private replies cannot be nested."));
        return;
    }
    const BlockSummary *anchor = nullptr;
    for (const ThreadSummary &thread : m_view->threads) {
        const auto found = std::find_if(thread.blocks.cbegin(), thread.blocks.cend(),
            [&block](const BlockSummary &candidate) { return candidate.id == block; });
        if (found != thread.blocks.cend()) {
            anchor = &*found;
            break;
        }
    }
    if (!anchor || anchor->deleted) {
        m_composer->reportError(i18n("Choose a live root paragraph for the private reply."));
        return;
    }

    PrivateReplyDialog dialog(m_localActor, m_view->participants, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const ConversationId parent = m_view->id;
    const Host home{parent.hostSuffix()};
    const auto child = m_writer->createSubConversation(home, parent, block,
                                                       dialog.title(), dialog.invitees());
    if (!child) {
        m_composer->reportError(m_writer->lastError());
        m_composer->reportStatus(i18n("No private reply was created and no invitations were sent."));
        return;
    }
    if (m_writer->submission() == ConversationWriter::Submission::InFlight) {
        m_composer->reportError(QString());
        m_composer->reportStatus(i18n("Creating the private reply at the parent's home; invitations are pending."));
    }
}

QString ConversationPane::displayedBody(const BlockId &block) const
{
    return m_body->displayedBody(block);
}

void ConversationPane::beginReply(const BlockId &block)
{
    if (!m_atHead)
        return;

    if (!m_writer) {
        m_composer->reportError(i18n("This client is read-only."));
        return;
    }

    // `startReplying` drops the other editors before it knows whether this block is
    // still on screen. The pane ids have to drop with them, or a re-render restores
    // an edit the body has already closed.
    withdrawLocalDraft();
    m_editing.reset();
    m_editingRevision.reset();
    m_insertingBelow.reset();

    if (!m_body->startReplying(block)) {
        m_composer->reportError(i18n("That block is not here, so there is nothing to reply to."));
        return;
    }
    m_replyingTo = block;
    m_composer->reportError(QString());
}

void ConversationPane::cancelReply(const BlockId &)
{
    m_replyingTo.reset();
}

void ConversationPane::commitReply(const BlockId &anchor, const QString &body)
{
    if (!m_atHead)
        return;

    const std::optional<ConversationId> conversation = m_view.has_value()
                                                           ? std::optional<ConversationId>(m_view->id)
                                                           : std::nullopt;
    m_replyingTo.reset();

    if (!m_writer || !conversation.has_value()) {
        m_composer->reportError(i18n("That reply could not be sent, so it was not posted."));
        m_composer->reportStatus(i18n("Not saved. Your reply remains in its thread editor."));
        return;
    }

    // Rendered before the submission, on the same reasoning as a contribution and with
    // the same exception: a paragraph the user just wrote must not vanish into a round
    // trip.
    m_pendingReplies[conversation->value].append(PendingReply{anchor, body});
    renderBody();

    // The optimistic reply is *attached to a block*, never to a place. If the host
    // refuses, it is withdrawn and the text is put back in a reply editor still anchored
    // to the same block, so a retry cannot land on the wrong thing.
    const std::optional<BlockId> created = m_writer->appendReply(*conversation, anchor, body);
    if (m_writer->submission() == ConversationWriter::Submission::InFlight)
        return;

    // `submitted` may already have run, during `appendReply`, and withdrawn the copy.
    // That is the synchronous host. Removing again asserts on an empty list — the
    // first reply test crashed there the moment late answers and this path both
    // withdrew.
    const QString settledBatchId = m_writer->lastSubmittedBatchId();
    auto &replyItems = m_pendingReplies[conversation->value];
    const auto oldReplyCount = replyItems.size();
    replyItems.erase(std::remove_if(replyItems.begin(), replyItems.end(), [&settledBatchId](const PendingReply &item) {
                         return item.batchId == settledBatchId;
                     }), replyItems.end());
    if (replyItems.size() == oldReplyCount && settledBatchId.isEmpty() && !replyItems.isEmpty())
        replyItems.removeLast();
    renderBody();

    if (!created.has_value()) {
        if (m_body->startReplying(anchor)) {
            m_body->setReplyText(body);
            m_replyingTo = anchor;
        }
        m_composer->reportError(m_writer->lastError());
        m_composer->reportStatus(i18n("Not accepted. Your reply is back in its thread editor."));
        return;
    }

    m_composer->reportError(QString());
}

void ConversationPane::beginInsertBelow(const BlockId &block)
{
    if (!m_atHead)
        return;

    if (!m_writer) {
        m_composer->reportError(i18n("This client is read-only."));
        return;
    }

    withdrawLocalDraft();
    m_editing.reset();
    m_editingRevision.reset();
    m_replyingTo.reset();

    if (!m_body->startInserting(block)) {
        m_composer->reportError(i18n("That block is not here, so there is nowhere to insert."));
        return;
    }
    m_insertingBelow = block;
    m_composer->reportError(QString());
}

void ConversationPane::cancelInsertBelow(const BlockId &)
{
    m_insertingBelow.reset();
}

void ConversationPane::commitInsertBelow(const BlockId &after, const QString &body)
{
    if (!m_atHead)
        return;

    const std::optional<ConversationId> conversation = m_view.has_value()
                                                           ? std::optional<ConversationId>(m_view->id)
                                                           : std::nullopt;
    m_insertingBelow.reset();

    if (!m_writer || !conversation.has_value()) {
        m_composer->reportError(i18n("That paragraph could not be added."));
        return;
    }

    // The root thread, by the absence of an anchor. The literal name `root` is the
    // fallback a view with no thread yet still has to send. An insert below a root
    // paragraph names that thread and the neighbour; it does not name an anchor.
    ThreadId root{QStringLiteral("root")};
    for (const ThreadSummary &thread : m_view->threads) {
        if (!thread.anchorBlock.has_value() && !thread.id.isNull()) {
            root = thread.id;
            break;
        }
    }

    // Shown before the host answers, in the gap the intent named. A tail append
    // would put the paragraph after everything the user was looking past.
    PendingContribution pending;
    pending.body = body;
    pending.after = after;
    pendingFor(*conversation).append(pending);
    renderBody();

    const std::optional<BlockId> created =
        m_writer->insertInThread(*conversation, root, InsertIntent::after(after), body);
    if (m_writer->submission() == ConversationWriter::Submission::InFlight)
        return;

    pendingFor(*conversation).removeOne(pending);
    renderBody();

    if (!created.has_value()) {
        if (m_body->startInserting(after)) {
            m_body->setInsertText(body);
            m_insertingBelow = after;
        }
        m_composer->reportError(m_writer->lastError());
        return;
    }

    m_composer->reportError(QString());
}

void ConversationPane::beginRename()
{
    if (!m_view.has_value())
        return;
    // One editor at a time, and never over an open one: `beginRename` on a pane that is
    // already renaming would otherwise leave two fields with the old one orphaned in the
    // layout, taking up the height of a line and answering to nothing.
    if (m_renameField)
        return;

    m_titleBeforeRename = m_title->text();

    m_renameField = new QLineEdit(m_title->parentWidget());
    m_renameField->setObjectName(QStringLiteral("conversationTitleField"));
    m_renameField->setText(m_titleBeforeRename);
    m_renameField->selectAll();
    m_renameField->setToolTip(i18n("Rename this wave. Enter confirms, Escape abandons."));
    // Shown, like every other widget built here with a visible parent — `addWidget` does
    // not show it, and a hidden line edit is a rename affordance that cannot be typed into.
    m_renameField->show();

    // Swapped in the title's *own slot*, with `replaceWidget`, so the header does not grow a
    // line while it is being edited and the editor does not appear at the bottom of it.
    //
    // The first version inserted the editor after the title and then removed the title from
    // the layout — and nothing put it back when the edit ended. The label was left a floating
    // child of the header at its last geometry, drawn *on top of* the participants line. An
    // offscreen grab showed two titles overlapping; nothing asserted on it, because every test
    // asked the pane what the title was rather than what the screen looked like.
    //
    // `replaceWidget` puts the editor exactly where the title was and hands the title back, so
    // undoing it is the same call in reverse rather than a second piece of index arithmetic
    // that has to agree with the first.
    auto *layout = qobject_cast<QVBoxLayout *>(m_title->parentWidget()->layout());
    Q_ASSERT_X(layout != nullptr,
               "beginRename",
               "the title's parent has no box layout, so the title cannot be swapped in its "
               "own slot and the editor would be appended at the bottom of the header");
    if (!layout)
        return;
    layout->replaceWidget(m_title, m_renameField);
    m_title->hide();

    m_renameField->setFocus();

    // Commit and abandon, on the same keys as every editor in this pane: Enter sends,
    // Escape does not. A separate "Done" button would be one more affordance to explain and
    // one more thing to get wrong when the user reaches for the keyboard.
    connect(m_renameField, &QLineEdit::returnPressed, this, [this] {
        const QString typed = m_renameField->text();
        commitRename(typed);
    });
    connect(m_renameField, &QLineEdit::editingFinished, this, [this] {
        // Focus leaving the field is not a commit. It is the user clicking elsewhere, and
        // a rename they did not press Enter on should not be sent — but if they *pressed*
        // Enter, `commitRename` has already taken the field away and this connection died
        // with it, so the two cases cannot both fire.
        if (m_renameField)
            cancelRename();
    });
}

void ConversationPane::cancelRename()
{
    if (!m_renameField)
        return;

    QLineEdit *field = m_renameField;
    // Nulled first, so anything re-entering through `beginRename` or `editingFinished`
    // while the field is on its way out sees no field and does nothing. That is not
    // defensive: `deleteLater` means the field is alive and still has focus for the rest of
    // this event-loop turn.
    m_renameField = nullptr;

    // The title goes back into the editor's slot. Not merely shown: `beginRename` took the
    // title *out* of the layout, and a widget that is not in a layout is positioned by
    // nothing and painted over whatever happens to be there.
    if (auto *layout = qobject_cast<QVBoxLayout *>(m_title->parentWidget()->layout()))
        layout->replaceWidget(field, m_title);
    field->deleteLater();
    m_title->show();

    // Nothing was sent, so nothing is withdrawn. The title goes back to what was on screen
    // when the edit began — not to `m_view->title`, which is the same string today and a
    // different one the moment a re-read lands mid-edit.
    m_title->setText(m_titleBeforeRename);
}

void ConversationPane::commitRename(const QString &title)
{
    if (!m_view.has_value())
        return;
    if (!m_renameField) {
        m_renameError = i18n("No title is being edited, so nothing was renamed.");
        return;
    }

    const ConversationId conversation = m_view->id;
    const QString before = m_titleBeforeRename;

    // Close the editor first, so the title label is what the user sees afterwards whatever
    // the host says. The optimistic text goes on the label itself rather than being held in
    // a field: the label is what `renderedTitle()` reports, so the optimistic title is a
    // fact about the widget and not a parallel truth to be reconciled.
    QLineEdit *field = m_renameField;
    m_renameField = nullptr;
    if (auto *layout = qobject_cast<QVBoxLayout *>(m_title->parentWidget()->layout()))
        layout->replaceWidget(field, m_title);
    field->deleteLater();
    m_title->show();
    m_title->setText(title);

    if (!m_writer) {
        m_title->setText(before);
        m_renameError = i18n("This client is read-only, so this wave cannot be renamed.");
        return;
    }

    const bool accepted = m_writer->rename(conversation, title);
    if (m_writer->submission() == ConversationWriter::Submission::InFlight)
        return;

    if (!accepted) {
        m_title->setText(before);
        m_renameError = m_writer->lastError();
        return;
    }

    m_renameError.clear();
}

void ConversationPane::setRemovableParticipants(const QStringList &addresses)
{
    if (m_removableParticipants == addresses)
        return;
    m_removableParticipants = addresses;
    // Re-rendered rather than just remembered: the bar's buttons depend on this list, and
    // setting it after a conversation is already open must take effect now rather than at the
    // next read.
    if (m_view.has_value())
        m_participants->setParticipants(m_view->participants, m_removableParticipants);
}

void ConversationPane::addParticipant(const Actor &participant, Role role)
{
    if (!m_view.has_value() || !m_writer) {
        m_membershipError = i18n("This client is read-only, so nobody can be added.");
        return;
    }

    const ConversationId conversation = m_view->id;

    // Branched on `submission()`, not on the `bool`.
    //
    // The boolean is `!= Refused`, so `InFlight` counts as success through it — which means a
    // guard written as `if (submission() == InFlight) return;` before `if (accepted)` is dead
    // code today, and dead code in a path that decides what a user is told is worse than none.
    // Reading the three-valued verdict directly makes the three cases three cases, and the
    // difference between "committed" and "on its way" is exactly what a user needs to be told
    // apart at stage 2.
    m_writer->addParticipant(conversation, participant, role);

    switch (m_writer->submission()) {
    case ConversationWriter::Submission::InFlight:
        // Submitted, unanswered. At stage 1 that means a broken transport; at stage 2 it is the
        // ordinary case, and `submitted`/`submissionFailed` will settle it. Nothing to report
        // and nothing to roll back, because nothing was drawn.
        m_membershipError.clear();
        return;
    case ConversationWriter::Submission::Refused:
        break;
    case ConversationWriter::Submission::Applied: {
        // Cleared on success. §4.3's replay rule is idempotent by participant, so a retry of a
        // grant that landed is harmless — but clearing is still right, because the address in
        // the editor is an invitation the user has taken up.
        //
        // **This is a no-op at stage 1 and becomes load-bearing at stage 2, and then it is
        // wrong.** `ParticipantBar::submitPending` already empties and closes the editor
        // before it emits, so this call has nothing left to clear. What stage 2 changes is
        // that `InFlight` becomes the ordinary case: a user can reopen the editor and start
        // typing a second address while the first submission is in flight, and `submitted`
        // arriving for the first one would then wipe the second out of the field. That is
        // T-202's problem to solve — it needs the submission id the field was submitted with,
        // which the editor does not record — but it is recorded here so the next agent finds
        // the hazard instead of the harmless-looking call.
        m_participants->clearPending();
        m_membershipError.clear();
        return;
    }
    }

    // Refused or rejected, and the address goes back in the editor. `lastError()` is the only
    // diagnosis available and it is a fixed string for a refusal (§7.3) — the pane reports it
    // as "that was refused" and does not invent a reason.
    //
    // Put back rather than merely reported: a refusal on a malformed address (§1.1) is a
    // typo, and a user who cannot see the text they typed has to retype it from memory to
    // find the mistake. The add editor is a popover rather than a menu precisely so its field
    // outlives the submission and this can happen.
    m_participants->openAddEditor(participant);
    m_membershipError = m_writer->lastError();
}

void ConversationPane::removeParticipant(const Actor &participant)
{
    if (!m_view.has_value() || !m_writer) {
        m_membershipError = i18n("This client is read-only, so nobody can be removed.");
        return;
    }

    const ConversationId conversation = m_view->id;
    m_writer->removeParticipant(conversation, participant);

    // Reported, never silently swallowed. The bar offers a Remove on the last owner on purpose,
    // because the GUI is not permitted to decide authorisation; so §3.1's refusal arrives here
    // routinely and the user has to be told.
    //
    // `InFlight` is silent, for the reason spelled out in `addParticipant`.
    switch (m_writer->submission()) {
    case ConversationWriter::Submission::Applied:
        m_membershipError.clear();
        return;
    case ConversationWriter::Submission::InFlight:
        m_membershipError.clear();
        return;
    case ConversationWriter::Submission::Refused:
        m_membershipError = m_writer->lastError();
        return;
    }
}

void ConversationPane::softDelete(const BlockId &block)
{
    onSetDeleted(block, true);
}

void ConversationPane::restoreBlock(const BlockId &block)
{
    onSetDeleted(block, false);
}

void ConversationPane::onSetDeleted(const BlockId &block, bool deleted)
{
    // Off the head, a tombstone would mark a projection that is not the conversation. Missed by
    // the first pass, which guarded the seven *public* entry points and forgot that the Delete
    // and Restore buttons reach this slot rather than one of them — the same shape as the bug
    // where `openingAConversationWritesNoReadState` had to assert the negative.
    if (!m_atHead)
        return;

    const std::optional<ConversationId> conversation =
        m_view.has_value() ? std::optional<ConversationId>(m_view->id) : std::nullopt;

    if (!m_writer) {
        m_deletionError = i18n("This client is read-only, so this block cannot be deleted.");
        return;
    }
    if (!conversation.has_value()) {
        m_deletionError = i18n("No conversation is open, so there is nothing to delete in.");
        return;
    }

    m_deletionError.clear();

    const bool accepted = m_writer->setDeleted(*conversation, block, deleted);
    if (accepted)
        return;

    // Refused. Nothing was applied optimistically — unlike a contribution or a reply,
    // there is no optimistic tombstone here, because rendering the strike first and then
    // taking it away would be a visible flicker in exchange for a few milliseconds, and
    // §4.8's flag travels in one operation with no body text to get wrong. The log is the
    // truth; the host's refusal is immediate at stage 1 and near-immediate at stage 2.
    m_deletionError = m_writer->lastError();
}

QList<ConversationPane::PendingContribution> &ConversationPane::pendingFor(const ConversationId &id)
{
    return m_pending[id.value];
}

void ConversationPane::setLocalActor(const Actor &actor)
{
    m_localActor = actor;
}

void ConversationPane::renderBody()
{
    // Taken before `renderThreads`, which deletes the editors. A commit clears the
    // pane's id before this runs, so the answer to the editor that was just closed
    // finds nothing to put back. A change to some other block finds the draft still
    // open and has to return it: the rebuild is allowed, losing the keystrokes is not.
    struct OpenDraft
    {
        enum class Kind { None, Edit, Reply, Insert };
        Kind kind = Kind::None;
        BlockId id;
        QString text;
        int cursor = 0;
        QString status;
    } draft;

    if (m_editing && m_body->editingBlock() == m_editing) {
        draft.kind = OpenDraft::Kind::Edit;
        draft.id = *m_editing;
        draft.text = m_body->editingText();
        draft.cursor = m_body->editingCursor();
        draft.status = m_body->editingStatusText();
    } else if (m_replyingTo && m_body->replyingTo() == m_replyingTo) {
        draft.kind = OpenDraft::Kind::Reply;
        draft.id = *m_replyingTo;
        draft.text = m_body->replyText();
    } else if (m_insertingBelow && m_body->insertingBelow() == m_insertingBelow) {
        draft.kind = OpenDraft::Kind::Insert;
        draft.id = *m_insertingBelow;
        draft.text = m_body->insertText();
    }

    if (!m_view.has_value()) {
        withdrawLocalDraft();
        m_pauseTimer.stop();
        m_body->renderThreads({});
        m_editing.reset();
        m_editingRevision.reset();
        m_adoptEditingRevision = false;
        m_replyingTo.reset();
        m_insertingBelow.reset();
        return;
    }

    QList<ThreadSummary> threads = m_view->threads;

    // Pending paragraphs join the root thread. A tail contribution is appended.
    // One placed with an intent is inserted after the neighbour it named, which is
    // the only way "between these two" survives the moment before the host answers.
    // A reply is not a pending paragraph: it joins as its own anchored thread below.
    const QList<PendingContribution> pending = m_pending.value(m_view->id.value);
    if (!pending.isEmpty()) {
        const auto hasRoot = std::any_of(threads.cbegin(), threads.cend(), [](const ThreadSummary &thread) {
            return !thread.anchorBlock.has_value();
        });
        if (!hasRoot) {
            ThreadSummary root;
            root.id = ThreadId{QStringLiteral("root")};
            threads.append(root);
        }
        for (ThreadSummary &thread : threads) {
            if (thread.anchorBlock.has_value())
                continue;
            for (const PendingContribution &item : pending) {
                BlockSummary summary;
                // No id. The writer minted one before submission, and the view does
                // not know it yet. Inventing a second here would be an id no log row
                // carries.
                summary.body = item.body;
                summary.author = m_localActor;
                summary.attachments = item.attachments;
                bool placed = false;
                if (item.after) {
                    for (int i = 0; i < thread.blocks.size(); ++i) {
                        if (thread.blocks.at(i).id == *item.after) {
                            thread.blocks.insert(i + 1, summary);
                            placed = true;
                            break;
                        }
                    }
                }
                if (!placed)
                    thread.blocks.append(summary);
            }
            break;
        }
    }

    // Pending replies join as threads anchored to their block, which is exactly the shape
    // the host will fold them into. Building them the same way is what makes the
    // optimistic copy land in the right place by construction rather than by a special
    // case in the renderer: §4.5.1 derives a reply's thread from its anchor's id, and a
    // pending reply is already expressed the same way.
    for (const PendingReply &pending : m_pendingReplies.value(m_view->id.value)) {
        ThreadSummary thread;
        thread.id = ThreadId{QStringLiteral("t:pending")};
        thread.anchorBlock = pending.anchor;

        BlockSummary block;
        block.body = pending.body;
        block.author = m_localActor;
        thread.blocks.append(block);
        threads.append(thread);
    }

    refreshRemoteDrafts();
    m_body->renderThreads(threads);

    // One editor. `startEditing` closes the others, so restoring more than one
    // would keep only the last. The draft that was actually open is the one put back.
    if (draft.kind == OpenDraft::Kind::Edit) {
        if (m_body->startEditing(draft.id)) {
            m_body->setEditingText(draft.text);
            m_body->setEditingCursor(draft.cursor);
            m_body->setEditingStatus(draft.status);
            m_editing = draft.id;
        } else {
            withdrawLocalDraft();
            m_pauseTimer.stop();
            m_editing.reset();
            m_editingRevision.reset();
            m_adoptEditingRevision = false;
        }
    } else if (draft.kind == OpenDraft::Kind::Reply) {
        if (m_body->startReplying(draft.id)) {
            m_body->setReplyText(draft.text);
            m_replyingTo = draft.id;
        } else {
            m_replyingTo.reset();
        }
    } else if (draft.kind == OpenDraft::Kind::Insert) {
        if (m_body->startInserting(draft.id)) {
            m_body->setInsertText(draft.text);
            m_insertingBelow = draft.id;
        } else {
            m_insertingBelow.reset();
        }
    }
}

void ConversationPane::submitContribution(const QString &body)
{
    if (!m_atHead)
        return;

    if (!m_view.has_value() || !m_writer) {
        m_composer->reportError(i18n("There is no open conversation to add to."));
        m_composer->restoreText(body);
        m_composer->reportStatus(i18n("Not saved. This text remains in the composer."));
        return;
    }

    // Rendered *before* the submission. `AGENTS.md`: "Optimistic UI. Local actions apply
    // and render immediately. Never block the user on a server round-trip." Stage 1's
    // transport answers synchronously so the two happen back to back, but the order is
    // the property, and code that renders on response cannot be made optimistic without
    // being rewritten.
    PendingContribution pending;
    pending.body = body;
    pendingFor(m_view->id).append(pending);
    renderBody();

    // `m_view` is engaged, so its id is a real one — but it is taken by copy and
    // *checked*, because the alternative is submitting to a conversation id that was
    // never set. §4.1 requires the envelope's conversation to match the operation's, so
    // a bad id here would be rejected by the host rather than corrupting anything; this
    // is about saying so locally.
    if (m_view->id.isNull()) {
        m_pending.remove(m_view->id.value);
        m_composer->restoreText(body);
        m_composer->reportError(i18n("This conversation has no identity, so nothing can be added to it."));
        m_composer->reportStatus(i18n("Not saved. This text remains in the composer."));
        renderBody();
        return;
    }

    const std::optional<BlockId> created = m_writer->appendToRoot(m_view->id, body);

        const ConversationWriter::Submission outcome = m_writer->submission();

    // The optimistic copy is withdrawn when the host *answered*, and kept when it did
    // not. At stage 1's synchronous transport the two are the same instant, so this
    // looked like a single unconditional removal; it is not, and conflating them is what
    // makes `AGENTS.md`'s optimistic-UI rule impossible to implement at stage 2. A block
    // the host has not refused is a block the user has already been shown, and the
    // answer arriving later is what finally replaces it.
    if (outcome == ConversationWriter::Submission::InFlight)
        return;

    const QString settledBatchId = m_writer->lastSubmittedBatchId();
    auto &pendingItems = pendingFor(m_view->id);
    const auto oldPendingCount = pendingItems.size();
    pendingItems.erase(std::remove_if(pendingItems.begin(), pendingItems.end(), [&settledBatchId](const PendingContribution &item) {
                           return item.batchId == settledBatchId;
                       }), pendingItems.end());
    if (pendingItems.size() == oldPendingCount && settledBatchId.isEmpty() && !pendingItems.isEmpty())
        pendingItems.removeLast();
    renderBody();

    if (!created.has_value() || outcome != ConversationWriter::Submission::Applied) {
        // The text comes back. Losing a paragraph because the host said no is worse than
        // a retry the user has to make.
        m_composer->restoreText(body);
        m_composer->reportError(m_writer->lastError());
        m_composer->reportStatus(i18n("Not accepted. Your paragraph is back in the composer; edit or send it again."));
        return;
    }

    m_composer->reportError(QString());
}

void ConversationPane::chooseAttachmentFile()
{
    if (!m_atHead || !m_view || !m_writer) {
        m_composer->reportError(i18n("Open a writable conversation before attaching a file."));
        return;
    }
    if (!m_attachmentTransfer) {
        m_composer->reportError(i18n("File transfer is not configured for this client."));
        m_composer->reportStatus(i18n("No file was uploaded or added to the wave."));
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this, i18n("Choose an attachment"), QString(), i18n("All files (*)"));
    if (path.isEmpty()) {
        m_composer->reportError(QString());
        m_composer->reportStatus(i18n("Attachment cancelled. No file was uploaded or added."));
        return;
    }
    uploadAttachmentFile(path);
}

void ConversationPane::uploadAttachmentFile(const QString &path)
{
    if (!m_atHead || !m_view || !m_writer) {
        m_composer->reportError(i18n("Open a writable conversation before attaching a file."));
        return;
    }
    if (!m_attachmentTransfer) {
        m_composer->reportError(i18n("File transfer is not configured for this client."));
        m_composer->reportStatus(i18n("No file was uploaded or added to the wave."));
        return;
    }
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) {
        m_composer->reportError(i18n("This file cannot be read."));
        m_composer->reportStatus(i18n("No attachment was uploaded or added."));
        return;
    }
    if (info.size() > AttachmentReference::MaximumBytes) {
        m_composer->reportError(i18n("This file exceeds the 25 MiB attachment limit."));
        m_composer->reportStatus(i18n("No attachment was uploaded or added."));
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_composer->reportError(i18n("This file could not be opened: %1", file.errorString()));
        m_composer->reportStatus(i18n("No attachment was uploaded or added."));
        return;
    }
    const QByteArray bytes = file.read(AttachmentReference::MaximumBytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > AttachmentReference::MaximumBytes) {
        m_composer->reportError(bytes.size() > AttachmentReference::MaximumBytes
            ? i18n("This file exceeds the 25 MiB attachment limit.")
            : i18n("This file could not be read: %1", file.errorString()));
        m_composer->reportStatus(i18n("No attachment was uploaded or added."));
        return;
    }
    if (bytes.size() != info.size()) {
        m_composer->reportError(i18n("The file changed while it was being read. Choose it again."));
        m_composer->reportStatus(i18n("No attachment was uploaded or added."));
        return;
    }

    QMimeDatabase mimeDatabase;
    QString mediaType = mimeDatabase.mimeTypeForFile(info, QMimeDatabase::MatchContent).name().toLower();
    if (mediaType.isEmpty())
        mediaType = QStringLiteral("application/octet-stream");
    const QString name = info.fileName();
    const auto expectedReference = AttachmentReference::fromBytes(mediaType, name, bytes);
    if (!expectedReference) {
        m_composer->reportError(i18n("The file name or media type is not valid for an attachment."));
        m_composer->reportStatus(i18n("No attachment was uploaded or added."));
        return;
    }

    const ConversationId conversation = m_view->id;
    m_composer->reportError(QString());
    m_composer->reportStatus(i18n("Uploading %1… It is not in the wave yet.", name));
    QPointer<ConversationPane> guard(this);
    m_attachmentTransfer->uploadAttachment(conversation, mediaType, name, bytes,
        [guard, conversation, expected = *expectedReference](
            std::optional<AttachmentReference> reference, QString error) {
            if (!guard || !guard->m_view || guard->m_view->id != conversation)
                return;
            if (!reference || *reference != expected) {
                guard->m_composer->reportError(error.isEmpty()
                    ? i18n("The host returned invalid attachment metadata.")
                    : i18n("The attachment could not be uploaded: %1", error));
                guard->m_composer->reportStatus(i18n("No attachment reference was added to the wave."));
                return;
            }
            if (!guard->m_atHead || !guard->m_writer) {
                return; // The staged bytes remain an unreferenced, expiring orphan.
            }

            TypedNode node;
            node.kind = TypedNodeKind::Attachment;
            node.attachment = *reference;
            const QString canonical = BlockBody::fromNodes(BodyFormat::waveBlocksJson(), {node})
                                          .canonicalBody();
            PendingContribution pending;
            pending.attachments.append(*reference);
            pending.attachmentContribution = true;
            guard->pendingFor(conversation).append(pending);
            guard->renderBody();
            const std::optional<BlockId> block = guard->m_writer->appendTypedToRoot(
                conversation, canonical, BodyFormat::waveBlocksJson());
            if (guard->m_writer->submission() == ConversationWriter::Submission::InFlight)
                return;

            const QString batchId = guard->m_writer->lastSubmittedBatchId();
            auto &items = guard->pendingFor(conversation);
            auto pendingItem = std::find_if(items.begin(), items.end(),
                [&batchId](const PendingContribution &item) { return item.batchId == batchId; });
            if (pendingItem != items.end())
                items.erase(pendingItem);
            else if (!items.isEmpty())
                items.removeLast();
            if (items.isEmpty())
                guard->m_pending.remove(conversation.value);
            guard->renderBody();

            if (!block || guard->m_writer->submission() != ConversationWriter::Submission::Applied) {
                guard->m_composer->reportError(guard->m_writer->lastError());
                guard->m_composer->reportStatus(i18n("The attachment was uploaded but not added to the wave. "
                                                     "The unreferenced upload will expire."));
                return;
            }
            guard->m_composer->reportError(QString());
            guard->m_composer->reportStatus(i18n("Attachment added to the wave."));
        });
}

void ConversationPane::saveAttachment(const QString &digest, const QString &name, qint64 size)
{
    if (!m_view || !m_attachmentTransfer) {
        m_composer->reportError(i18n("File transfer is not configured for this client."));
        return;
    }
    QFileDialog dialog(this, i18n("Save attachment"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.selectFile(name);
    dialog.setOption(QFileDialog::DontConfirmOverwrite, false);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) {
        m_composer->reportError(QString());
        m_composer->reportStatus(i18n("Save cancelled. No file was written."));
        return;
    }

    const QString destination = dialog.selectedFiles().first();
    const ConversationId conversation = m_view->id;
    m_composer->reportError(QString());
    m_composer->reportStatus(i18n("Downloading %1…", name));
    QPointer<ConversationPane> guard(this);
    m_attachmentTransfer->downloadAttachment(conversation, digest,
        [guard, conversation, destination, digest, name, size](
            std::optional<QByteArray> bytes, QString error) {
            if (!guard)
                return;
            if (!bytes) {
                guard->m_composer->reportError(i18n("The attachment could not be downloaded: %1", error));
                guard->m_composer->reportStatus(i18n("No file was saved."));
                return;
            }
            const QString actualDigest = QStringLiteral("sha256:")
                + QString::fromLatin1(QCryptographicHash::hash(*bytes, QCryptographicHash::Sha256).toHex());
            if (bytes->size() != size || actualDigest != digest) {
                guard->m_composer->reportError(i18n("The downloaded bytes did not match the attachment."));
                guard->m_composer->reportStatus(i18n("No file was saved."));
                return;
            }
            QSaveFile file(destination);
            if (!file.open(QIODevice::WriteOnly)
                || file.write(*bytes) != bytes->size() || !file.commit()) {
                guard->m_composer->reportError(i18n("The attachment could not be saved: %1", file.errorString()));
                guard->m_composer->reportStatus(i18n("No complete file was saved."));
                return;
            }
            guard->m_composer->reportError(QString());
            guard->m_composer->reportStatus(i18n("Saved %1.", name));
        });
}

void ConversationPane::showNothing()
{
    m_title->clear();
    m_participants->setParticipants({}, {});
    m_participants->clearPending();
    m_creator->clear();
    // Done has nothing to file with nothing open. Disabled rather than hidden, so the header
    // keeps one shape and a test can assert on one widget's state rather than on a layout.
    if (m_done) {
        m_done->setText(i18n("Done"));
        m_done->setEnabled(false);
    }
    // Cleared, not merely hidden. A stale body behind the empty page would be
    // reachable by scrolling, and "nothing is open" with the last conversation's
    // blocks still in the widget tree is a bug waiting to be seen.
    //
    // An open editor goes with the page. Its text belongs to a view that is closing, and
    // left open it would reappear attached to whatever block took that row — the same
    // class of bug as a pending block belonging to a conversation that has gone.
    withdrawLocalDraft();
    m_pauseTimer.stop();
    m_body->cancelEditing();
    m_body->cancelReplying();
    m_body->cancelInserting();
    m_editing.reset();
    m_editingRevision.reset();
    m_adoptEditingRevision = false;
    m_replyingTo.reset();
    m_insertingBelow.reset();

    // Pending blocks are *not* dropped: a submission outlives the conversation being on
    // screen, and its late answer has to find the copy to withdraw. They are keyed by
    // conversation precisely so this is safe — nothing renders them because nothing is
    // open.
    renderBody();
    m_composer->setConversation(std::nullopt);
    m_stack->setCurrentWidget(m_emptyPage);
}

QString ConversationPane::renderedTitle() const
{
    return m_title->text();
}

QString ConversationPane::renderedParticipants() const
{
    // Still the string a user reads: the count and the names, comma separated. The bar
    // renders one chip per person with the local part on it, so this composes the summary
    // from the chips' *own* account of their labels rather than from the address list behind
    // them — otherwise this could answer with full addresses the strip does not show and
    // agree with nothing on screen.
    //
    // "No participants" is stated rather than rendered as nothing, because an empty membership
    // is a real state (a conversation whose creator row has not been folded yet, or a fixture)
    // and saying so is different from showing nothing.
    const QStringList labels = m_participants->renderedLabels();
    if (labels.isEmpty())
        return i18n("No participants");
    return i18n("%1 participant(s): %2", labels.size(), labels.join(QStringLiteral(", ")));
}

QString ConversationPane::renderedCreator() const
{
    return m_creator->text();
}

QString ConversationPane::emptyStateText() const
{
    // The text a user reads when there is nothing to show, whichever page is current.
    // Taken from the widgets rather than recomputed, so a test asserts what is
    // rendered and the two cannot drift.
    if (m_stack->currentWidget() == m_emptyPage) {
        auto *label = m_emptyPage->findChild<QLabel *>(QStringLiteral("conversationEmptyLabel"));
        return label ? label->text() : QString();
    }
    return m_body->emptyText();
}

} // namespace Wave
