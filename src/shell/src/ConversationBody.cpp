// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationBody.h"

#include <KLocalizedString>

#include <QFont>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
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
    while (m_layout->count() > 0) {
        QLayoutItem *item = m_layout->takeAt(0);
        if (QWidget *widget = item->widget())
            widget->deleteLater();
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

    // And each row keeps its natural height, so a two-line body does not absorb the
    // slack a one-line body would otherwise take. Set on the *widget* — a
    // `QLayoutItem` has no size policy of its own, which is a compile error rather
    // than a silent no-op.
    for (int i = 0; i < m_layout->count(); ++i) {
        if (QWidget *w = m_layout->itemAt(i)->widget())
            w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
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
    body->setTextInteractionFlags(Qt::TextSelectableByMouse);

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

    m_rendered.append(RenderedBlock{block.id, displayName(block.author), block.body, block.deleted, depth});
}

} // namespace Wave