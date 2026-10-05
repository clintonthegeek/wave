// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationRow.h"

#include "ParticipantIdentity.h"

#include <KLocalizedString>

#include <QFontMetrics>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>

namespace Wave
{

namespace
{

/// The verb a digest kind is read with.
///
/// Presentation, so it lives in the widget layer and not in the source: `ConversationDigest`
/// carries a kind and an excerpt, and a `QString` the list model had to translate back into
/// English with a substring test would be a protocol fact wearing product language.
///
/// `Body` has no verb on purpose. The excerpt *is* what was said, and a verb in front of
/// somebody's own sentence turns a paragraph into a notification. `None` has none either:
/// "nothing you may see" is not a sentence, and printing an empty verb beside an empty excerpt
/// would render as a stray space.
QString digestVerb(ConversationDigest::Kind kind)
{
    switch (kind) {
    case ConversationDigest::Kind::None:
        return QString();
    case ConversationDigest::Kind::Created:
        return i18n("created");
    case ConversationDigest::Kind::Renamed:
        return i18n("renamed to");
    case ConversationDigest::Kind::ParticipantAdded:
        return i18n("added");
    case ConversationDigest::Kind::ParticipantRemoved:
        return i18n("removed");
    case ConversationDigest::Kind::Body:
        return QString();
    case ConversationDigest::Kind::BlockDeleted:
        return i18n("deleted a paragraph");
    case ConversationDigest::Kind::BlockMoved:
        return i18n("moved a paragraph");
    }
    Q_UNREACHABLE_RETURN(QString());
}

/// One drawn line: its text, and how tall it is at the width it was laid out for.
///
/// The height is carried alongside the text because a wrapped title's height depends on the
/// width the layout granted, and a row that recomputes it can answer differently twice — which
/// is `ConversationBody`'s trailing measurement all over again.
struct DrawnLine
{
    QString text;
    int height = 0;
};

} // namespace

ConversationRow ConversationRowLayout::build(const ConversationSummary &summary, int width) const
{
    const int usable = width > 0 ? width : fallbackWidth;

    ConversationRow row;
    row.titleBold = summary.unread;

    // Chips first, because their column decides how wide the title may be. Capped, with the
    // overflow counted rather than dropped: a row of eight identical circles is not more
    // informative than four and a count, and it is wider.
    const int shown = std::min(m_metrics.maxChips, static_cast<int>(summary.participants.size()));
    row.chipsOmitted = static_cast<int>(summary.participants.size()) - shown;
    row.chipColors.reserve(shown);
    for (int i = 0; i < shown; ++i)
        row.chipColors.append(participantColor(summary.participants.at(i)));

    const int chipColumn = shown == 0 ? 0
                                     : shown * (m_metrics.chipSize + m_metrics.chipSpacing)
                                           + m_metrics.chipToText;

    // §4.2's never-renamed state is an empty title and is shown as no title. The row is still a
    // row: the chips and the digest are the conversation, so an untitled wave whose latest
    // change is a paragraph should read as that paragraph rather than as a blank line.
    const int textWidth = std::max(usable - 2 * m_metrics.paddingHorizontal - chipColumn, 24);

    const QFont titleFontValue = titleFont(summary.unread);
    const QFontMetrics titleMetrics(titleFontValue);

    int titleHeight = 0;
    if (!summary.title.isEmpty()) {
        QTextLayout layout(summary.title, titleFontValue);
        layout.setTextOption(QTextOption());
        layout.beginLayout();

        // Create up to `maxTitleLines + 1` lines and keep them all, then decide.
        //
        // Two earlier shapes were wrong. Asking `layout.lineCount(width)` does not work — the
        // method takes no width, because a line count only means anything once lines exist at
        // that width. And *peeking* by calling `createLine()` a second time and discarding the
        // result throws away the line that is drawn: with a two-line limit a three-line title
        // produced an empty list and `replace(size() - 1, …)` aborted the process. One line more
        // than the limit is enough to know whether there is a truncation, and it is kept rather
        // than peeking.
        QList<DrawnLine> laid;
        while (laid.size() <= m_metrics.maxTitleLines) {
            QTextLine line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(textWidth);
            line.setPosition(QPointF(0, 0));
            // `QTextLine` has `textStart()`/`textLength()`, not `text()`, so the substring comes
            // from the source string. Trailing whitespace goes: a line that ends at a break
            // carries it, and leaving it would make the row's text disagree with the title the
            // log holds by a space nobody asked for.
            laid.append({summary.title.mid(line.textStart(), line.textLength()).trimmed(),
                         static_cast<int>(line.height())});
        }
        layout.endLayout();

        const bool truncated = laid.size() > m_metrics.maxTitleLines;
        const int kept = truncated ? m_metrics.maxTitleLines : static_cast<int>(laid.size());
        for (int i = 0; i < kept; ++i) {
            row.titleLines.append(laid.at(i).text);
            titleHeight += laid.at(i).height;
        }

        // The ellipsis goes on the last line the row shows, so a reader can tell a short title
        // from a cut one. Without it, `maxTitleLines` silently turns "Document surface plan for
        // the revision engine" into a sentence ending mid-word — the same lie as an invented
        // "Untitled", and much harder to notice.
        //
        // Reserving room for the ellipsis is the whole trick, and the first version got it
        // wrong: the last kept line *fits* by construction, so eliding it to the text width
        // returned it unchanged and the row ended "…in old paragraphs in a" with no marker at
        // all. What was dropped here is a whole further line, so the signal has to be added, not
        // found.
        if (truncated && !row.titleLines.isEmpty()) {
            const QString ellipsis = QStringLiteral("…");
            QString last = row.titleLines.last();
            if (!last.endsWith(ellipsis)) {
                // Forced, not requested. `elidedText` only shortens a string that *overflows*,
                // and a laid-out line ends at a word boundary with slack left over — so asking
                // for it at `textWidth` returned the line unchanged, twice. What was dropped
                // here is a whole further line, so the marker has to be added: trim until the
                // ellipsis fits, then append it.
                const int room = textWidth - titleMetrics.horizontalAdvance(ellipsis);
                while (!last.isEmpty() && titleMetrics.horizontalAdvance(last + ellipsis) > room)
                    last.chop(1);
                last += ellipsis;
            }
            row.titleLines.replace(row.titleLines.size() - 1, last);
        }
    }
    row.titleHeight = titleHeight;

    // The digest, in the actor's colour. The author is the source's answer; this asks for a
    // colour by address and never decides whose change it was.
    if (summary.digest.kind != ConversationDigest::Kind::None) {
        row.digestPresent = true;
        row.digestColor = participantColor(summary.digest.actor.address);

        const QString verb = digestVerb(summary.digest.kind);
        if (verb.isEmpty())
            row.digestText = summary.digest.text;
        else if (summary.digest.text.isEmpty())
            row.digestText = verb;
        else
            row.digestText = QStringLiteral("%1 %2").arg(verb, summary.digest.text);

        // Elided to the *text* column, which is where it is painted. The source already
        // bounded the excerpt; this is the pixel-level cut the source cannot do because it does
        // not know how wide a row is.
        const QFontMetrics digestMetrics(digestFont());
        row.digestHeight = digestMetrics.height();
        row.digestText = digestMetrics.elidedText(row.digestText, Qt::ElideRight, textWidth);
    }

    row.height = 2 * m_metrics.paddingVertical + row.titleHeight
                 + (row.digestPresent ? m_metrics.spacing + row.digestHeight : 0);

    return row;
}

QFont ConversationRowLayout::titleFont(bool bold) const
{
    QFont font;
    font.setBold(bold);
    // Slightly smaller than the surrounding chrome, so a list of a dozen rows reads as a list
    // and not as twelve headings.
    font.setPointSizeF(font.pointSizeF() * 0.95);
    return font;
}

QFont ConversationRowLayout::digestFont() const
{
    QFont font;
    font.setItalic(true);
    font.setPointSizeF(font.pointSizeF() * 0.9);
    return font;
}

} // namespace Wave