// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationFilter.h"
#include "wave/ConversationSource.h"

#include <QWidget>

#include <optional>

class QLabel;
class QListView;
class QPushButton;

namespace Wave
{

class ConversationListDelegate;
class ConversationListModel;

/// One row of the list, as painted.
struct ConversationRow;

/// The middle pane: the conversation list and the inbox.
///
/// The inbox is not a separate pane. In Wave it is the same list, filtered to
/// activity you have not seen, and the left pane's `Inbox` section is what
/// selects it. A second pane would mean the same conversation list exists twice
/// and the two could disagree about which rows are unread.
///
/// `ConversationListModel` owns the rows; this owns the selection and reports it.
class ConversationListPane : public QWidget
{
    Q_OBJECT

public:
    explicit ConversationListPane(QWidget *parent = nullptr);
    ~ConversationListPane() override;

    /// Takes a source it does not own; `source` must outlive this pane.
    void setSource(ConversationSource *source);
    ConversationSource *source() const;

    ConversationListModel *model() const { return m_model; }

    /// The open conversation, or nothing. Setting it updates the selection and
    /// emits `currentConversationChanged` — restoring an open conversation is a
    /// state change like any other, and the right pane has to hear about it.
    void setCurrentConversation(const std::optional<ConversationId> &conversation);
    std::optional<ConversationId> currentConversation() const { return m_current; }

    /// How many rows are visible. A named count so a test can assert it without
    /// counting Qt's rows by hand, and so the count has one meaning in this
    /// codebase: rows surviving the filter, not rows the source holds. Out of line
    /// because `QAbstractItemModel` is not included here.
    int visibleCount() const;

    /// Selects row `row` and reports it, exactly as a click does. Present so a
    /// test drives the real selection path rather than a private one.
    bool selectRow(int row);

    /// The row currently selected, or -1. Used by the pane's own tests to check
    /// that a conversation vanishing from the list took the selection with it.
    int currentRow() const;

    /// The heading shown above the list. Changes with the filter, because "All
    /// waves" and "Inbox" are different lists and saying which one is showing is
    /// the difference between a filter and a mystery.
    QString heading() const;

    /// The heading text as rendered. `heading()` is what the pane computes and
    /// this is what a user sees; a test asserts the second.
    QString renderedHeading() const;

    /// The row at `row`, as painted, at the width the view actually granted.
    ///
    /// "As painted" is the whole claim, and it is why this asks the *delegate* rather than
    /// building a `ConversationRow` itself: a test that built its own would be testing
    /// `ConversationRowLayout` and never the widget. Empty when `row` is out of range or when
    /// the view has not been laid out — the second case is why a caller that means to read what
    /// is on screen has to show the window and give the event loop a turn first, which is
    /// `ONBOARDING.md` § Traps, first item, exactly.
    std::optional<ConversationRow> renderedRow(int row) const;

    /// The height the view granted `row`, which is the height it is drawn at.
    ///
    /// From the view rather than from the delegate's `sizeHint`, because the question is what
    /// is on screen and the view is what puts it there. `-1` for a row that is not there.
    int renderedRowHeight(int row) const;

    /// The list view itself.
    ///
    /// Exposed for one reason: a test that wants to paint through the delegate needs the widget
    /// the delegate is installed on, and reaching it through `findChild` by object name would be
    /// the widget-tree-by-string approach `ONBOARDING.md` § Traps warns about. Read-only use —
    /// a test that selected or scrolled from here would be testing Qt.
    QListView *listView() const { return m_view; }
    QPushButton *createConversationButton() const { return m_createConversation; }
    void setCanCreateConversation(bool canCreate);

    /// Whether the view believes every row is the same height.
    ///
    /// Exposed because it is a load-bearing coupling rather than a preference, and a flag is
    /// not visible in a screenshot: `uniformItemSizes` on makes a two-line title clipped and a
    /// one-line title padded, and every test that counts rows stays green.
    bool rowsAreUniformlySized() const;

Q_SIGNALS:
    /// A row was activated by the user. Empty id when the open conversation is no
    /// longer in the list and the pane cleared itself, which the right pane must
    /// hear about — a stale right pane over a fresh left pane is a bug, not a
    /// cosmetic issue.
    void conversationActivated(const Wave::ConversationId &conversation);

    /// `setCurrentConversation` was called. Separate from `conversationActivated`
    /// so a programmatic restore is distinguishable from a user action.
    void currentConversationChanged(const std::optional<Wave::ConversationId> &conversation);

    /// The user requested a new conversation. The window handles the write
    /// because it owns the `ConversationWriter` capability.
    void createConversationRequested();

private:
    void buildUi();

    /// Whether `conversation` is still one the source lists — i.e. still exists, still
    /// visible to this actor — regardless of whether the current *filter* shows it.
    ///
    /// The distinction the whole pane turns on. "Not in these rows" is a fact about the view;
    /// "not in the source" is a fact about the world. Opening a wave from the Inbox makes the
    /// first true and leaves the second false, and the wave must stay open.
    bool stillExists(const ConversationId &conversation) const;

    /// Re-titles the pane for `filter`. A slot rather than inline work, because the
    /// model emits `filterChanged` and the heading is this pane's business — the
    /// model has no opinion about how a list is labelled.
    void setFilterInternal(ConversationFilter filter);

    QLabel *m_heading = nullptr;
    QPushButton *m_createConversation = nullptr;
    QListView *m_view = nullptr;
    /// The delegate that paints each row. Held so the pane can answer "what does this row show"
    /// by asking the thing that draws it.
    ConversationListDelegate *m_delegate = nullptr;
    ConversationListModel *m_model = nullptr;
    std::optional<ConversationId> m_current;
    /// Whether the pane is reacting to its own `setCurrentConversation`. Without
    /// it, setting the selection programmatically re-emits
    /// `conversationActivated` and the window treats a restore as a user action.
    bool m_updatingSelection = false;
};

} // namespace Wave
