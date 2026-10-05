// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationListDelegate.h"

#include "ConversationListModel.h"

#include <QApplication>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionViewItem>

namespace Wave
{

ConversationListDelegate::ConversationListDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

ConversationListDelegate::~ConversationListDelegate() = default;

std::optional<ConversationRow> ConversationListDelegate::rowFor(const QModelIndex &index, int width) const
{
    if (!index.isValid())
        return std::nullopt;

    // Through the model rather than through a cast to `ConversationListModel`: the delegate
    // must not know which model it is painting, or the seam `ConversationListModel` sits on
    // stops being a seam. An invalid cast returns a default summary, whose digest is `None`, and
    // that would render as an empty row rather than as a failure.
    const ConversationSummary summary =
        index.data(ConversationListModel::SummaryRole).value<ConversationSummary>();
    if (summary.id.isNull())
        return std::nullopt;

    return m_layout.build(summary, width);
}

QSize ConversationListDelegate::sizeHint(const QStyleOptionViewItem &option,
                                         const QModelIndex &index) const
{
    // `option.rect.width()`, and this is the load-bearing three words. A delegate that guessed
    // a width measures a wrapped title at the wrong one and every row is the wrong height —
    // `ONBOARDING.md` § Traps, the word-wrapped-label trap, one level out. `option.rect` is the
    // width the view granted; when the view has not laid out yet it is 0 and
    // `ConversationRowLayout::fallbackWidth` stands in, which is a placeholder rather than a
    // promise.
    const int width = option.rect.width() > 0 ? option.rect.width()
                                              : option.widget ? option.widget->width()
                                                              : ConversationRowLayout::fallbackWidth;

    const std::optional<ConversationRow> row = rowFor(index, width);
    if (!row.has_value())
        return QSize(width, 0);

    // The width is answered as the view gave it, so `QListView` does not re-measure: returning
    // 0 here makes the view fall back to its own guess, and that is the guess this delegate
    // exists to replace.
    return QSize(width, row->height);
}

void ConversationListDelegate::paint(QPainter *painter,
                                     const QStyleOptionViewItem &option,
                                     const QModelIndex &index) const
{
    if (!painter)
        return;

    const int width = option.rect.width() > 0 ? option.rect.width() : ConversationRowLayout::fallbackWidth;
    const std::optional<ConversationRow> row = rowFor(index, width);
    m_lastPainted = row;
    if (!row.has_value())
        return;

    // The selection and hover states are the style's business, and they are painted first so
    // the text goes on top. `QStyledItemDelegate::paint` is deliberately not called: it would
    // draw the display role — the title — as a single centred line on top of ours.
    QStyleOptionViewItem opt = option;
    opt.text.clear();
    opt.widget->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

    painter->save();
    paintRow(painter, *row, option.rect, option.palette, option.state & QStyle::State_Selected);
    painter->restore();
}

void ConversationListDelegate::paintRow(QPainter *painter,
                                        const ConversationRow &row,
                                        const QRect &rect,
                                        const QPalette &colours,
                                        bool selected) const
{
    const ConversationRowLayout::Metrics metrics = m_layout.metrics();

    int y = rect.top() + metrics.paddingVertical;
    const int left = rect.left() + metrics.paddingHorizontal;

    // Text colour: the selection's, when selected, and the digest's own colour otherwise. Read
    // from the palette rather than hard-coded so a dark theme is dark rather than black-on-black,
    // which is the failure a hard-coded colour produces and no test would see.
    const QColor baseColour =
        selected ? colours.highlightedText().color() : colours.text().color();

    // Swatches, at the first title line.
    int x = left;
    if (!row.chipColors.isEmpty()) {
        const int diameter = metrics.chipSize;
        for (const QColor &colour : std::as_const(row.chipColors)) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(colour);
            painter->drawEllipse(QRect(x, y + 2, diameter, diameter));
            x += diameter + metrics.chipSpacing;
        }
        x += metrics.chipToText;
    }

    // The title. Drawn line by line rather than through a `QTextLayout` because the layout has
    // already decided where the breaks and the ellipsis go, and re-running it here could put the
    // ellipsis somewhere else.
    painter->setFont(m_layout.titleFont(row.titleBold));
    const QFontMetrics titleMetrics(m_layout.titleFont(row.titleBold));
    for (const QString &line : row.titleLines) {
        painter->setPen(baseColour);
        painter->drawText(QRect(x, y, rect.right() - x, titleMetrics.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, line);
        y += titleMetrics.height();
    }

    if (row.chipsOmitted > 0) {
        // The count, after the last swatch and below it, so it does not push the title along for
        // a fact most rows will never have.
        painter->setFont(m_layout.digestFont());
        const QFontMetrics digestMetrics(m_layout.digestFont());
        painter->setPen(selected ? baseColour : colours.mid().color());
        painter->drawText(QRect(left, y + 2, metrics.chipSize + 8, digestMetrics.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("+%1").arg(row.chipsOmitted));
    }

    if (!row.digestPresent)
        return;

    y += metrics.spacing;
    painter->setFont(m_layout.digestFont());
    const QFontMetrics digestMetrics(m_layout.digestFont());
    // The actor's colour, unless the row is selected — a highlight is a background change and
    // the digest would vanish into it. Readability wins over the colour, and the colour is
    // still there when the row is not selected, which is the state a reader is actually
    // scanning.
    const QColor digestColour = selected ? baseColour : row.digestColor;
    if (!digestColour.isValid())
        return; // no actor, so no colour to claim: draw nothing rather than a placeholder
    painter->setPen(digestColour);
    painter->drawText(QRect(left, y, rect.width() - 2 * metrics.paddingHorizontal, row.digestHeight),
                      Qt::AlignLeft | Qt::AlignVCenter, row.digestText);
}

} // namespace Wave