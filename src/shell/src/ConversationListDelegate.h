// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConversationRow.h"

#include <QPalette>
#include <QStyledItemDelegate>

namespace Wave
{

/// Paints a `ConversationRow`.
///
/// ## Why a delegate at all
///
/// `QListView`'s default delegate draws one string per row, which is why the middle pane was a
/// column of bare titles and why T-115 needed replacing. A delegate is the only place in a
/// `QListView` that can draw two lines, a row of swatches, and two different colours.
///
/// ## It paints; it does not decide
///
/// Every fact this draws arrives on the `ConversationRow`, built by `ConversationRowLayout`
/// from one `ConversationSummary`. The delegate reads colours, decides nothing about meaning,
/// and holds no state beyond the layout object it asks. That split is what lets the tests assert
/// a row's content without reaching for a pixel — see `ConversationRow`'s header for why that
/// matters here.
///
/// ## `uniformItemSizes` must be off
///
/// A row's height depends on whether its title wrapped, so rows differ. `uniformItemSizes` says
/// they do not, and the view then measures one row and stretches every row to match — so a
/// two-line title is clipped and a one-line title wastes the space. `ConversationListPane` turns
/// it off for exactly this reason, and that is a load-bearing coupling rather than a preference:
/// turning it back on would not look wrong in a test that counted rows.
class ConversationListDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    explicit ConversationListDelegate(QObject *parent = nullptr);
    ~ConversationListDelegate() override;

    // QStyledItemDelegate
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

    /// The row for `index` at `width`, or nothing when the index holds no summary.
    ///
    /// The delegate's own view of the row, exposed so a test can assert what is painted rather
    /// than recomputing it. Asking the delegate is the point: a test that built its own
    /// `ConversationRow` would be testing `ConversationRowLayout` twice.
    std::optional<ConversationRow> rowFor(const QModelIndex &index, int width) const;

    /// The row most recently painted, at the width it was painted for.
    ///
    /// Kept because `paint` is the one place the *granted* width exists, and a row built at any
    /// other width is not the row on screen. This is the ONBOARDING trap about measuring a
    /// widget, in a form where the measurement is invisible: nothing about a delegate's input is
    /// inspectable afterwards.
    std::optional<ConversationRow> lastPaintedRow() const { return m_lastPainted; }

private:
    /// Draws the title, digest and swatches for `row` into `rect`.
    ///
    /// `colours` is passed in rather than read off the painter: `QPaintDevice` has no palette,
    /// and reading one from a widget instead would make the delegate depend on there being a
    /// widget — which is false whenever something else paints a row, and the result would be a
    /// hard-coded black rather than an error.
    void paintRow(QPainter *painter,
                  const ConversationRow &row,
                  const QRect &rect,
                  const QPalette &colours,
                  bool selected) const;

    ConversationRowLayout m_layout;

    /// Only for the benefit of a test that needs the granted width. Not used by `paint`, which
    /// takes its width from the option.
    mutable std::optional<ConversationRow> m_lastPainted;
};

} // namespace Wave