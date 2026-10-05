// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationListModel.h"

namespace Wave
{

namespace
{

/// The visible rows reduced to their identities.
///
/// Used to decide whether the *set* changed, so a rebuild that keeps the count but
/// swaps a member is still recognised as a change. Comparing ids rather than whole
/// rows for this purpose is deliberate: a title change is not a membership change
/// and must not invalidate a selection, while an id change is exactly that.
QStringList visibleIds(const QList<ConversationSummary> &rows)
{
    QStringList ids;
    ids.reserve(rows.size());
    for (const ConversationSummary &row : rows)
        ids.append(row.id.value);
    return ids;
}

} // namespace

ConversationListModel::ConversationListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

ConversationListModel::~ConversationListModel() = default;

void ConversationListModel::setSource(ConversationSource *source)
{
    if (m_source == source)
        return;

    if (m_source)
        m_source->disconnect(this);

    m_source = source;
    if (m_source) {
        // Both signals, because both things can happen: a conversation arrives or
        // is renamed (list changed), and an open conversation gains a block
        // (content changed). Connecting to only one leaves the middle pane
        // disagreeing with the right pane, which is the bug the two-signal shape
        // exists to prevent.
        connect(m_source, &ConversationSource::conversationsChanged,
                this, &ConversationListModel::rebuild);
        connect(m_source, &ConversationSource::conversationChanged,
                this, [this](const ConversationId &) { rebuild(); });
    }

    rebuild();
}

void ConversationListModel::setFilter(ConversationFilter filter)
{
    if (m_filter == filter)
        return;
    m_filter = filter;
    Q_EMIT filterChanged(filter);
    rebuild();
}

void ConversationListModel::setSearchText(const QString &text)
{
    if (m_searchText == text)
        return;
    m_searchText = text;
    rebuild();
}

void ConversationListModel::rebuild()
{
    // Re-read the whole list rather than diffing. A conversation list is small,
    // `conversationsChanged` is explicitly coarse, and a diff here would be a
    // second piece of state that can disagree with the source's.
    const QList<ConversationSummary> next =
        m_source ? m_source->conversations() : QList<ConversationSummary>();
    const QList<ConversationSummary> nextVisible =
        applyConversationFilter(next, m_filter, m_searchText);

    // Whether the *set of conversations* changed, not whether the row count did.
    // Same size with different members is the worse case: the row count is
    // unchanged so a count-based check reports "nothing to do", and a pane asking
    // "is my conversation still listed" would be told yes about a row now holding
    // something else.
    const bool visibleSetChanged = visibleIds(nextVisible) != visibleIds(m_visible);

    beginResetModel();
    m_all = next;
    m_visible = nextVisible;
    endResetModel();

    // Emitted *after* the reset, and this ordering is load-bearing. A listener that
    // asks the model what it now holds — which is the only correct way to ask —
    // would otherwise be answered from the pre-reset list and conclude that a
    // removed conversation was still there. The first version emitted before
    // `beginResetModel` and the selection-followed-a-vanished-row bug was
    // invisible in testing for exactly that reason.
    if (visibleSetChanged)
        Q_EMIT selectionInvalidated();
}

std::optional<ConversationSummary> ConversationListModel::summaryAt(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return std::nullopt;
    return m_visible.at(row);
}

int ConversationListModel::rowOfConversation(const ConversationId &conversation) const
{
    for (int row = 0; row < m_visible.size(); ++row) {
        if (m_visible.at(row).id == conversation)
            return row;
    }
    return -1;
}

int ConversationListModel::rowCount(const QModelIndex &parent) const
{
    // Non-empty parent means a child index is being asked about, and this model
    // is flat: those are always zero rows.
    return parent.isValid() ? 0 : m_visible.size();
}

QVariant ConversationListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return {};

    const ConversationSummary &summary = m_visible.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
    case TitleRole:
        // §4.2 leaves a never-renamed conversation's title empty. The pane
        // decides how to present that; the model does not invent a name, because
        // an invented name here would be indistinguishable from a stored one.
        return summary.title;
    case ConversationIdRole:
        return summary.id.value;
    case ParticipantsRole:
        return summary.participants;
    case LastActivityRole:
        return static_cast<qlonglong>(summary.lastActivity.value);
    case UnreadRole:
        return summary.unread;
    case SummaryRole:
        // The whole value, so a delegate needs one role rather than one per field. See the
        // role's note in the header.
        return QVariant::fromValue(summary);
    case DigestTextRole:
        return summary.digest.text;
    case DigestAuthorRole:
        return summary.digest.actor.address;
    case DigestKindRole:
        return static_cast<int>(summary.digest.kind);
    case Qt::ToolTipRole: {
        // Tooltip: who is in it, and what last happened. A row is one line of title and one of
        // digest, so a conversation with eight participants or a long excerpt needs somewhere
        // to be read in full.
        QStringList lines;
        if (!summary.participants.isEmpty())
            lines.append(summary.participants.join(QStringLiteral(", ")));
        if (!summary.digest.text.isEmpty())
            lines.append(QStringLiteral("%1: %2").arg(summary.digest.actor.address, summary.digest.text));
        else if (summary.digest.kind != ConversationDigest::Kind::None)
            lines.append(summary.digest.actor.address);
        return lines.join(QLatin1Char('\n'));
    }
    default:
        return {};
    }
}

QHash<int, QByteArray> ConversationListModel::roleNames() const
{
    return {
        {Qt::DisplayRole, QByteArrayLiteral("display")},
        {TitleRole, QByteArrayLiteral("title")},
        {ConversationIdRole, QByteArrayLiteral("conversationId")},
        {ParticipantsRole, QByteArrayLiteral("participants")},
        {LastActivityRole, QByteArrayLiteral("lastActivity")},
        {UnreadRole, QByteArrayLiteral("unread")},
        {SummaryRole, QByteArrayLiteral("summary")},
        {DigestTextRole, QByteArrayLiteral("digestText")},
        {DigestAuthorRole, QByteArrayLiteral("digestAuthor")},
        {DigestKindRole, QByteArrayLiteral("digestKind")},
    };
}

} // namespace Wave
