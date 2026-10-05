// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationFilter.h"

#include <QList>
#include <QString>

#include <QAbstractListModel>

namespace Wave
{

/// The left pane's rows: the registered navigation sections.
///
/// ## Why this is a model of a closed list
///
/// The sections are `ConversationFilter`'s members, so the list is a fact about
/// the protocol's navigation model rather than a display arrangement. Building it
/// from the enum means a section cannot exist in the pane without existing in
/// `applyConversationFilter` — which is the point of making that enum closed.
///
/// `registered()` exists because `CreatedByMe` is *defined* but not yet
/// *shown*: see the note in `ConversationFilter.h` about the summary carrying no
/// creator. A section that is on screen and does nothing is worse than a section
/// that is absent, so the pane lists only what answers.
class NavigationSectionsModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        FilterRole = Qt::UserRole + 1,
        TitleRole,
    };

    explicit NavigationSectionsModel(QObject *parent = nullptr);
    ~NavigationSectionsModel() override;

    /// The sections this build shows, in display order. Read by the pane and by
    /// tests; the one place the decision is made.
    static QList<ConversationFilter> registered();

    /// The row carrying `filter`, or -1. `-1` rather than a null optional because
    /// a row index is what the selection API speaks, and a caller has to handle
    /// absence either way.
    int rowForFilter(ConversationFilter filter) const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

private:
    QList<ConversationFilter> m_sections;
};

} // namespace Wave
