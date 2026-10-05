// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QColor>
#include <QFont>
#include <QList>
#include <QString>
#include <QStringList>

namespace Wave
{

/// One row of the wave list, laid out but not yet painted.
///
/// ## Why this is a value and not a delegate
///
/// `ConversationBody` set the precedent: expose *what was rendered* so a test asserts the
/// rendering rather than re-deriving it from the input. A test that recomputes the expected
/// text from the `ConversationSummary` it handed in proves the summary round-tripped, not that
/// anything was drawn — which is how a delegate that paints one line of a two-line row passes
/// its own test.
///
/// So the delegate is a thin painter over this struct, and every question about a row — is the
/// title bold, how many lines did the title wrap to, what colour is the digest, which
/// participants got a swatch — is answerable without reaching for a pixel.
///
/// ## A row is two things, and it was one before
///
/// `docs/plans/2026-10-05-stage1-document-surface.md` § T-115 is explicit: the list was "a
/// column of bare titles", and the digest is what replaces it. `wave-impetus.md` is the reason
/// that matters — if Alice edits three paragraphs and Bob adds a participant, those are all
/// new activity even though no new message exists, so a title per conversation cannot express
/// it.
struct ConversationRow
{
    /// The title, wrapped to the row's width.
    ///
    /// Empty when the conversation has no title, and that is **not** filled in with a
    /// placeholder: §4.2's never-renamed state is an empty title, and an invented name is
    /// indistinguishable from a stored one until it disagrees with the log.
    QStringList titleLines;

    /// Whether the title is drawn bold. Unread is weight, not a second column (ADR 0008) —
    /// a column of dots is something to scan *past*, and weight is something to notice.
    bool titleBold = false;

    /// Height of the drawn title lines. Separate from `height` so a caller laying a row out by
    /// hand can put the digest under the title without remeasuring.
    int titleHeight = 0;

    /// Participant swatches, in the source's join order.
    ///
    /// Capped, with the overflow counted rather than dropped, because "four colours and a
    /// count" is honest about a crowded conversation and a row of eight circles is not.
    QList<QColor> chipColors;

    /// How many participants did not get a swatch.
    int chipsOmitted = 0;

    /// The digest line, and whose colour it is drawn in. Empty when the source found nothing
    /// this actor may see — which is a different thing from a digest whose text is empty.
    QString digestText;

    /// `participantColor(digest.actor)`, or an invalid colour when there is no digest. The
    /// actor is the source's answer; the widget asks for a colour by address and never decides
    /// whose change this was.
    QColor digestColor;

    /// Whether there is a digest at all, so "no change I may see" and "a change with no text"
    /// stay distinguishable in the rendering.
    bool digestPresent = false;

    /// Height of the digest line, when there is one.
    int digestHeight = 0;

    /// The row's total height at the width it was built for. Carried rather than recomputed,
    /// for the reason `ConversationBody` measures: a wrapped title's height depends on the
    /// width the layout granted, and asking twice can give two answers.
    int height = 0;

    friend bool operator==(const ConversationRow &, const ConversationRow &) = default;
};

/// Builds a `ConversationRow` for one summary at one width.
///
/// A class rather than a free function because it holds the geometry, and the geometry has to
/// be read in two places — `sizeHint` and `paint` — and two copies of a padding constant is
/// how a row ends up painting its second line over the edge of the first.
///
/// One instance is held by the delegate and reused. It caches the `QTextLayout` for the title,
/// which is the expensive part: `QListView` asks for `sizeHint` per visible row per layout, and
/// rebuilding a text layout each time is the difference between a smooth scroll and a visible
/// stutter.
class ConversationRowLayout
{
public:
    /// What a row is allowed to occupy.
    struct Metrics
    {
        /// Above and below the content.
        int paddingVertical = 5;
        /// Between the title and the digest.
        int spacing = 2;
        /// Left of everything, and the right-hand gap before the edge.
        int paddingHorizontal = 8;
        /// Swatch diameter and the gap after each.
        int chipSize = 10;
        int chipSpacing = 3;
        /// The gap between the last swatch and the title.
        int chipToText = 6;
        /// How many participants get a swatch before the row starts counting instead.
        int maxChips = 4;
        /// A title longer than this is elided rather than given a third line. A list that grows
        /// taller without limit is a list you have to scroll to read, which is the opposite of
        /// what a digest is for.
        int maxTitleLines = 2;
    };

    /// The row for `summary` at `width` columns of pixels.
    ///
    /// `width` is the width the *view* granted, not a guess: the ONBOARDING traps are two
    /// separate lessons about exactly this, and one of them is a word-wrapped label that
    /// reported a height for a very narrow width because no width had been given yet. A
    /// non-positive width falls back to `fallbackWidth`, which is what `QStyledItemDelegate`
    /// hands over when the view has not laid out yet — and a row built at the fallback is not
    /// the row on screen, which is why `ConversationRow::height` is carried rather than
    /// recomputed.
    ConversationRow build(const ConversationSummary &summary, int width) const;

    /// Used when the view has not told us a width yet. Wide enough that a common title does
    /// not wrap, and narrow enough that it is obviously a placeholder.
    static constexpr int fallbackWidth = 320;

    /// The title's font: bold when unread, which is how ADR 0008 says unread is shown.
    QFont titleFont(bool bold) const;

    /// The digest line's font. Italic, a little smaller — it is a caption to the title, not a
    /// second entry. The colour is *not* applied here: it travels on
    /// `ConversationRow::digestColor` so that a test can assert it, and so that a
    /// stylesheet-bearing font is not a second answer to "what colour is this line".
    QFont digestFont() const;

    /// The geometry a row is built to.
    Metrics metrics() const { return m_metrics; }

private:
    Metrics m_metrics;
};

} // namespace Wave