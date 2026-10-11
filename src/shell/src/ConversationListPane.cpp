// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationListPane.h"
#include "ConversationListDelegate.h"
#include "ConversationListModel.h"

#include <KLocalizedString>

#include <QLabel>
#include <QHBoxLayout>
#include <QListView>
#include <QItemSelectionModel>
#include <QPushButton>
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

    auto *headingRow = new QHBoxLayout;
    headingRow->setContentsMargins(0, 0, 0, 0);
    headingRow->setSpacing(4);

    m_heading = new QLabel(this);
    m_heading->setObjectName(QStringLiteral("conversationListHeading"));
    m_heading->setContentsMargins(8, 8, 8, 4);
    QFont headingFont = m_heading->font();
    headingFont.setBold(true);
    m_heading->setFont(headingFont);

    m_createConversation = new QPushButton(i18n("New Wave"), this);
    m_createConversation->setObjectName(QStringLiteral("createConversationButton"));
    m_createConversation->setToolTip(i18n("Create a conversation"));
    m_createConversation->setEnabled(false);
    connect(m_createConversation, &QPushButton::clicked,
            this, &ConversationListPane::createConversationRequested);
    headingRow->addWidget(m_heading, 1);
    headingRow->addWidget(m_createConversation);

    m_view = new QListView(this);
    m_view->setObjectName(QStringLiteral("conversationListView"));
    m_model = new ConversationListModel(this);
    m_view->setModel(m_model);
    // Single click opens, as in Wave. Double-click-to-open is a mail-client habit
    // from a world where opening is expensive; here the first click on a
    // conversation would appear to do nothing.
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // **Off**, and this is a coupling rather than a preference.
    //
    // `uniformItemSizes` tells the view every row is the same height so it can measure one and
    // scroll without measuring any. A digest row is two lines when the title wraps and one when
    // it does not, so the flag would make the view stretch every row to one height: a wrapped
    // title clipped, an unwrapped one padded. The suite would stay green — a test that counts
    // rows does not look at their height — and the list would look wrong in a way only a
    // screenshot finds. `ConversationListDelegate::sizeHint` answers the width the view granted,
    // which is what makes per-row heights affordable.
    m_view->setUniformItemSizes(false);
    // Wrapping is the delegate's, not the view's: the title is laid out by
    // `ConversationRowLayout` at the width it was handed, so the same wrap decides the text and
    // the height. `QListView`'s own word wrap would wrap the display role's string and leave the
    // delegate to guess a height for text it did not wrap.
    m_view->setWordWrap(false);
    m_delegate = new ConversationListDelegate(m_view);
    m_view->setItemDelegate(m_delegate);
    m_view->setFrameShape(QFrame::NoFrame);
    // Wave's list is a scrolling column of rows, not a grid. There is no header
    // because `QListView` has none, which is also why the unread state has to be
    // a property of a row rather than a column of its own.
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setSpacing(0);

    layout->addLayout(headingRow);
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
                    // The selection went away. Two very different reasons, and this handler
                    // used to treat them as one.
                    //
                    // The user deselected — in which case the wave should close.
                    //
                    // Or the model rebuilt under us and the *row* went away: `endResetModel`
                    // invalidates the view's current index, so this fires with nothing
                    // selected however still-still the conversation is. And opening an unread
                    // wave from the Inbox is exactly that: `markRead` clears the unread flag,
                    // the wave drops out of the filtered list, and the wave you had just asked
                    // to read closed itself in the same gesture. You had to click it a second
                    // time, from All Waves, to see anything at all.
                    //
                    // The question is whether the conversation still *exists*, and only the
                    // source can answer that: a list is a view of it.
                    //
                    // §3.1 makes this the security-relevant check too. `conversations()` lists
                    // what this actor may see, so a wave this actor was removed from is absent
                    // from it, and that is a genuine close — the content must leave the screen.
                    const ConversationId leaving = m_current.value_or(ConversationId{});
                    m_current.reset();
                    if (stillExists(leaving))
                        return;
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

                // Gone from *these rows*. Clear rather than let the selection follow the
                // row: a selection that silently migrates to whatever took the row is how
                // you read — or later edit — the wrong conversation.
                // Captured before `m_current` is reset: this is the identity in question, and
                // it is asked about by id rather than by position, which is the same rule the
                // rest of this class follows.
                const ConversationId gone = *m_current;

                m_updatingSelection = true;
                m_view->selectionModel()->clear();
                m_updatingSelection = false;
                m_current.reset();

                // …and then the question this handler was conflating: gone from the source,
                // or merely gone from this *filter*?
                //
                // They are different events and they need different answers. Opening an
                // unread wave from the Inbox marks it read, which drops it out of the Inbox,
                // which used to land here — and the wave you had just opened closed itself
                // in the same gesture. You had to click it again, from All Waves, to read it.
                //
                // A list is a *view* of the source, so a conversation leaving the view says
                // nothing about whether it still exists. Asking the source is one lookup and
                // it is the only thing that can answer the real question.
                //
                // §3.1 makes this the security-relevant check too: `conversations()` lists
                // what this actor may see, so a participant removed from the wave vanishes
                // from it, and that is a genuine close — the content must not stay on screen.
                if (stillExists(gone))
                    return;  // still here, just not in this list: the wave stays open

                Q_EMIT conversationActivated(ConversationId{});
            });
}

void ConversationListPane::setCanCreateConversation(bool canCreate)
{
    m_createConversation->setEnabled(canCreate);
}

bool ConversationListPane::stillExists(const ConversationId &conversation) const
{
    // A null id is the "nothing was open" case, and there is nothing to keep open.
    if (conversation.isNull() || !m_model->source())
        return false;

    const QList<ConversationSummary> all = m_model->source()->conversations();
    return std::any_of(all.cbegin(), all.cend(), [&conversation](const ConversationSummary &row) {
        return row.id == conversation;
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

std::optional<ConversationRow> ConversationListPane::renderedRow(int row) const
{
    if (!m_delegate || row < 0 || row >= m_model->rowCount(QModelIndex{}))
        return std::nullopt;

    // The *viewport* width, not the view's: the viewport is what the rows are laid out inside,
    // and the difference between them is a frame and a vertical scroll bar — which is enough to
    // change where a title wraps.
    return m_delegate->rowFor(m_model->index(row, 0), m_view->viewport()->width());
}

int ConversationListPane::renderedRowHeight(int row) const
{
    if (row < 0 || row >= m_model->rowCount(QModelIndex{}))
        return -1;
    // `visualRect` is what the view put on screen, after its own layout, its own scrollbar
    // decision and its own clipping. A delegate's `sizeHint` is a request; this is the answer.
    const QRect painted = m_view->visualRect(m_model->index(row, 0));
    return painted.height();
}

bool ConversationListPane::rowsAreUniformlySized() const
{
    return m_view->uniformItemSizes();
}

} // namespace Wave
