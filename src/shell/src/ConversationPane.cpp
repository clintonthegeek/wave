// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationPane.h"

#include <KLocalizedString>

#include <QFont>
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace Wave
{

namespace
{

/// The notice that stands in for the block list.
///
/// It names the tasks that build it. That is a deliberate choice over
/// "no messages yet", which would be a false statement — a conversation with no
/// messages and a renderer that draws nothing are different facts, and only one
/// of them is true in this build. The stage-0 placeholder note in `MainWindow`
/// says the same thing about a mock-up: it is indistinguishable from progress.
QString bodyNotice()
{
    return i18n("No conversation is open.\n\n"
                "This is the stage-1 shell: navigation, the wave list and the\n"
                "conversation header. Reading and rendering a conversation's blocks\n"
                "is T-103, and creating one is T-104.");
}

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

    // --- the body placeholder -------------------------------------------------
    m_bodyNotice = new QLabel(bodyNotice(), m_openPage);
    m_bodyNotice->setObjectName(QStringLiteral("conversationBodyNotice"));
    m_bodyNotice->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_bodyNotice->setWordWrap(true);
    // Tinted rather than centred: this is a persistent area that block rendering
    // replaces, not a dialog to be dismissed.
    m_bodyNotice->setFrameShape(QFrame::StyledPanel);
    m_bodyNotice->setMargin(12);

    openLayout->addWidget(m_bodyNotice, 1);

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
    m_participants->setText(participants.isEmpty()
                                 ? i18n("No participants")
                                 : i18n("%n participant(s)", nullptr, int(participants.size())));
    m_participants->setToolTip(participants.join(QStringLiteral(", ")));

    m_creator->setText(m_view->creator.isNull()
                           ? QString()
                           : i18n("Started by %1", m_view->creator.address));

    m_stack->setCurrentWidget(m_openPage);
}

void ConversationPane::showNothing()
{
    m_title->clear();
    m_participants->clear();
    m_creator->clear();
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
    // Whichever page is showing, the text a user reads with nothing open. Taken
    // from the widget rather than recomputed, so a test asserts what is rendered.
    auto *label = m_stack->currentWidget() == m_emptyPage
                      ? m_emptyPage->findChild<QLabel *>(QStringLiteral("conversationEmptyLabel"))
                      : nullptr;
    return label ? label->text() : m_bodyNotice->text();
}

} // namespace Wave
