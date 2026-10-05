// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QWidget>

class QLabel;
class QStackedWidget;

namespace Wave
{

/// The right pane: the header of the open conversation and its body.
///
/// ## Why it renders a header and not blocks
///
/// T-101's brief is "read-only over empty state". Rendering blocks is T-103 and
/// rendering structure from the manifest is ADR 0006's job; doing either here
/// would put it in the wrong task and produce something that looks like stage 1
/// while skipping the part that makes stage 1 hard.
///
/// So this pane shows what a conversation *is* — title, participants, creator —
/// and, below it, an honest statement of what is not rendered yet. The empty
/// states name the missing subsystem instead of showing a mock conversation,
/// because a mock is indistinguishable from the finished thing and this repo has
/// already lost a session to that.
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

private:
    void buildUi();
    void showNothing();

    QLabel *m_title = nullptr;
    QLabel *m_participants = nullptr;
    QLabel *m_creator = nullptr;
    QLabel *m_bodyNotice = nullptr;
    QStackedWidget *m_stack = nullptr;
    QWidget *m_openPage = nullptr;
    QWidget *m_emptyPage = nullptr;

    std::optional<ConversationView> m_view;
};

} // namespace Wave
