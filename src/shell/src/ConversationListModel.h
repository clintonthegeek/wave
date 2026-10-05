// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationFilter.h"
#include "wave/ConversationSource.h"

#include <QList>
#include <QString>

#include <QAbstractItemModel>

namespace Wave
{

/// The middle pane's rows: `ConversationSource`'s list, filtered.
///
/// ## Why a model and not a widget loop
///
/// The list is a projection and `conversationsChanged` is its invalidation rule
/// (ADR 0007). A `QListWidget` filled in a loop is the same projection with the
/// rule spread across a widget's internals, and it is where "the list is stale"
/// bugs come from. A model has one `rebuild` path, so a conversation that
/// arrives, is renamed, changes participants or moves in the ordering all take
/// the same trip through it.
///
/// ## What it does not do
///
/// It holds a copy of the source's list, which makes it a *cache*. It is
/// legitimate precisely because it is a cache over an interface with an
/// invalidation signal, and it is discarded and rebuilt on every change rather
/// than patched — a list is small and correctness is cheaper than a diff. It
/// never writes, and it holds no conversation state the log does not.
class ConversationListModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        /// The `ConversationId`, as a `QString`. The one role a selection handler
        /// must use: everything else is presentation and may be reformatted.
        ConversationIdRole = Qt::UserRole + 1,
        /// The conversation's own title, possibly empty. An untitled conversation
        /// is empty here rather than given a placeholder string, so the log stays
        /// the only source of what it is called.
        TitleRole,
        /// §3.1's member list.
        ParticipantsRole,
        /// The conversation's `seq_high_water`, for a stable secondary ordering.
        LastActivityRole,
        /// The source's unread verdict. Carried, never recomputed — see
        /// ConversationSource.h.
        UnreadRole,
        /// The whole `ConversationSummary`, as a `QVariant`.
        ///
        /// So a delegate can paint a whole row without knowing which model it is
        /// painting. The alternative — a role per field — puts the row's *structure*
        /// in the model's role list, and then adding a third line to a row is a
        /// change to the model's public surface rather than to the delegate.
        SummaryRole,
        /// The digest's excerpt. For assertions and for anything that wants the text
        /// without the whole summary.
        DigestTextRole,
        /// The address whose colour the digest line is drawn in.
        DigestAuthorRole,
        /// Which kind of change the digest describes, as an int. `None` and "a
        /// change with no text" are different rows, and a test needs to tell them
        /// apart without re-deriving the verb.
        DigestKindRole,
    };

    /// Takes a source it does not own; `source` must outlive this model. With no
    /// source the model is empty, which is a valid state and not an error.
    explicit ConversationListModel(QObject *parent = nullptr);
    ~ConversationListModel() override;

    void setSource(ConversationSource *source);
    ConversationSource *source() const { return m_source; }

    /// The filter and search text currently narrowing the rows. Emits
    /// `filterChanged`, which the pane uses to re-title itself — "All waves" and
    /// "Inbox" are different lists and the user is told which one is showing.
    void setFilter(ConversationFilter filter);
    ConversationFilter filter() const { return m_filter; }

    void setSearchText(const QString &text);
    QString searchText() const { return m_searchText; }

    /// The `ConversationSummary` at `row`, or nothing when the row is out of
    /// range. The pane reads rows through this rather than through role data, so
    /// a role mismatch cannot produce two different answers.
    std::optional<ConversationSummary> summaryAt(int row) const;

    /// The row showing `conversation`, or -1.
    ///
    /// Exists so the pane can answer "is the open conversation still in the list"
    /// by identity rather than by row index. A row index is invalidated by any
    /// rebuild, so checking `currentIndex()` after a model reset always reports
    /// "nothing selected" — and a pane that treated that as its answer would clear
    /// a selection it should have kept, and would miss one it should have dropped.
    int rowOfConversation(const ConversationId &conversation) const;

    // QAbstractListModel
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

Q_SIGNALS:
    /// The visible set changed such that the current selection may no longer
    /// exist. The pane clears its selection rather than leaving a row index
    /// pointing at a different conversation — the same class of bug as a stale
    /// pointer, and the selection must not silently follow the row.
    void selectionInvalidated();

    /// The filter narrowing the rows changed.
    void filterChanged(ConversationFilter filter);

private:
    void rebuild();

    ConversationSource *m_source = nullptr;
    ConversationFilter m_filter = ConversationFilter::AllConversations;
    QString m_searchText;

    /// The source's list, and the rows currently surviving the filter. Two lists
    /// rather than one so a filter change does not require re-querying the
    /// source — the source may be a store, and re-reading it on every keystroke
    /// of the search field would be a store round-trip per character.
    QList<ConversationSummary> m_all;
    QList<ConversationSummary> m_visible;
};

} // namespace Wave
