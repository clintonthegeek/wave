// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QWidget>

class QLabel;
class QStackedWidget;

namespace Wave
{

class ConversationBody;

/// The right pane: the header of the open conversation and its body.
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

private:
    void buildUi();
    void showNothing();

    QLabel *m_title = nullptr;
    QLabel *m_participants = nullptr;
    QLabel *m_creator = nullptr;
    ConversationBody *m_body = nullptr;
    QStackedWidget *m_stack = nullptr;
    QWidget *m_openPage = nullptr;
    QWidget *m_emptyPage = nullptr;

    std::optional<ConversationView> m_view;
};

} // namespace Wave
