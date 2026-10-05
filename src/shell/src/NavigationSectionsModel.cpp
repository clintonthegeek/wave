// SPDX-License-Identifier: GPL-3.0-or-later
#include "NavigationSectionsModel.h"

#include <KLocalizedString>

namespace Wave
{

namespace
{

/// The translated label for a section.
///
/// Kept beside the id mapping deliberately: the section's *meaning* is in
/// `ConversationFilter`, its *name* is here, and `applyConversationFilter` cares
/// about neither. A section label that changed would not change what the inbox
/// contains, and a test should be able to assert that.
QString labelFor(ConversationFilter filter)
{
    switch (filter) {
    case ConversationFilter::AllConversations:
        return i18n("All Waves");
    case ConversationFilter::Inbox:
        return i18n("Inbox");
    case ConversationFilter::CreatedByMe:
        return i18n("Created by Me");
    }
    Q_UNREACHABLE_RETURN(QString());
}

} // namespace

NavigationSectionsModel::NavigationSectionsModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_sections(registered())
{
}

NavigationSectionsModel::~NavigationSectionsModel() = default;

QList<ConversationFilter> NavigationSectionsModel::registered()
{
    // `CreatedByMe` is absent, and deliberately. It is a member of
    // `ConversationFilter` and `applyConversationFilter` handles it — by keeping
    // nothing, because `ConversationSummary` carries no creator and this build has
    // exactly one local user, for whom the section would list everything. Listing
    // a section that filters to nothing is a control that lies; the task that can
    // answer it honestly (T-102's summary, T-108's participants) adds it here.
    //
    // This is the "intentionally stupid subsystem behind the same interface"
    // shape: the enum is the protocol fact, the registered list is what this build
    // can serve, and adding the entry is a one-line change with no re-plumbing.
    return {ConversationFilter::AllConversations, ConversationFilter::Inbox};
}

int NavigationSectionsModel::rowForFilter(ConversationFilter filter) const
{
    return m_sections.indexOf(filter);
}

int NavigationSectionsModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_sections.size();
}

QVariant NavigationSectionsModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_sections.size())
        return {};

    const ConversationFilter filter = m_sections.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
    case TitleRole:
        return labelFor(filter);
    case FilterRole:
        // The enum value itself, not its id string: the pane selects by filter and
        // must not parse text to do it.
        return static_cast<int>(filter);
    case Qt::ToolTipRole:
        return conversationFilterId(filter);
    default:
        return {};
    }
}

QHash<int, QByteArray> NavigationSectionsModel::roleNames() const
{
    return {
        {Qt::DisplayRole, QByteArrayLiteral("display")},
        {TitleRole, QByteArrayLiteral("title")},
        {FilterRole, QByteArrayLiteral("filter")},
    };
}

} // namespace Wave
