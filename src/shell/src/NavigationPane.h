// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationFilter.h"
#include "wave/ConversationSearch.h"
#include "wave/Types.h"

#include <QString>

#include <QWidget>

class QLabel;
class QLineEdit;
class QListView;
class QListWidget;

namespace Wave
{

/// The left pane: a search field and the navigation sections.
///
/// ## Why the search field lives here and not in a menu
///
/// Wave's left pane was the place you looked for things, and it is where search
/// results appear. Putting the field in the left pane rather than behind a
/// `KStandardAction::find` menu action is a product choice about *where results
/// land*, not about whether the action exists — the standard action still drives
/// the field, so the keyboard shortcut and the standard key binding keep working
/// (`AGENTS.md`: `KStandardAction` where an action already exists).
///
/// ## What it does not own
///
/// It owns no conversation state and holds no filter result. It emits a filter
/// and a search string; the middle pane's model decides what those mean. A left
/// pane that also decided what "inbox" contains would be a second implementation
/// of `applyConversationFilter`.
class NavigationPane : public QWidget
{
    Q_OBJECT

public:
    explicit NavigationPane(QWidget *parent = nullptr);
    ~NavigationPane() override;

    /// The section currently selected. Defaults to `AllConversations`, so an
    /// application that never touches this shows everything.
    ConversationFilter filter() const { return m_filter; }
    void setFilter(ConversationFilter filter);

    /// The current search text, exactly as typed. Not trimmed and not
    /// case-folded here: the search field's contents are what the user sees, and
    /// normalisation belongs to whoever interprets them. Out of line because
    /// `QLineEdit` is forward-declared in this header — the panes must not drag
    /// Qt widget headers into one another's interfaces.
    QString searchText() const;
    void setSearchText(const QString &text);
    void setSearchResults(const QList<SearchResult> &results);

    /// Focuses the search field, for `KStandardAction::find` and the `/` shortcut.
    void focusSearch();

Q_SIGNALS:
    /// The selected section changed. The middle pane re-filters; nothing else.
    void filterChanged(ConversationFilter filter);

    /// The search text changed, on every keystroke. The middle pane re-filters;
    /// nothing else, and nothing is written.
    void searchTextChanged(const QString &text);
    void searchResultActivated(const Wave::ConversationId &conversation, const Wave::Seq &seq);

private:
    void buildUi();

    QLineEdit *m_search = nullptr;
    QListView *m_sections = nullptr;
    QListWidget *m_results = nullptr;
    QLabel *m_searchLabel = nullptr;
    ConversationFilter m_filter = ConversationFilter::AllConversations;
};

} // namespace Wave
