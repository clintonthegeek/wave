// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationComposer.h"

#include "wave/ConversationWriter.h"

#include <KLocalizedString>

#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QKeyEvent>
#include <QVBoxLayout>

namespace Wave
{

namespace
{

/// The quiet line at the end of the root thread. It scrolls with the paragraphs.
/// A strip fixed under the pane is a chat box, which is the shape this surface is
/// leaving behind. Enter still adds the paragraph; the button is kept for the
/// send path and is not drawn.
constexpr int ComposerMargin = 0;
constexpr int SendButtonWidth = 92;

/// One line, plus the frame. A tall empty box under the last paragraph reads as
/// a message field.
constexpr int MinimumInputHeight = 40;

} // namespace

ConversationComposer::ConversationComposer(ConversationWriter *writer, QWidget *parent)
    : QWidget(parent)
    , m_writer(writer)
{
    buildUi();
    refreshEnabled();
}

ConversationComposer::~ConversationComposer() = default;

void ConversationComposer::buildUi()
{
    setObjectName(QStringLiteral("conversationComposer"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(ComposerMargin, 4, ComposerMargin, ComposerMargin);
    layout->setSpacing(4);

    m_error = new QLabel(this);
    m_error->setObjectName(QStringLiteral("composerError"));
    m_error->setWordWrap(true);
    // Styled rather than a dialog: §7.3's refusal carries no detail, so a modal would
    // have nothing to put in its title, and a modal is the wrong shape for "that did not
    // work" in any case. An inline line is where a writer looks after pressing send.
    m_error->setFrameShape(QFrame::StyledPanel);
    m_error->setMargin(6);
    m_error->setVisible(false);
    layout->addWidget(m_error);

    m_status = new QLabel(i18n("Enter adds a paragraph; Shift+Enter adds a line."), this);
    m_status->setObjectName(QStringLiteral("composerSaveStatus"));
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    auto *row = new QHBoxLayout;
    row->setSpacing(6);

    m_input = new QPlainTextEdit(this);
    m_input->setObjectName(QStringLiteral("composerInput"));
    m_input->setPlaceholderText(placeholderText());
    m_input->setToolTip(i18n("Text here is not saved until you press Enter. "
                             "Shift+Enter adds a line inside the paragraph."));
    m_input->setMinimumHeight(MinimumInputHeight);
    m_input->setMaximumHeight(MinimumInputHeight * 4);
    m_input->setTabChangesFocus(true);
    m_input->installEventFilter(this);

    m_send = new QPushButton(this);
    m_send->setObjectName(QStringLiteral("composerSend"));
    m_send->setText(i18n("Send"));
    m_send->setMinimumWidth(SendButtonWidth);
    // Themed, with a named fallback rather than shipping an icon: the button is
    // correctly-labelled either way, so a theme without one costs nothing.
    m_send->setIcon(QIcon::fromTheme(QStringLiteral("mail-send"),
                                     QIcon::fromTheme(QStringLiteral("go-next"))));
    m_send->setDefault(true);
    // Not drawn. Enter adds the paragraph, and a Send button beside the last
    // line is the chat control this field is no longer. The button stays so
    // `requestSend` still has a target.
    m_send->hide();

    row->addWidget(m_input, 1);
    row->addWidget(m_send, 0, Qt::AlignBottom);
    layout->addLayout(row);

    connect(m_send, &QPushButton::clicked, this, &ConversationComposer::requestSend);
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] {
        refreshEnabled();
        if (!m_input->toPlainText().isEmpty())
            reportStatus(i18n("Not saved yet. Enter adds this paragraph; Shift+Enter adds a line."));
        else
            reportStatus(i18n("Enter adds a paragraph; Shift+Enter adds a line."));
    });
}

void ConversationComposer::setAtHead(bool atHead)
{
    if (m_atHead == atHead)
        return;

    // The placeholder and the enabled state, same as `setWriter`. Nothing is cleared: the
    // composer is emptied by `setConversation`, and the pane calls the two in an order where
    // the conversation is already `std::nullopt` off the head.
    m_atHead = atHead;
    m_input->setPlaceholderText(placeholderText());
    refreshEnabled();
}

QString ConversationComposer::placeholderText() const
{
    // Ahead of the `std::nullopt` case, because the pane empties the conversation precisely
    // when it scrubs back: testing the optional first is what produced "Open a wave to add
    // to it." over an open, greyed-out wave.
    if (!m_atHead)
        return i18n("This is an earlier state of the wave, so nothing can be added to it.");
    if (!m_conversation.has_value())
        return i18n("Open a wave to add to it.");
    if (!m_writer)
        return i18n("This client is read-only.");

    return i18n("Write the next paragraph. Enter adds it, Shift+Enter adds a line.");
}

QString ConversationComposer::text() const
{
    return m_input->toPlainText();
}

bool ConversationComposer::isSendable() const
{
    return m_conversation.has_value() && m_writer != nullptr && !m_input->toPlainText().isEmpty();
}

bool ConversationComposer::isWritable() const
{
    return m_conversation.has_value() && m_writer != nullptr && m_atHead;
}

void ConversationComposer::setWriter(ConversationWriter *writer)
{
    m_writer = writer;
    // Re-evaluated rather than re-bound: the placeholder and the read-only state both
    // depend on it, and `setConversation` with an unchanged conversation would be a
    // no-op, so this calls the refresh directly.
    m_input->setPlaceholderText(placeholderText());
    refreshEnabled();
}

void ConversationComposer::setConversation(const std::optional<ConversationId> &conversation)
{
    if (m_conversation == conversation)
        return;

    // Text is discarded on *change*, not on close. Same reason either way: text typed
    // into a conversation that is no longer the one on screen has nowhere honest to go,
    // and appending it to whatever opens next is how a thought lands in the wrong
    // conversation.
    m_input->clear();
    m_conversation = conversation;

    m_input->setPlaceholderText(placeholderText());
    reportError(QString());
    refreshEnabled();
}

bool ConversationComposer::requestSend()
{
    if (!isSendable())
        return false;

    const QString body = m_input->toPlainText();
    m_input->clear();
    refreshEnabled();
    Q_EMIT sendRequested(body);
    return true;
}

void ConversationComposer::restoreText(const QString &text)
{
    m_input->setPlainText(text);
    m_input->setFocus();
    refreshEnabled();
}

void ConversationComposer::reportError(const QString &text)
{
    m_error->setText(text);
    // Hidden rather than cleared: a widget's size hint changing under a layout is how a
    // pane jumps while you are typing in it. Empty and hidden reads the same and does
    // not move.
    m_error->setVisible(!text.isEmpty());
}

void ConversationComposer::reportStatus(const QString &text)
{
    m_status->setText(text);
}

QString ConversationComposer::statusText() const
{
    return m_status->text();
}

QString ConversationComposer::errorText() const
{
    return m_error->text();
}

bool ConversationComposer::eventFilter(QObject *watched, QEvent *event)
{
    // Enter sends, Shift+Enter breaks the line. Wave did this, and it is why a
    // conversation reads as one continuous document rather than a stack of messages:
    // the common case is one keystroke and the exception is a modifier.
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        const bool isReturn = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (isReturn && !(key->modifiers() & Qt::ShiftModifier)) {
            requestSend();
            return true; // Consumed: the field must not also gain a newline.
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ConversationComposer::refreshEnabled()
{
    m_send->setEnabled(isSendable());
    // The input stays *enabled* even when there is no conversation, so it can be
    // focused and its placeholder read. Disabling it would make "you cannot post here"
    // and "you cannot type at all" the same grey box.
    m_input->setReadOnly(!isWritable());
}

} // namespace Wave
