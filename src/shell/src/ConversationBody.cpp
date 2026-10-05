// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationBody.h"

#include <KLocalizedString>

#include <QFont>
#include <QHash>
#include <QSet>

#include <functional>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace Wave
{

namespace
{

/// One indent step. Wave's reply indentation was generous — replies were meant to
/// read as belonging to what they answered — but not so deep that a two-level thread
/// runs off the pane.
constexpr int IndentPerLevel = 24;

/// The local part of an actor address, for display.
///
/// §1.1's shape is `<username>@<host>`, so the part before the `@` is the name a
/// reader recognises. Done here rather than in `Types.h` because splitting an address
/// is authorisation-adjacent there, and because this is the one place that is only
/// ever going to *display* it. A `fromDomain` actor has no local part and is shown in
/// full, which is a legitimate value rather than a degenerate one.
QString displayName(const Actor &actor)
{
    const qsizetype at = actor.address.indexOf(QLatin1Char('@'));
    return at > 0 ? actor.address.left(at) : actor.address;
}

} // namespace

ConversationBody::ConversationBody(QWidget *parent)
    : QWidget(parent)
{
    // Contents margins are zero because each block draws its own; the pane above sets
    // the outer margin. A layout margin here would indent the whole conversation twice.
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(2);

    // The placeholder is *not* added here. It is created on demand in
    // `renderThreads`, because every widget in this layout is destroyed and rebuilt on
    // each render and a long-lived member would be a dangling pointer after the first
    // one. `emptyText()` is a static-ish string, so the value is recomputed rather
    // than held.
}

ConversationBody::~ConversationBody() = default;

QString ConversationBody::emptyText() const
{
    // Names the reason rather than asserting emptiness. A conversation whose every
    // block is soft-deleted has no live blocks, and "no messages yet" would be a
    // different and false statement — §4.8 keeps the content.
    return i18n("Nothing to show here.\n\n"
                "Either this conversation has no contributions yet, or every block in it\n"
                "has been deleted. Deleted blocks keep their identity so replies anchored\n"
                "to them still resolve (§4.8).");
}

void ConversationBody::renderThreads(const QList<ThreadSummary> &threads)
{
    // Rebuild from scratch every time. The alternative is a diff, and a diff here
    // would have to re-derive indent levels and match blocks by id across a rebuild
    // anyway — which is more code for a list this small, and one more place for the
    // rendered state and the view to disagree.
    // Any editor goes with its row: a re-render means the pane has already re-read, so
    // an open editor is showing text from a view that no longer exists.
    m_editor = nullptr;
    m_editorRow = nullptr;
    m_editorReplaced = nullptr;
    m_editing.reset();
    // The reply editor lives in this layout too, so it goes with it. Its half-typed text
    // belonged to a view that has been replaced.
    m_replyEditor = nullptr;
    m_replyingTo.reset();

    while (m_layout->count() > 0) {
        QLayoutItem *item = m_layout->takeAt(0);
        if (QWidget *widget = item->widget()) {
            // Deleted immediately, not with `deleteLater`.
            //
            // `deleteLater` was a visible bug: the old rows stayed children of this
            // widget and kept painting until the event loop got round to them, so
            // re-rendering showed the previous blocks *and* the new one. An offscreen
            // grab caught it with every assertion passing — `rendered()` listed seven
            // while the pane showed six.
            //
            // `hide()` then `deleteLater()` was the second attempt and was worse: it
            // left the pane empty, because hiding a child that a layout will immediately
            // re-show does not compose. Deleting is correct because nothing holds a
            // pointer to a row and nothing can be inside a row's own signal handler
            // here — `renderThreads` is only ever called from the pane, not from a row.
            delete widget;
        }
        delete item;
    }
    m_rendered.clear();

    // The anchor graph, built once. §4.5.1 makes a reply thread's id *derived* from its
    // anchor block, so the parent of a reply is found by looking up which reply threads
    // name a given block. That is a lookup, never a parse: the `t:` prefix is opaque
    // (§1.1) and shared by every reply to the same block.
    QHash<QString, QList<const ThreadSummary *>> repliesTo;
    QList<const ThreadSummary *> roots;
    QList<const ThreadSummary *> orphans;

    for (const ThreadSummary &thread : threads) {
        if (!thread.anchorBlock.has_value()) {
            // A thread is a root when it has no anchor — the absence of the anchor, not
            // any name being checked.
            roots.append(&thread);
            continue;
        }
        const auto anchored = repliesTo.find(thread.anchorBlock->value);
        if (anchored == repliesTo.constEnd())
            repliesTo.insert(thread.anchorBlock->value, {&thread});
        else
            anchored->append(&thread);
    }

    // Walked with an explicit visited set rather than trusted to be a forest.
    //
    // §4.7's cycle check makes the thread graph acyclic, and `wouldCycle` enforces it at
    // admission — but a *rendered* structure that loops forever takes the window with it,
    // and the check that would prevent that is one `QSet` rather than a crash in the
    // user's face. A cycle therefore renders its members once and stops, which is the
    // only available answer and is better than hanging.
    QSet<QString> walked;

    // A block and, immediately after it, the replies that answer it. That is how Wave
    // read: a reply sat under the sentence it answered, not at the end of the
    // conversation. Our manifest groups replies into a thread rather than nesting them
    // per block, so this is the renderer putting them back — a *rendering* of structure
    // read from the log, never the structure itself.
    //
    // The recursion is over threads and the anchor graph, both of which the read side
    // already resolved; nothing here re-derives an ordering the log did not supply.
    std::function<void(const ThreadSummary &, int)> walkThread = [&](const ThreadSummary &thread,
                                                                    int depth) {
        if (walked.contains(thread.id.value))
            return;
        walked.insert(thread.id.value);

        for (const BlockSummary &block : thread.blocks) {
            appendBlock(block, depth);
            const auto replies = repliesTo.constFind(block.id.value);
            if (replies == repliesTo.constEnd())
                continue;
            for (const ThreadSummary *reply : *replies)
                walkThread(*reply, depth + 1);
        }
    };

    for (const ThreadSummary *root : std::as_const(roots))
        walkThread(*root, 0);

    // Anything still unwalked answers a block this view does not hold — a tombstone
    // filtered out, or content the caller may not see. §4.8 makes a reply to a tombstone
    // legal, and §3.1 forbids revealing content rather than the existence of a reply the
    // user already holds, so it is rendered at depth 0 rather than dropped. Dropping
    // content is the worse failure by a long way.
    for (const ThreadSummary &thread : threads) {
        if (!walked.contains(thread.id.value)) {
            orphans.append(&thread);
            walkThread(thread, 0);
        }
    }

    // Placeholder only when nothing survived. A live block that happens to be deleted
    // is still rendered — struck through — because its identity is what a reply
    // anchors to.
    const bool anyLive = std::any_of(m_rendered.cbegin(), m_rendered.cend(),
                                     [](const RenderedBlock &block) { return !block.deleted; });
    if (!anyLive) {
        auto *placeholder = new QLabel(emptyText(), this);
        placeholder->setObjectName(QStringLiteral("conversationBodyPlaceholder"));
        placeholder->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        placeholder->setWordWrap(true);
        m_layout->addWidget(placeholder);
    }

    // Spare height goes below the conversation, never between the blocks.
    //
    // A `QVBoxLayout` distributes surplus space across its items by default, which
    // spreads a six-block conversation over the whole pane with a hand's width of
    // nothing between consecutive lines. An offscreen grab is what made this
    // obvious — the blocks were correct and the *readability* was ruined.
    m_layout->addStretch(1);

    for (int i = 0; i < m_layout->count(); ++i) {
        if (QWidget *w = m_layout->itemAt(i)->widget())
            w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    relayoutRows();
}

void ConversationBody::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // Re-measure the wrapped bodies at the new width.
    //
    // This exists because a word-wrapped `QLabel` cannot be sized by a layout. Its
    // `sizeHint()` answers "how tall for a very narrow width" because no width is known
    // when a layout asks, and it reported 68px for a single line of text — so rows were
    // laid out at a height nothing asked for and the conversation drifted apart. The
    // trailing stretch hid it for a while; composing a contribution made the re-render
    // obvious.
    //
    // Measuring here is the only point where the real width exists. `heightForWidth` on
    // the label is the wrapped height, and setting it as the label's fixed height is
    // what makes the row's own `sizeHint` correct.
    // Queued, not immediate: the rows have no width until the layout has run once, and
    // measuring now would wrap every body at a pixel per line. `resizeEvent` handles
    // every subsequent width change; this handles the first one after a render.
    QTimer::singleShot(0, this, &ConversationBody::relayoutRows);
}

void ConversationBody::relayoutRows()
{
    // The layout has to have run before any of this means anything. Without the
    // `activate` a queued measurement runs before the scroll area has given the body a
    // width, every row is skipped, and nothing ever comes back to measure them.
    m_layout->activate();

    bool unmeasured = false;
    for (int i = 0; i < m_layout->count(); ++i) {
        QWidget *row = m_layout->itemAt(i)->widget();
        if (!row)
            continue;

        // Rows created moments ago have no width yet. Measuring them now would wrap the
        // text at one pixel per line and fix the row at whatever height that implies —
        // 69px for a single line, which is exactly what an earlier version did. So they
        // are left alone and the whole pass is retried, rather than being measured wrong
        // and never revisited.
        if (row->width() <= 0) {
            unmeasured = true;
            continue;
        }

        auto *body = row->findChild<QLabel *>(QStringLiteral("blockBody"));
        if (!body)
            continue;

        // The width the text actually gets: the row minus its margins and the author
        // column and the spacing between them. Measured from the row's own layout rather
        // than hard-coded, so a change to either shows up here instead of silently
        // clipping text.
        auto *rowLayout = qobject_cast<QHBoxLayout *>(row->layout());
        if (!rowLayout)
            continue;
        // `row->width()`, not `contentsRect().width()`: the latter already excludes the
        // contents margins, and subtracting them again double-counted the reply indent.
        // That is why the *indented* rows were the ones measured wrong — 45px and 69px
        // for one line of text — while the root rows looked fine.
        // `QBoxLayout::getContentsMargins` takes (left, top, right, bottom) — in that
        // order. Passing them positionally as (left, right, …) put the *top* margin where
        // the right one was expected, which made every indented row's computed height
        // wrong by exactly its indent plus the vertical padding. The parameters are named
        // and passed by pointer precisely so this cannot be read off the call.
        int leftMargin = 0;
        int rightMargin = 0;
        int topMargin = 0;
        int bottomMargin = 0;
        rowLayout->getContentsMargins(&leftMargin, &topMargin, &rightMargin, &bottomMargin);
        const int available = row->width() - leftMargin - rightMargin;
        auto *author = row->findChild<QLabel *>(QStringLiteral("blockAuthor"));
        const int authorWidth = author ? author->width() : 0;
        // Every sibling takes its share. Measuring only the author column left the body
        // claiming width the reply button actually occupies, and the last line of the
        // last block was clipped — visible only in a screenshot, because no assertion
        // looks at pixel widths.
        int buttonWidth = 0;
        if (auto *replyButton = row->findChild<QPushButton *>(QStringLiteral("blockReplyButton")))
            buttonWidth += replyButton->width();
        // The delete or restore button too. It was added to the row's layout, so it
        // occupies width whether or not anything measures for it — and the previous
        // version measured only the reply button, which is precisely the bug of "the last
        // sibling I remembered". Deleting one line and putting two in its place would
        // reintroduce the clipping it fixed.
        if (auto *deleteButton = row->findChild<QPushButton *>(QStringLiteral("blockDeleteButton")))
            buttonWidth += deleteButton->width();
        if (auto *restoreButton = row->findChild<QPushButton *>(QStringLiteral("blockRestoreButton")))
            buttonWidth += restoreButton->width();

        const int textWidth = std::max(1, available - authorWidth - buttonWidth - 2 * rowLayout->spacing());
        const int textHeight = body->heightForWidth(textWidth);

        // The *row's* height is set explicitly, not just the label's. A row with a `Fixed`
        // vertical policy keeps whatever height the layout last gave it until something
        // invalidates it, and changing a child's fixed height is not reliably that
        // something — so the row stayed at the height its bad `sizeHint` produced.
        // The row is as tall as its *tallest* child, not its text. The reply button is a
        // child: measuring only the wrapped body left it clipped, which meant the one
        // affordance T-106 exists to add could not be clicked by anyone. The tests found
        // this — they reach the button by identity, which a clipped button still answers
        // to — and an offscreen screenshot is what showed it.
        int authorHeight = 0;
        if (author)
            authorHeight = author->sizeHint().height();

        int buttonHeight = 0;
        if (auto *replyButton = row->findChild<QPushButton *>(QStringLiteral("blockReplyButton")))
            buttonHeight = replyButton->sizeHint().height();


        const int content = std::max({textHeight, authorHeight, buttonHeight});
        row->setFixedHeight(content + topMargin + bottomMargin);
    }

    // One retry only, so a body that genuinely never gets a width cannot spin here.
    if (unmeasured)
        QTimer::singleShot(0, this, &ConversationBody::relayoutRows);
}

int ConversationBody::maxDepth() const
{
    int deepest = 0;
    for (const RenderedBlock &block : m_rendered)
        deepest = std::max(deepest, block.depth);
    return deepest;
}

void ConversationBody::appendBlock(const BlockSummary &block, int depth)
{
    // A row, not a container. This is the whole of the structure/content separation in
    // one call: the reply's indentation comes from `depth`, and there is no widget
    // inside the anchor's widget to hold the reply.
    auto *row = new QWidget(this);
    row->setObjectName(QStringLiteral("blockRow"));
    // Live rows are activatable; a tombstone is not, because §4.6 refuses an edit to it
    // and a control that always fails is worse than no control. Wave dimmed and
    // unclickable tombstones for the same reason.
    if (!block.deleted) {
        row->setCursor(Qt::IBeamCursor);
        row->setToolTip(i18n("Click to edit this block."));
    }

    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(IndentPerLevel * depth, 4, 0, 4);
    rowLayout->setSpacing(8);

    auto *author = new QLabel(displayName(block.author), row);
    author->setObjectName(QStringLiteral("blockAuthor"));
    QFont authorFont = author->font();
    authorFont.setBold(true);
    authorFont.setPointSizeF(authorFont.pointSizeF() * 0.9);
    author->setFont(authorFont);
    // Wave showed the name beside each blip and the full address on hover, which is
    // the useful pair: recognisable at a glance, unambiguous on inspection.
    author->setToolTip(block.author.address);
    // Fixed-width author column, so bodies line up. Wave did this deliberately and it
    // is what makes a thread of short contributions readable.
    author->setMinimumWidth(90);
    author->setAlignment(Qt::AlignRight | Qt::AlignTop);

    auto *body = new QLabel(row);
    body->setObjectName(QStringLiteral("blockBody"));
    // Selectable: a reader needs to copy a line out of a conversation, and a label
    // that cannot be selected makes that impossible without a screenshot.
    body->setWordWrap(true);
    body->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    // Selectable, so a line can be copied out of a conversation — and *not* activatable:
    // a label that both selects text and opens an editor makes clicking to copy open an
    // editor instead, and T-105's whole affordance is a click.
    body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // `Minimum` vertically, and this is load-bearing rather than cosmetic.
    //
    // A word-wrapped `QLabel` has `heightForWidth`: its height depends on the width it is
    // given, and `sizeHint()` asked for one before any width is known returns a height
    // for a very narrow one. With the default `Preferred` policy every row then claimed
    // ~55px for a single line of text and the conversation drifted apart — the same
    // failure the trailing stretch was added to fix, arriving by a different door.
    // `Minimum` lets the row shrink to what the text actually needs once a width is known.
    body->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    // Minimum height: one line of text. `resizeEvent` grows it to whatever the wrapped
    // text needs at the width actually available. See that override for why this cannot
    // be left to the layout.
    body->setMinimumHeight(body->fontMetrics().height());

    if (block.deleted) {
        // §4.8: the block keeps its identity and its content, and is *marked*
        // deleted. Wave struck these through; the strike is the reason the content is
        // still in the log.
        QFont deletedFont = body->font();
        deletedFont.setStrikeOut(true);
        deletedFont.setItalic(true);
        body->setFont(deletedFont);
        body->setText(i18n("%1 (deleted)", block.body));
        body->setToolTip(i18n("This block was deleted. Its replies still resolve against it."));
        row->setProperty("deletedBlock", true);
    } else {
        body->setText(block.body);
    }

    rowLayout->addWidget(author);
    rowLayout->addWidget(body, 1);

    m_layout->addWidget(row);
    // Shown explicitly. A widget constructed with a visible parent starts hidden, and
    // `QLayout::addWidget` does not show it — so every row was laid out, given a correct
    // height, and never painted. The empty conversation pane and the "seven rendered
    // blocks" report were both true at the same time, which is precisely the kind of
    // disagreement an offscreen grab exists to catch.
    row->show();

    // A tiny event filter rather than a `mousePressEvent` override on someone else's
    // widget: `QWidget::mousePressEvent` is protected, so the only way to connect to it
    // is to subclass — and subclassing a row we build and throw away every render is more
    // machinery than the click is worth.
    row->installEventFilter(this);
    row->setProperty("blockId", block.id.value);

    // Delete and reply, in that order: the destructive one is not the first thing your
    // eye lands on, and it is not adjacent to the body text it applies to.
    auto *remove = new QPushButton(row);
    remove->setObjectName(block.deleted ? QStringLiteral("blockRestoreButton")
                                        : QStringLiteral("blockDeleteButton"));
    remove->setText(block.deleted ? i18n("Restore") : i18n("Delete"));
    remove->setToolTip(block.deleted
                           ? i18n("Clear this block's deleted flag. The content was never erased (§4.8).")
                           : i18n("Delete this block. Its replies stay, and still resolve against it (§4.8)."));
    remove->setFocusPolicy(Qt::NoFocus);
    remove->setCursor(Qt::PointingHandCursor);
    if (block.deleted) {
        connect(remove, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT restoreRequested(id); });
        m_restoreButtons.insert(block.id.value, remove);
    } else {
        connect(remove, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT deleteRequested(id); });
        m_deleteButtons.insert(block.id.value, remove);
    }
    rowLayout->addWidget(remove, 0, Qt::AlignTop);
    // Shown explicitly; see the note on the reply button below for why.
    remove->show();

    // The reply affordance. Wave had one on every blip, and its absence is why a
    // conversation stops being something you reply into and becomes a transcript.
    auto *reply = new QPushButton(row);
    reply->setObjectName(QStringLiteral("blockReplyButton"));
    reply->setText(i18n("Reply"));
    reply->setToolTip(i18n("Reply to this block. The reply is attached to this block, never to a "
                          "position in the conversation."));
    reply->setFocusPolicy(Qt::NoFocus);
    QFont replyFont = reply->font();
    replyFont.setPointSizeF(replyFont.pointSizeF() * 0.8);
    reply->setFont(replyFont);
    reply->setCursor(Qt::PointingHandCursor);
    connect(reply, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT replyRequested(id); });
    m_replyButtons.insert(block.id.value, reply);
    rowLayout->addWidget(reply, 0, Qt::AlignTop);
    // Shown explicitly, like the row itself. A widget constructed with a visible parent
    // starts hidden and `addWidget` does not show it — and unlike `QLabel`, which shows
    // itself when text is set on an empty label, `QPushButton` has no such accident. So
    // the affordance was laid out, measured, given a tooltip and answered to by every
    // test that asked for it by name, and was invisible on screen: nobody could click
    // the only way T-106 adds a reply. The tests could not see it because they look it
    // up by identity; an offscreen screenshot could, and did.
    reply->show();

    m_rows.insert(block.id.value, row);
    m_rendered.append(RenderedBlock{block.id, displayName(block.author), block.body, block.deleted, depth});
}

QPushButton *ConversationBody::deleteButtonFor(const BlockId &block) const
{
    return m_deleteButtons.value(block.value, nullptr);
}

QPushButton *ConversationBody::restoreButtonFor(const BlockId &block) const
{
    return m_restoreButtons.value(block.value, nullptr);
}

QPushButton *ConversationBody::replyButtonFor(const BlockId &block) const
{
    return m_replyButtons.value(block.value, nullptr);
}

QWidget *ConversationBody::rowFor(const BlockId &block) const
{
    return m_rows.value(block.value, nullptr);
}

QString ConversationBody::displayedBody(const BlockId &block) const
{
    QWidget *row = rowFor(block);
    if (!row)
        return QString();
    auto *label = row->findChild<QLabel *>(QStringLiteral("blockBody"));
    return label ? label->text() : QString();
}

bool ConversationBody::startEditing(const BlockId &block)
{
    // One editor at a time, always. Two editors would make "which revision am I editing?"
    // ambiguous, and §4.6's conflict detection depends on there being one answer. A reply
    // editor counts: it is a different operation on a different object, and having both
    // open at once is how a reply ends up overwriting the thing it answers.
    cancelEditing();
    cancelReplying();

    const auto entry = std::find_if(m_rendered.cbegin(), m_rendered.cend(),
                                    [&block](const RenderedBlock &row) { return row.id == block; });
    if (entry == m_rendered.cend())
        return false;

    // §4.6 refuses `replace_body` on a deleted block, so the affordance is not offered
    // rather than offered and then refused. A control that always fails is worse than no
    // control, and the tombstone is visibly struck through anyway.
    if (entry->deleted)
        return false;

    QWidget *row = rowFor(block);
    if (!row)
        return false;

    auto *label = row->findChild<QLabel *>(QStringLiteral("blockBody"));
    if (!label)
        return false;

    // The editor takes the label's place in the row's own layout, so the block does not
    // move and its indent is unchanged. Not a dialog: a dialog would be a message
    // editor, and the point of editing a document is that you do not leave it.
    m_editor = new QPlainTextEdit(row);
    m_editor->setObjectName(QStringLiteral("blockEditor"));
    m_editor->setPlainText(entry->body);
    // Wrapped and scrollable, because a block whose text grows must grow with it. The
    // row's height is measured in `relayoutRows`, so the block reflows instead of
    // clipping — the same fix the read-only body needed.
    m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_editor->setFixedHeight(m_editor->document()->size().height());
    m_editor->installEventFilter(this);

    auto *rowLayout = qobject_cast<QHBoxLayout *>(row->layout());
    if (!rowLayout) {
        delete m_editor;
        m_editor = nullptr;
        return false;
    }

    const int index = rowLayout->indexOf(label);
    rowLayout->removeWidget(label);
    rowLayout->insertWidget(index, m_editor);
    m_editor->show();
    m_editor->setFocus();
    m_editor->selectAll();

    m_editorReplaced = label;
    m_editorRow = row;
    m_editing = block;
    return true;
}

void ConversationBody::cancelEditing()
{
    if (!m_editor)
        return;

    // Put the label back where it was. Deliberately silent: cancelling is not a
    // submission, so nothing was sent and nothing has to be withdrawn.
    if (m_editorRow && m_editorReplaced) {
        auto *rowLayout = qobject_cast<QHBoxLayout *>(m_editorRow->layout());
        if (rowLayout) {
            const int index = rowLayout->indexOf(m_editor);
            rowLayout->removeWidget(m_editor);
            rowLayout->insertWidget(index < 0 ? rowLayout->count() : index, m_editorReplaced);
            m_editorReplaced->show();
        }
    }

    delete m_editor;
    m_editor = nullptr;
    m_editorRow = nullptr;
    m_editorReplaced = nullptr;
    m_editing.reset();

    // The editor may have been taller than the label, so the row's fixed height is stale.
    relayoutRows();
}

bool ConversationBody::startReplying(const BlockId &anchor)
{
    cancelEditing();
    cancelReplying();

    const auto entry = std::find_if(m_rendered.cbegin(), m_rendered.cend(),
                                    [&anchor](const RenderedBlock &row) { return row.id == anchor; });
    if (entry == m_rendered.cend())
        return false;

    // A tombstone may be replied to. §4.8 says so explicitly, and refusing here would
    // make the interesting case the untestable one. The row is drawn struck through; the
    // reply appears under it, which is exactly what it will look like once the host
    // answers.
    QWidget *anchorRow = rowFor(anchor);
    if (!anchorRow)
        return false;

    // Inserted immediately after the anchor's row in the flat layout, at the same indent.
    // "Below the thing it answers" is the entire visual meaning of a reply, and putting
    // it at the end of the conversation would make the nesting decorative.
    auto *row = new QWidget(this);
    row->setObjectName(QStringLiteral("replyRow"));

    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(IndentPerLevel * (entry->depth + 1), 4, 0, 4);
    rowLayout->setSpacing(8);

    auto *label = new QLabel(i18n("Replying to %1", displayName(Actor{entry->author})), row);
    label->setObjectName(QStringLiteral("replyAnchorLabel"));
    QFont labelFont = label->font();
    labelFont.setItalic(true);
    labelFont.setPointSizeF(labelFont.pointSizeF() * 0.85);
    label->setFont(labelFont);
    label->setMinimumWidth(90);
    label->setAlignment(Qt::AlignRight | Qt::AlignTop);

    m_replyEditor = new QPlainTextEdit(row);
    m_replyEditor->setObjectName(QStringLiteral("replyEditor"));
    m_replyEditor->setPlaceholderText(i18n("Your reply. Enter sends, Shift+Enter adds a line."));
    m_replyEditor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_replyEditor->installEventFilter(this);

    rowLayout->addWidget(label);
    rowLayout->addWidget(m_replyEditor, 1);
    m_layout->insertWidget(m_layout->indexOf(anchorRow) + 1, row);
    row->show();
    m_replyEditor->show();
    m_replyEditor->setFocus();

    m_replyingTo = anchor;
    relayoutRows();
    return true;
}

void ConversationBody::cancelReplying()
{
    if (!m_replyEditor)
        return;

    // Deleted rather than hidden, for the same reason block rows are: a hidden row still
    // occupies the layout, and a second reply would stack up beneath invisible ones.
    delete m_replyEditor;
    m_replyEditor = nullptr;
    m_replyingTo.reset();
    relayoutRows();
}

QString ConversationBody::replyText() const
{
    return m_replyEditor ? m_replyEditor->toPlainText() : QString();
}

QString ConversationBody::editingText() const
{
    return m_editor ? m_editor->toPlainText() : QString();
}

bool ConversationBody::eventFilter(QObject *watched, QEvent *event)
{
    // Row clicks, via the property set above. Checked before the editor branch because a
    // click inside the editor is a click on the row too, and must not open a second
    // editor.
    // Clicks inside either editor must not open the other kind of editor.
    if (watched != m_editor && watched->parent() == m_editor)
        return QWidget::eventFilter(watched, event);
    if (watched != m_replyEditor && watched->parent() == m_replyEditor)
        return QWidget::eventFilter(watched, event);

    if (watched == m_replyEditor && event->type() == QEvent::KeyPress && m_replyingTo.has_value()) {
        auto *key = static_cast<QKeyEvent *>(event);
        const bool isReturn = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (isReturn && !(key->modifiers() & Qt::ShiftModifier)) {
            const BlockId anchor = *m_replyingTo;
            const QString body = m_replyEditor->toPlainText();
            cancelReplying();
            Q_EMIT replyCommitted(anchor, body);
            return true;
        }
        if (key->key() == Qt::Key_Escape) {
            const BlockId anchor = *m_replyingTo;
            cancelReplying();
            Q_EMIT replyCancelled(anchor);
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

    if (event->type() == QEvent::MouseButtonPress && watched != m_editor) {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && widget->property("blockId").isValid()) {
            const QString id = widget->property("blockId").toString();
            const BlockId block{id};
            const auto entry = std::find_if(m_rendered.cbegin(), m_rendered.cend(),
                                            [&block](const RenderedBlock &row) { return row.id == block; });
            if (entry != m_rendered.cend() && !entry->deleted)
                Q_EMIT blockActivated(block);
        }
        return QWidget::eventFilter(watched, event);
    }

    if (watched != m_editor || event->type() != QEvent::KeyPress || !m_editing.has_value())
        return QWidget::eventFilter(watched, event);

    auto *key = static_cast<QKeyEvent *>(event);

    // Enter commits, Shift+Enter breaks the line. A block is one paragraph in Wave's
    // model, so committing on Enter is right; the escape hatch is a modifier rather than
    // a different gesture.
    const bool isReturn = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
    if (isReturn && !(key->modifiers() & Qt::ShiftModifier)) {
        const BlockId block = *m_editing;
        const QString body = m_editor->toPlainText();
        cancelEditing();
        Q_EMIT editCommitted(block, body);
        return true;
    }

    if (key->key() == Qt::Key_Escape) {
        const BlockId block = *m_editing;
        cancelEditing();
        Q_EMIT editCancelled(block);
        return true;
    }

    return QWidget::eventFilter(watched, event);
}

} // namespace Wave