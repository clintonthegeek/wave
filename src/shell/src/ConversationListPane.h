// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationFilter.h"
#include "wave/ConversationSource.h"

#include <QWidget>

#include <optional>

class QLabel;
class QListView;

namespace Wave
{

class ConversationListModel;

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

Q_SIGNALS:
    /// A row was activated by the user. Empty id when the open conversation is no
    /// longer in the list and the pane cleared itself, which the right pane must
    /// hear about — a stale right pane over a fresh left pane is a bug, not a
    /// cosmetic issue.
    void conversationActivated(const Wave::ConversationId &conversation);

    /// `setCurrentConversation` was called. Separate from `conversationActivated`
    /// so a programmatic restore is distinguishable from a user action.
    void currentConversationChanged(const std::optional<Wave::ConversationId> &conversation);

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
    QListView *m_view = nullptr;
    ConversationListModel *m_model = nullptr;
    std::optional<ConversationId> m_current;
    /// Whether the pane is reacting to its own `setCurrentConversation`. Without
    /// it, setting the selection programmatically re-emits
    /// `conversationActivated` and the window treats a restore as a user action.
    bool m_updatingSelection = false;
};

} // namespace Wave
