// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationBody.h"

#include <KLocalizedString>

#include <QFont>
#include <QHash>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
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

    // Depth comes from the thread tree, walked here and nowhere else. §4.5.1: a reply
    // thread's id is derived from its anchor block, so the tree is blocks and threads
    // rather than a parent column, and depth is a function of that tree.
    //
    // `depths` is keyed by thread id because a thread's own anchor is the fact that
    // decides where it sits. An anchor naming a block in a thread we have not placed
    // yields depth 0 rather than a crash: a reply to a deleted block is legal (§4.8),
    // and rendering it at the root is honest, whereas dropping it would lose content.
    QHash<QString, int> depths;
    QList<ThreadSummary> ordered = threads;

    // Root threads first, then replies in the read side's order. A thread is a root
    // when it has no anchor, which is `anchorBlock` being absent rather than any name
    // being checked — the id is opaque and nothing may parse its `t:` prefix (§1.1).
    std::stable_sort(ordered.begin(), ordered.end(), [](const ThreadSummary &a, const ThreadSummary &b) {
        return !a.anchorBlock.has_value() && b.anchorBlock.has_value();
    });

    // Which thread each block sits in. §4.5.1: a reply thread's id is *derived* from
    // its anchor block (`"t:" + sha256(anchor)[:16]`), so the only way to find a
    // thread's parent is to look up which thread its anchor block lives in. That is
    // a lookup, not a parse — nothing here reads the `t:` prefix, which is opaque
    // (§1.1) and shared by every reply to the same block.
    QHash<QString, QString> threadOfBlock;
    for (const ThreadSummary &thread : threads) {
        for (const BlockSummary &block : thread.blocks)
            threadOfBlock.insert(block.id.value, thread.id.value);
    }

    // Two passes: place every anchored thread after its parent, repeatedly, until
    // nothing moves. The graph is a forest by §4.7's cycle check, so this terminates.
    //
    // A thread whose anchor names a block that is not in this view — deleted and
    // filtered, or absent because the caller is not permitted it — lands at depth 0
    // and is still rendered. Dropping it would lose content, and rendering it at the
    // root says "this replies to something you cannot see", which is true and is what
    // the nesting can honestly express. §3.1 forbids revealing the *existence* of
    // content, not the existence of a reply you already hold.
    for (bool moved = true; moved;) {
        moved = false;
        for (const ThreadSummary &thread : std::as_const(ordered)) {
            if (depths.contains(thread.id.value))
                continue;
            if (!thread.anchorBlock.has_value()) {
                depths.insert(thread.id.value, 0);
                moved = true;
                continue;
            }

            const auto anchorThread = threadOfBlock.constFind(thread.anchorBlock->value);
            if (anchorThread == threadOfBlock.constEnd())
                continue; // The anchor's thread is not placed yet.

            const auto parent = depths.constFind(*anchorThread);
            if (parent == depths.constEnd())
                continue;

            depths.insert(thread.id.value, parent.value() + 1);
            moved = true;
        }
    }

    for (const ThreadSummary &thread : std::as_const(ordered)) {
        const int depth = depths.value(thread.id.value, 0);
        for (const BlockSummary &block : thread.blocks)
            appendBlock(block, depth);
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
        const int textWidth = std::max(1, available - authorWidth - rowLayout->spacing());
        const int textHeight = body->heightForWidth(textWidth);

        // The *row's* height is set explicitly, not just the label's. A row with a `Fixed`
        // vertical policy keeps whatever height the layout last gave it until something
        // invalidates it, and changing a child's fixed height is not reliably that
        // something — so the row stayed at the height its bad `sizeHint` produced.
        row->setFixedHeight(textHeight + topMargin + bottomMargin);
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

    m_rows.insert(block.id.value, row);
    m_rendered.append(RenderedBlock{block.id, displayName(block.author), block.body, block.deleted, depth});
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
    // One block at a time, always. Two editors would make "which revision am I editing?"
    // ambiguous, and §4.6's conflict detection depends on there being one answer.
    cancelEditing();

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

QString ConversationBody::editingText() const
{
    return m_editor ? m_editor->toPlainText() : QString();
}

bool ConversationBody::eventFilter(QObject *watched, QEvent *event)
{
    // Row clicks, via the property set above. Checked before the editor branch because a
    // click inside the editor is a click on the row too, and must not open a second
    // editor.
    if (watched != m_editor && watched->parent() == m_editor)
        return QWidget::eventFilter(watched, event);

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