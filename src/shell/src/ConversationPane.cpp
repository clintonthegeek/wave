// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationPane.h"

#include "ConversationBody.h"

#include <KLocalizedString>

#include <QFont>
#include <QLabel>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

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
    buildUi();
    showNothing();
}

ConversationPane::~ConversationPane() = default;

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
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_participants = new QLabel(m_openPage);
    m_participants->setObjectName(QStringLiteral("conversationParticipants"));
    m_participants->setWordWrap(true);
    QFont participantFont = m_participants->font();
    participantFont.setItalic(true);
    m_participants->setFont(participantFont);

    m_creator = new QLabel(m_openPage);
    m_creator->setObjectName(QStringLiteral("conversationCreator"));
    m_creator->setWordWrap(true);

    openLayout->addWidget(m_title);
    openLayout->addWidget(m_participants);
    openLayout->addWidget(m_creator);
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

    m_body = new ConversationBody(scroll);
    m_body->setObjectName(QStringLiteral("conversationBody"));
    scroll->setWidget(m_body);

    openLayout->addWidget(scroll, 1);

    m_stack->addWidget(m_emptyPage);
    m_stack->addWidget(m_openPage);
    outer->addWidget(m_stack);
}

void ConversationPane::setConversation(std::optional<ConversationView> view)
{
    m_view = std::move(view);

    if (!m_view) {
        showNothing();
        return;
    }

    // §4.2: a conversation that has never been renamed has an empty title. Saying
    // "Untitled" here would be a display convention the log does not share, and
    // the moment a name arrives the pane would change it under the user.
    m_title->setText(m_view->title);

    const QStringList participants = m_view->participants;

    // The addresses are shown, not just a count. Wave's conversation header listed
    // the people in the conversation, and a count alone loses the thing that makes
    // it useful — which conversation this is with *whom*. It also makes the
    // singular/plural question unnecessary, so there is no plural form here to get
    // wrong.
    //
    // An empty participant set is a real state at stage 1 (a conversation created
    // by an operation whose creator row has not been folded yet, or a fixture), so
    // it is stated rather than rendered as a blank line.
    // Arguments go *into* `i18n`, not chained as `QString::arg`. ki18n does its own
    // placeholder substitution and reports a missing one as `[[IT8N_ARGUMENT_MISSING]]`
    // rather than leaving the `%1` for Qt to fill; chaining produced exactly that,
    // visible in a screenshot as garbage under the title.
    m_participants->setText(participants.isEmpty()
                                ? i18n("No participants")
                                : i18n("%1 participant(s): %2",
                                       participants.size(),
                                       participants.join(QStringLiteral(", "))));
    m_participants->setToolTip(participants.join(QStringLiteral(", ")));

    m_creator->setText(m_view->creator.isNull()
                           ? QString()
                           : i18n("Started by %1", m_view->creator.address));

    // The blocks, in the manifest's order, with nesting as indentation. Re-rendered
    // whole on every change: the list is small and a diff would be a second thing to
    // keep in step with the view.
    m_body->renderThreads(m_view->threads);

    m_stack->setCurrentWidget(m_openPage);
}

void ConversationPane::showNothing()
{
    m_title->clear();
    m_participants->clear();
    m_creator->clear();
    // Cleared, not merely hidden. A stale body behind the empty page would be
    // reachable by scrolling, and "nothing is open" with the last conversation's
    // blocks still in the widget tree is a bug waiting to be seen.
    m_body->renderThreads({});
    m_stack->setCurrentWidget(m_emptyPage);
}

QString ConversationPane::renderedTitle() const
{
    return m_title->text();
}

QString ConversationPane::renderedParticipants() const
{
    return m_participants->text();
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
