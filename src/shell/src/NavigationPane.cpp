// SPDX-License-Identifier: GPL-3.0-or-later
#include "NavigationPane.h"

#include "NavigationSectionsModel.h"

#include <KLocalizedString>

#include <QIcon>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QVBoxLayout>

namespace Wave
{

namespace
{

/// Wave's left pane is a fixed-width column of small, scannable rows with a
/// search field above them. 190 px is what the section labels need plus the
/// scrollbar; wider and the middle pane loses the room it needs to be useful.
constexpr int NavigationPaneWidth = 190;

} // namespace

NavigationPane::NavigationPane(QWidget *parent)
    : QWidget(parent)
{
    buildUi();
}

NavigationPane::~NavigationPane() = default;

void NavigationPane::buildUi()
{
    setObjectName(QStringLiteral("navigationPane"));
    setMaximumWidth(NavigationPaneWidth * 2);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Wave put search at the top of the left column rather than in a menu, because
    // results land there. The accessible name is on the label, not the field, so
    // a screen reader announces it once.
    m_searchLabel = new QLabel(i18n("Search"), this);
    m_searchLabel->setObjectName(QStringLiteral("navigationSearchLabel"));
    m_searchLabel->setContentsMargins(6, 6, 6, 2);

    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("navigationSearchField"));
    m_search->setClearButtonEnabled(true);
    m_search->setPlaceholderText(i18n("Search waves"));
    m_search->setAccessibleName(i18n("Search waves"));
    // Wave's search is incremental and undelayed. A debounce belongs to stage 8,
    // when search touches the event history rather than a list already in memory;
    // a timer here would be a guess about a cost that does not exist yet.

    m_sections = new QListView(this);
    m_sections->setObjectName(QStringLiteral("navigationSectionList"));
    m_sections->setModel(new NavigationSectionsModel(this));
    m_sections->setSelectionMode(QAbstractItemView::SingleSelection);
    m_sections->setUniformItemSizes(true);
    m_sections->setFrameShape(QFrame::NoFrame);
    // Fixed-width rows, so a long translated label does not resize the pane and
    // push the middle column around on every launch. There is no header because
    // `QListView` has none: the sections are self-describing rows.
    m_sections->setIconSize(QSize(16, 16));
    m_sections->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_results = new QListWidget(this);
    m_results->setObjectName(QStringLiteral("navigationSearchResults"));
    m_results->setFrameShape(QFrame::NoFrame);
    m_results->hide();

    layout->addWidget(m_searchLabel);
    layout->addWidget(m_search);
    layout->addSpacing(4);
    layout->addWidget(m_sections, 1);
    layout->addWidget(m_results, 1);

    connect(m_search, &QLineEdit::textChanged,
            this, [this](const QString &text) {
                m_results->clear();
                m_results->setVisible(!text.trimmed().isEmpty());
                m_sections->setVisible(text.trimmed().isEmpty());
                Q_EMIT searchTextChanged(text);
            });
    connect(m_results, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (!item)
            return;
        const QVariant data = item->data(Qt::UserRole);
        Q_EMIT searchResultActivated(ConversationId{data.toString()},
                                     Seq{item->data(Qt::UserRole + 1).toLongLong()});
    });

    // The selection follows the model, and the model is the source of truth for
    // what a row *is*. Reading the row back through FilterRole rather than
    // remembering an index means a row inserted above the selection does not
    // change which section is active.
    connect(m_sections->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex &current) {
                if (!current.isValid())
                    return;
                const auto filter =
                    static_cast<ConversationFilter>(current.data(NavigationSectionsModel::FilterRole).toInt());
                if (filter == m_filter)
                    return;
                m_filter = filter;
                Q_EMIT filterChanged(filter);
            });

    // Start on the first registered section, so the pane is never in the state
    // "nothing selected", which would show every conversation under no heading.
    auto *sectionsModel = qobject_cast<NavigationSectionsModel *>(m_sections->model());
    const QList<ConversationFilter> registered = NavigationSectionsModel::registered();
    if (!registered.isEmpty()) {
        const QModelIndex first = sectionsModel->index(sectionsModel->rowForFilter(registered.first()), 0);
        m_sections->setCurrentIndex(first);
        m_filter = registered.first();
    }
}

void NavigationPane::setFilter(ConversationFilter filter)
{
    auto *sectionsModel = qobject_cast<NavigationSectionsModel *>(m_sections->model());
    if (!sectionsModel)
        return;

    const int row = sectionsModel->rowForFilter(filter);
    if (row < 0) {
        // A filter this build does not show. Say so rather than silently moving
        // the selection to something else — a caller asking for a section that
        // does not exist should learn that it does not exist, and the pane's
        // filter is left alone.
        qWarning("wave: no navigation section for filter '%s'",
                 qPrintable(conversationFilterId(filter)));
        return;
    }

    // Already selected, so nothing changes and nothing is emitted. Checked before
    // touching `m_filter`, because `m_filter` is set by the currentChanged handler
    // and assigning it here as well would make that handler see no change and stay
    // silent — the filter would move with no signal and the middle pane would keep
    // showing the previous list under the new pane selection.
    if (filter == m_filter)
        return;

    // Goes through the view, so the selection and the filter cannot disagree. The
    // handler sets `m_filter` and emits; this method deliberately does not, or the
    // handler would compare against the value just written and suppress the signal.
    m_sections->setCurrentIndex(sectionsModel->index(row, 0));
}

QString NavigationPane::searchText() const
{
    return m_search->text();
}

void NavigationPane::setSearchText(const QString &text)
{
    m_search->setText(text);
}

void NavigationPane::setSearchResults(const QList<SearchResult> &results)
{
    m_results->clear();
    for (const SearchResult &result : results) {
        auto *item = new QListWidgetItem(result.snippet, m_results);
        item->setData(Qt::UserRole, result.conversation.value);
        item->setData(Qt::UserRole + 1, QVariant::fromValue<qlonglong>(result.seq.value));
        item->setToolTip(result.snippet);
    }
}

void NavigationPane::focusSearch()
{
    m_search->setFocus(Qt::ShortcutFocusReason);
    m_search->selectAll();
}

} // namespace Wave
