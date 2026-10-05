// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationListPane.h"
#include "ConversationListModel.h"

#include <KLocalizedString>

#include <QLabel>
#include <QListView>
#include <QItemSelectionModel>
#include <QVBoxLayout>

namespace Wave
{

namespace
{

/// The heading above the list, per filter.
///
/// A function rather than a member so the two ways of asking — the string the
/// pane computes and the label the user reads — cannot be two different things.
QString headingText(ConversationFilter filter)
{
    switch (filter) {
    case ConversationFilter::AllConversations:
        return i18n("Waves");
    case ConversationFilter::Inbox:
        return i18n("Inbox");
    case ConversationFilter::CreatedByMe:
        return i18n("Created by Me");
    }
    Q_UNREACHABLE_RETURN(QString());
}

} // namespace

ConversationListPane::ConversationListPane(QWidget *parent)
    : QWidget(parent)
{
    buildUi();
}

ConversationListPane::~ConversationListPane() = default;

void ConversationListPane::buildUi()
{
    setObjectName(QStringLiteral("conversationListPane"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_heading = new QLabel(this);
    m_heading->setObjectName(QStringLiteral("conversationListHeading"));
    m_heading->setContentsMargins(8, 8, 8, 4);
    QFont headingFont = m_heading->font();
    headingFont.setBold(true);
    m_heading->setFont(headingFont);

    m_view = new QListView(this);
    m_view->setObjectName(QStringLiteral("conversationListView"));
    m_model = new ConversationListModel(this);
    m_view->setModel(m_model);
    // Single click opens, as in Wave. Double-click-to-open is a mail-client habit
    // from a world where opening is expensive; here the first click on a
    // conversation would appear to do nothing.
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setUniformItemSizes(true);
    m_view->setFrameShape(QFrame::NoFrame);
    // Wave's list is a scrolling column of rows, not a grid. There is no header
    // because `QListView` has none, which is also why the unread state has to be
    // a property of a row rather than a column of its own.
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setSpacing(0);

    layout->addWidget(m_heading);
    layout->addWidget(m_view, 1);

    setFilterInternal(m_model->filter());

    connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex &current) {
                if (m_updatingSelection)
                    return;

                const QString id =
                    current.isValid()
                        ? current.data(ConversationListModel::ConversationIdRole).toString()
                        : QString();

                if (id.isEmpty()) {
                    m_current.reset();
                    Q_EMIT conversationActivated(ConversationId{});
                    return;
                }

                m_current = ConversationId{id};
                Q_EMIT conversationActivated(*m_current);
            });

    // The heading follows the filter, so the middle pane always says which list it
    // is showing. This is the pane reacting to the left pane, not the other way
    // round: navigation decides the filter, and the list reports what it is.
    connect(m_model, &ConversationListModel::filterChanged,
            this, &ConversationListPane::setFilterInternal);

    // A row that vanishes takes the selection with it, so the right pane cannot be
    // left showing a conversation the middle pane no longer lists.
    connect(m_model, &ConversationListModel::selectionInvalidated,
            this, [this] {
                if (!m_current)
                    return;

                // Checked by *identity against the rebuilt rows*, not by asking the
                // view what is selected. `beginResetModel`/`endResetModel`
                // invalidates the view's current index, so a check on
                // `currentIndex()` after the reset always reports "nothing
                // selected" — and this handler would then clear a selection that is
                // perfectly still in the list, while equally failing to notice one
                // that is not.
                const int row = m_model->rowOfConversation(*m_current);
                if (row >= 0) {
                    // Still listed. Put the selection back on it, so a reorder or a
                    // filter change leaves the highlight on the same conversation
                    // rather than on whatever row inherited the index.
                    m_updatingSelection = true;
                    m_view->setCurrentIndex(m_model->index(row, 0));
                    m_updatingSelection = false;
                    return;
                }

                // Gone. Clear rather than let the selection follow the row: a
                // selection that silently migrates to whatever took the row is how
                // you read — or later edit — the wrong conversation.
                m_updatingSelection = true;
                m_view->selectionModel()->clear();
                m_updatingSelection = false;

                m_current.reset();
                Q_EMIT conversationActivated(ConversationId{});
            });
}

void ConversationListPane::setFilterInternal(ConversationFilter filter)
{
    m_heading->setText(headingText(filter));
}

void ConversationListPane::setSource(ConversationSource *source)
{
    m_model->setSource(source);
}

ConversationSource *ConversationListPane::source() const
{
    return m_model->source();
}

void ConversationListPane::setCurrentConversation(const std::optional<ConversationId> &conversation)
{
    m_current = conversation;

    m_updatingSelection = true;
    // Cleared through the selection model rather than `clearSelection` alone: the
    // right pane's "nothing open" state and the middle pane's highlighted row are
    // the same fact, and a selection that outlives its conversation is a lie.
    m_view->selectionModel()->clear();
    if (conversation) {
        for (int row = 0; row < m_model->rowCount(QModelIndex{}); ++row) {
            const QString id =
                m_model->index(row, 0).data(ConversationListModel::ConversationIdRole).toString();
            if (id == conversation->value) {
                m_view->setCurrentIndex(m_model->index(row, 0));
                break;
            }
        }
    }
    m_updatingSelection = false;

    Q_EMIT currentConversationChanged(m_current);
}

bool ConversationListPane::selectRow(int row)
{
    if (row < 0 || row >= m_model->rowCount(QModelIndex{}))
        return false;

    const QModelIndex index = m_model->index(row, 0);
    if (!index.isValid())
        return false;

    // Goes through `setCurrentIndex`, so the `currentChanged` handler runs and the
    // pane emits `conversationActivated` exactly as a mouse click does. A test that
    // called something more private would prove the private path works, which is
    // not the thing that has to work.
    m_view->setCurrentIndex(index);
    return true;
}

int ConversationListPane::visibleCount() const
{
    return m_model->rowCount(QModelIndex{});
}

int ConversationListPane::currentRow() const
{
    return m_view->currentIndex().row();
}

QString ConversationListPane::heading() const
{
    return headingText(m_model->filter());
}

QString ConversationListPane::renderedHeading() const
{
    return m_heading->text();
}

} // namespace Wave
