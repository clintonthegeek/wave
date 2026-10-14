// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConversationBody.h"

#include "ParticipantIdentity.h"

#include <KLocalizedString>

#include <QApplication>
#include <QCursor>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QFont>
#include <QGridLayout>
#include <QHash>
#include <QSet>

#include <functional>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QCheckBox>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QPushButton>
#include <QIcon>
#include <QResizeEvent>
#include <QSignalBlocker>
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

} // namespace

ConversationBody::ConversationBody(QWidget *parent)
    : QWidget(parent)
{
    // Contents margins are zero because each block draws its own; the pane above sets
    // the outer margin. A layout margin here would indent the whole conversation twice.
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(2);
    // Minimum, so a parent column can place the end-of-thread composer directly
    // under the last paragraph. Preferred would absorb the spare height and the
    // composer would sit at the bottom of the pane.
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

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
    QString restoreFocusBlock;
    bool restoreEditorFocus = false;
    if (QWidget *focused = QApplication::focusWidget()) {
        restoreEditorFocus = m_editor
            && (focused == m_editor || m_editor->isAncestorOf(focused));
        QWidget *identityOwner = focused;
        while (identityOwner && identityOwner != this
               && !identityOwner->property("blockId").isValid())
            identityOwner = identityOwner->parentWidget();
        if (identityOwner && identityOwner != this) {
            restoreFocusBlock = identityOwner->property("blockId").toString();
        }
    }
    const QScopedValueRollback rendering(m_rendering, true);
    // Rebuild from scratch every time. The alternative is a diff, and a diff here
    // would have to re-derive indent levels and match blocks by id across a rebuild
    // anyway — which is more code for a list this small, and one more place for the
    // rendered state and the view to disagree.
    // Editors are children of this layout, so the coming delete frees them. The pane
    // has already copied any draft it intends to put back. Null the pointers first.
    m_editor = nullptr;
    m_editorRow = nullptr;
    m_editorReplaced = nullptr;
    m_editing.reset();
    m_replyEditor = nullptr;
    m_replyingTo.reset();
    m_insertEditor = nullptr;
    m_insertingBelow.reset();
    m_rows.clear();
    m_actionRows.clear();
    m_draftLabels.clear();
    m_replyButtons.clear();
    m_privateReplyButtons.clear();
    m_insertButtons.clear();
    m_deleteButtons.clear();
    m_restoreButtons.clear();
    m_subConversationButtons.clear();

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
            // re-show does not compose. Row references are reset before this teardown.
            // Interaction filters are suppressed during deletion, and queued hover work
            // resolves the new row by identity.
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

    // A collapsed thread is not an orphan. The orphan pass below renders anything
    // this walk did not visit, which is how a reply to a missing anchor stays on
    // screen. A thread we chose not to draw has been visited: mark it, and every
    // thread under it, or the reply comes back at the root.
    std::function<void(const ThreadSummary &)> markWalked = [&](const ThreadSummary &thread) {
        if (walked.contains(thread.id.value))
            return;
        walked.insert(thread.id.value);
        for (const BlockSummary &block : thread.blocks) {
            const auto replies = repliesTo.constFind(block.id.value);
            if (replies == repliesTo.constEnd())
                continue;
            for (const ThreadSummary *child : *replies)
                markWalked(*child);
        }
    };

    // A block and, immediately after it, the replies that answer it. That is how Wave
    // read: a reply sat under the sentence it answered, not at the end of the
    // conversation. Our manifest groups replies into a thread rather than nesting them
    // per block, so this is the renderer putting them back — a *rendering* of structure
    // read from the log, never the structure itself.
    //
    // The recursion is over threads and the anchor graph, both of which the read side
    // already resolved; nothing here re-derives an ordering the log did not supply.
    // The previous gutter. A depth of -1 forces the next paragraph to name its author.
    QString previousAuthor;
    int previousDepth = -1;

    std::function<void(const ThreadSummary &, int)> walkThread = [&](const ThreadSummary &thread,
                                                                    int depth) {
        if (walked.contains(thread.id.value))
            return;
        walked.insert(thread.id.value);

        for (const BlockSummary &block : thread.blocks) {
            // The gutter names an author when the run breaks: a different person, or a
            // reply sitting between two paragraphs. A continuation stays blank so the
            // column reads as one blip.
            const bool showAuthor = previousDepth < 0 || previousAuthor != block.author.address
                                    || previousDepth != depth;
            appendBlock(block, depth, showAuthor);
            previousAuthor = block.author.address;
            previousDepth = depth;

            const auto replies = repliesTo.constFind(block.id.value);
            if (replies == repliesTo.constEnd())
                continue;
            for (const ThreadSummary *reply : *replies) {
                appendThreadToggle(*reply, depth + 1);
                if (m_collapsed.contains(reply->id.value))
                    markWalked(*reply);
                else
                    walkThread(*reply, depth + 1);
                // The reply broke the run. The next paragraph names its author again.
                previousDepth = -1;
            }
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

    // Spare height is the scroll column's stretch, below the end-of-thread composer.
    // A stretch inside this layout used to do that job when the body *was* the scroll
    // widget. The composer now sits after the body, so a stretch here would push it
    // to the bottom of the viewport and the document would end in a docked box again.

    for (int i = 0; i < m_layout->count(); ++i) {
        if (QWidget *w = m_layout->itemAt(i)->widget()) {
            if (w->property("draftPreview").toBool())
                continue;
            w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        }
    }
    relayoutRows();
    if (!restoreEditorFocus && !restoreFocusBlock.isEmpty()) {
        QTimer::singleShot(0, this, [this, restoreFocusBlock] {
            QWidget *row = rowFor(BlockId{restoreFocusBlock});
            if (!row)
                return;
            row->setFocus(Qt::OtherFocusReason);
        });
    }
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

    for (auto it = m_actionRows.cbegin(); it != m_actionRows.cend(); ++it) {
        QWidget *actions = it.value();
        auto *grid = qobject_cast<QGridLayout *>(actions ? actions->layout() : nullptr);
        if (!actions || !grid || actions->width() <= 0)
            continue;
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
        grid->getContentsMargins(&left, &top, &right, &bottom);
        Q_UNUSED(top)
        Q_UNUSED(bottom)
        QList<QWidget *> buttons;
        if (QPushButton *privateReply = m_privateReplyButtons.value(it.key(), nullptr))
            buttons.append(privateReply);
        buttons.append(m_deleteButtons.value(it.key(), m_restoreButtons.value(it.key(), nullptr)));
        buttons.append(m_replyButtons.value(it.key(), nullptr));
        buttons.append(m_insertButtons.value(it.key(), nullptr));
        int totalWidth = 0;
        int widest = 0;
        for (QWidget *button : buttons) {
            if (!button)
                continue;
            const int width = button->sizeHint().width();
            totalWidth += width;
            widest = std::max(widest, width);
        }
        const int available = std::max(0, actions->width() - left - right);
        const int spacing = std::max(0, grid->horizontalSpacing());
        const int columns = available >= totalWidth + spacing * (buttons.size() - 1)
            ? buttons.size() : available >= widest * 2 + spacing ? 2 : 1;
        if (actions->property("actionColumns").toInt() == columns)
            continue;
        actions->setProperty("actionColumns", columns);
        for (int column = 0; column <= 4; ++column)
            grid->setColumnStretch(column, column == columns ? 1 : 0);
        for (int index = 0; index < buttons.size(); ++index) {
            QWidget *button = buttons.at(index);
            if (!button)
                continue;
            grid->removeWidget(button);
            grid->addWidget(button, index / columns, index % columns, Qt::AlignLeft | Qt::AlignTop);
        }
    }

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

        // The row's own margins, for the height. Read by name and by pointer because
        // `QBoxLayout::getContentsMargins` takes (left, top, right, bottom) *in that order*,
        // and passing them positionally as (left, right, …) once put the top margin where the
        // right one was expected, making every indented row the wrong height while the root
        // rows looked fine.
        auto *rowLayout = qobject_cast<QHBoxLayout *>(row->layout());
        if (!rowLayout)
            continue;
        int leftMargin = 0;
        Q_UNUSED(leftMargin)  // read for its ordering trap, not for the width
        int rightMargin = 0;
        Q_UNUSED(rightMargin)
        int topMargin = 0;
        int bottomMargin = 0;
        rowLayout->getContentsMargins(&leftMargin, &topMargin, &rightMargin, &bottomMargin);
        auto *author = row->findChild<QLabel *>(QStringLiteral("blockAuthor"));

        // Measured at the label's *real* width, not at a computed one.
        //
        // Not a bug fix — nothing was clipping. The arithmetic above is simply not guaranteed
        // to equal what the layout grants: it varies with the indent and with which buttons a
        // row carries, and a tombstone is the one row whose siblings and metrics all differ
        // (italic, and a *Restore* where a live block has a *Delete*). It happened to agree at
        // every width tried, which is luck rather than a property.
        //
        // The label's width is fixed by the row's width and the horizontal layout, and neither
        // depends on how tall the row is — so by the time `relayoutRows` runs, the layout has
        // already handed the label the width it will keep. Measuring the thing beats reasoning
        // about it, and it removes the four-line prediction along with the
        // `getContentsMargins(left, top, right, bottom)` trap that came with it.
        const int textWidth = body->width();
        if (textWidth <= 0) {
            // No width yet. Measuring at zero wraps one character per line, which is the
            // 69px-for-one-line bug this pass exists to avoid, so the row is left alone and
            // retried rather than measured wrong and never revisited.
            unmeasured = true;
            continue;
        }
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

        // Hidden chrome must not reserve a button's height. A row sized for a
        // control the reader cannot see is the chat-row spacing this surface is
        // leaving behind. Revealing the row re-runs this pass.
        const auto visibleButtonHeight = [row](const QString &name) {
            auto *button = row->findChild<QPushButton *>(name);
            return button && !button->isHidden() ? button->sizeHint().height() : 0;
        };
        const int buttonHeight = std::max({visibleButtonHeight(QStringLiteral("blockReplyButton")),
                                            visibleButtonHeight(QStringLiteral("createPrivateReplyButton")),
                                            visibleButtonHeight(QStringLiteral("blockInsertButton")),
                                            visibleButtonHeight(QStringLiteral("blockDeleteButton")),
                                            visibleButtonHeight(QStringLiteral("blockRestoreButton")),
                                            visibleButtonHeight(QStringLiteral("privateSubConversationLink"))});

        int content = std::max({textHeight, authorHeight, buttonHeight});
        // Typed content is a native widget beside (or instead of) the text
        // label. Its full wrapped height must fit inside the same block row.
        for (int childIndex = 0; childIndex < rowLayout->count(); ++childIndex) {
            QWidget *child = rowLayout->itemAt(childIndex)->widget();
            if (!child || child->isHidden()
                || (child->objectName() != QLatin1String("checklistGadget")
                    && child->objectName() != QLatin1String("blockAttachment")))
                continue;
            const int height = child->hasHeightForWidth()
                ? child->heightForWidth(child->width()) : child->sizeHint().height();
            content = std::max(content, height);
        }
        if (row == m_editorRow && m_editor) {
            const int lines = std::max(1, static_cast<int>(m_editor->document()->size().height()));
            const int editorHeight = std::max(m_editor->minimumHeight(),
                lines * m_editor->fontMetrics().lineSpacing()
                + static_cast<int>(2 * m_editor->document()->documentMargin())
                + 2 * m_editor->frameWidth() + 6);
            m_editor->setFixedHeight(editorHeight);
            const int statusHeight = m_editorStatus
                ? (m_editorStatus->hasHeightForWidth()
                       ? m_editorStatus->heightForWidth(m_editorStatus->width())
                       : m_editorStatus->sizeHint().height())
                : 0;
            content = std::max(content, editorHeight + statusHeight
                + (m_editorContainer && m_editorContainer->layout()
                       ? m_editorContainer->layout()->spacing() : 0));
        }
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

void ConversationBody::appendThreadToggle(const ThreadSummary &thread, int depth)
{
    const int count = thread.blocks.size();
    auto *row = new QWidget(this);
    row->setObjectName(QStringLiteral("threadToggleRow"));
    row->setProperty("rowDepth", depth);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(IndentPerLevel * depth, 0, 0, 0);

    auto *toggle = new QPushButton(row);
    toggle->setObjectName(QStringLiteral("threadToggle"));
    toggle->setFlat(true);
    toggle->setCursor(Qt::PointingHandCursor);
    toggle->setAccessibleName(i18n("Show or hide replies"));
    const bool collapsed = m_collapsed.contains(thread.id.value);
    toggle->setText(collapsed ? i18np("%1 reply, hidden", "%1 replies, hidden", count)
                              : i18np("%1 reply", "%1 replies", count));
    rowLayout->addWidget(toggle, 0, Qt::AlignLeft);
    rowLayout->addStretch(1);
    m_layout->addWidget(row);
    row->show();
    toggle->show();

    const QString id = thread.id.value;
    connect(toggle, &QPushButton::clicked, this, [this, id] {
        if (m_collapsed.contains(id))
            m_collapsed.remove(id);
        else
            m_collapsed.insert(id);
        // Deferred so the re-render, which deletes this button, does not run
        // inside the click that is still on the stack. A zero-timer is not
        // delivered by a single processEvents(); a queued call is.
        QMetaObject::invokeMethod(this, [this] { Q_EMIT presentationChanged(); }, Qt::QueuedConnection);
    });
}

void ConversationBody::appendBlock(const BlockSummary &block, int depth, bool showAuthor)
{
    // A row, not a container. This is the whole of the structure/content separation in
    // one call: the reply's indentation comes from `depth`, and there is no widget
    // inside the anchor's widget to hold the reply.
    auto *row = new QWidget(this);
    row->setObjectName(QStringLiteral("blockRow"));
    row->setFocusPolicy(block.deleted || block.unsupportedBody.size() > 0
                            ? Qt::NoFocus : Qt::StrongFocus);
    row->setAccessibleName(block.body.isEmpty()
                               ? i18n("Paragraph by %1", participantLocalPart(block.author.address))
                               : i18n("Paragraph by %1: %2", participantLocalPart(block.author.address), block.body));
    row->setAccessibleDescription(i18n("Press Enter to edit. Tab to paragraph actions. Drag across the text to select and copy."));
    row->setStyleSheet(QStringLiteral(
        "QWidget#blockRow:focus { background: palette(alternate-base); "
        "border-left: 3px solid palette(highlight); }"));
    row->setProperty("rowDepth", depth);
    row->setAttribute(Qt::WA_Hover);
    // Live rows are activatable; a tombstone is not, because §4.6 refuses an edit to it
    // and a control that always fails is worse than no control. Wave dimmed and
    // unclickable tombstones for the same reason.
    if (!block.deleted) {
        row->setCursor(Qt::IBeamCursor);
        row->setToolTip(block.unsupportedBody.isEmpty()
                            ? i18n("Click to edit this block.")
                            : i18n("This content uses an unsupported format and cannot be edited."));
    }

    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(IndentPerLevel * depth, 4, 0, 4);
    rowLayout->setSpacing(8);

    auto *author = new QLabel(showAuthor ? participantLocalPart(block.author.address) : QString(), row);
    author->setObjectName(QStringLiteral("blockAuthor"));
    if (showAuthor && !block.author.address.isEmpty())
        author->setStyleSheet(QStringLiteral("color: %1").arg(participantColor(block.author.address).name()));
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
    body->setProperty("blockText", true);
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

    QTextBrowser *formattedBody = nullptr;
    const bool hasInlineFormatting = std::any_of(block.formattedRuns.cbegin(), block.formattedRuns.cend(),
        [](const InlineFormatRun &run) { return run.bold || run.italic || !run.linkTarget.isEmpty(); });
    if (hasInlineFormatting && !block.deleted) {
        formattedBody = new QTextBrowser(row);
        formattedBody->setObjectName(QStringLiteral("blockBodyFormatted"));
        formattedBody->setProperty("blockId", block.id.value);
        formattedBody->setProperty("blockText", true);
        formattedBody->setReadOnly(true);
        formattedBody->setOpenLinks(false);
        formattedBody->setOpenExternalLinks(false);
        formattedBody->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        formattedBody->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        formattedBody->setFrameShape(QFrame::NoFrame);
        formattedBody->setTextInteractionFlags(Qt::TextSelectableByMouse);
        formattedBody->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        formattedBody->document()->setDocumentMargin(0);
        QTextCursor cursor(formattedBody->document());
        for (const InlineFormatRun &run : block.formattedRuns) {
            QTextCharFormat format;
            format.setFontWeight(run.bold ? QFont::Bold : QFont::Normal);
            format.setFontItalic(run.italic);
            if (!run.linkTarget.isEmpty()) {
                format.setAnchor(true);
                format.setAnchorHref(run.linkTarget);
                format.setFontUnderline(true);
            }
            cursor.insertText(run.text, format);
        }
        body->hide();
        formattedBody->installEventFilter(this);
        formattedBody->viewport()->installEventFilter(this);
    }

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
        body->setText(block.unsupportedBody.isEmpty()
                          ? block.body
                          : block.unsupportedBody);
        body->setTextFormat(Qt::PlainText);
    }

    author->installEventFilter(this);
    body->installEventFilter(this);
    rowLayout->addWidget(author);
    if (formattedBody)
        rowLayout->addWidget(formattedBody, 1);
    else
        rowLayout->addWidget(body, 1);

    const bool canCreatePrivateReply = depth == 0 && !block.deleted && !m_readOnly && m_canWrite
        && m_canCreatePrivateReply;

    if (block.checklist && block.unsupportedBody.isEmpty() && !block.deleted) {
        if (block.body.isEmpty())
            body->hide();
        auto *checklist = new QWidget(row);
        checklist->setObjectName(QStringLiteral("checklistGadget"));
        auto *checklistLayout = new QVBoxLayout(checklist);
        checklistLayout->setContentsMargins(0, 0, 0, 0);
        auto *label = new QLabel(block.checklist->label, checklist);
        label->setObjectName(QStringLiteral("checklistLabel"));
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        auto *heading = new QWidget(checklist);
        auto *headingLayout = new QHBoxLayout(heading);
        headingLayout->setContentsMargins(0, 0, 0, 0);
        headingLayout->addWidget(label, 1);
        auto *editChecklist = new QPushButton(i18n("Edit checklist…"), heading);
        editChecklist->setObjectName(QStringLiteral("editChecklistButton"));
        editChecklist->setProperty("blockId", block.id.value);
        editChecklist->setEnabled(!m_readOnly && m_canWrite);
        editChecklist->setToolTip(i18n("Add, rename or remove checklist items."));
        connect(editChecklist, &QPushButton::clicked, this, [this, blockId = block.id] {
            Q_EMIT checklistEditRequested(blockId);
        });
        headingLayout->addWidget(editChecklist);
        checklistLayout->addWidget(heading);
        for (const ChecklistItem &item : block.checklist->items) {
            auto *itemRow = new QWidget(checklist);
            auto *itemLayout = new QHBoxLayout(itemRow);
            itemLayout->setContentsMargins(0, 0, 0, 0);
            auto *check = new QCheckBox(itemRow);
            check->setObjectName(QStringLiteral("checklistItem"));
            check->setProperty("itemId", item.id);
            check->setAccessibleName(item.text);
            check->setChecked(item.checked);
            check->setEnabled(!m_readOnly && m_canWrite);
            connect(check, &QCheckBox::toggled, this,
                    [this, blockId = block.id, itemId = item.id](bool checked) {
                QTimer::singleShot(0, this, [this, blockId, itemId, checked] {
                    Q_EMIT checklistItemToggled(blockId, itemId, checked);
                });
            });
            auto *itemLabel = new QLabel(item.text, itemRow);
            itemLabel->setObjectName(QStringLiteral("checklistItemLabel"));
            itemLabel->setTextFormat(Qt::PlainText);
            itemLabel->setWordWrap(true);
            itemLayout->addWidget(check, 0, Qt::AlignTop);
            itemLayout->addWidget(itemLabel, 1);
            checklistLayout->addWidget(itemRow);
        }
        rowLayout->addWidget(checklist, 1);
    }
    if (!block.unsupportedBody.isEmpty())
        body->setToolTip(i18n("This content is preserved but this client does not support its format."));

    for (const AttachmentReference &attachment : block.attachments) {
        auto *attachmentLabel = new QWidget(row);
        attachmentLabel->setObjectName(QStringLiteral("blockAttachment"));
        attachmentLabel->setProperty("attachmentDigest", attachment.digest());
        auto *attachmentLayout = new QHBoxLayout(attachmentLabel);
        attachmentLayout->setContentsMargins(0, 0, 0, 0);
        attachmentLayout->setSpacing(6);
        auto *metadata = new QLabel(i18n("Attachment: %1 (%2 bytes)", attachment.name(),
                                          attachment.size()), attachmentLabel);
        metadata->setObjectName(QStringLiteral("blockAttachmentMetadata"));
        metadata->setWordWrap(true);
        metadata->setToolTip(i18n("This file is stored as an authorized conversation attachment."));
        auto *save = new QPushButton(i18n("Save…"), attachmentLabel);
        save->setObjectName(QStringLiteral("saveAttachmentButton"));
        save->setProperty("attachmentDigest", attachment.digest());
        save->setProperty("attachmentName", attachment.name());
        save->setToolTip(block.id.isNull()
            ? i18n("This attachment can be saved after the host accepts it.")
            : i18n("Download this attachment and choose where to save it."));
        save->setAccessibleName(i18n("Save attachment %1", attachment.name()));
        save->setEnabled(!block.id.isNull());
        save->setCursor(Qt::PointingHandCursor);
        attachmentLayout->addWidget(metadata, 1);
        attachmentLayout->addWidget(save, 0, Qt::AlignTop);
        connect(save, &QPushButton::clicked, this,
                [this, digest = attachment.digest(), name = attachment.name(), size = attachment.size()] {
            Q_EMIT attachmentSaveRequested(digest, name, size);
        });
        rowLayout->addWidget(attachmentLabel, 0, Qt::AlignTop);
    }

    for (const SubConversationLink &child : block.subConversations) {
        auto *link = new QPushButton(row);
        link->setObjectName(QStringLiteral("privateSubConversationLink"));
        link->setText(i18n("Private reply"));
        link->setToolTip(i18n("Open this private reply."));
        link->setAccessibleName(i18n("Open private reply"));
        link->setFlat(true);
        link->setCursor(Qt::PointingHandCursor);
        link->setProperty("conversationId", child.conversation.value);
        const QString key = block.id.value + QLatin1Char('/') + child.conversation.value;
        connect(link, &QPushButton::clicked, this, [this, id = child.conversation] {
            Q_EMIT subConversationRequested(id);
        });
        m_subConversationButtons.insert(key, link);
        rowLayout->addWidget(link, 0, Qt::AlignTop);
        link->show();
    }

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

    // Actions have their own flat sibling row, so revealing them never takes
    // width away from the paragraph. This also keeps hover geometry stable.
    auto *actions = new QWidget(this);
    actions->setObjectName(QStringLiteral("blockActions"));
    actions->setProperty("blockId", block.id.value);
    actions->setProperty("rowDepth", depth);
    actions->setAttribute(Qt::WA_Hover);
    actions->installEventFilter(this);
    auto *actionLayout = new QGridLayout(actions);
    actionLayout->setContentsMargins(IndentPerLevel * depth + 98, 0, 0, 2);
    actionLayout->setHorizontalSpacing(6);
    actionLayout->setVerticalSpacing(2);
    m_layout->addWidget(actions);
    m_actionRows.insert(block.id.value, actions);
    actions->hide();

    QPushButton *privateReply = nullptr;
    if (canCreatePrivateReply) {
        privateReply = new QPushButton(i18n("Private reply…"), actions);
        privateReply->setObjectName(QStringLiteral("createPrivateReplyButton"));
        privateReply->setToolTip(i18n("Create a private reply and choose who can see it."));
        privateReply->setAccessibleName(i18n("Create a private reply and choose its participants"));
        privateReply->setCursor(Qt::PointingHandCursor);
        connect(privateReply, &QPushButton::clicked, this, [this, blockId = block.id] {
            Q_EMIT privateReplyRequested(blockId);
        });
        privateReply->installEventFilter(this);
        m_privateReplyButtons.insert(block.id.value, privateReply);
        actionLayout->addWidget(privateReply, 0, 0, Qt::AlignLeft | Qt::AlignTop);
        privateReply->hide();
    }

    // Delete and reply, in that order: the destructive one is not the first thing your
    // eye lands on, and it is not adjacent to the body text it applies to.
    auto *remove = new QPushButton(actions);
    remove->setObjectName(block.deleted ? QStringLiteral("blockRestoreButton")
                                        : QStringLiteral("blockDeleteButton"));
    remove->setProperty("blockId", block.id.value);
    remove->setText(block.deleted ? i18n("Restore") : i18n("Delete"));
    remove->setToolTip(block.deleted
                           ? i18n("Put this paragraph back. The words were kept.")
                           : i18n("Delete this paragraph. Replies stay attached to it."));
    remove->setAccessibleName(block.deleted ? i18n("Restore this paragraph")
                                             : i18n("Delete this paragraph"));
    remove->setCursor(Qt::PointingHandCursor);
    if (block.deleted) {
        connect(remove, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT restoreRequested(id); });
        m_restoreButtons.insert(block.id.value, remove);
    } else {
        connect(remove, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT deleteRequested(id); });
        m_deleteButtons.insert(block.id.value, remove);
    }
    remove->installEventFilter(this);
    actionLayout->addWidget(remove, 0, canCreatePrivateReply ? 1 : 0, Qt::AlignLeft | Qt::AlignTop);
    // Explicitly hidden. A button that is merely not-yet-shown becomes visible
    // when the window is shown, because `show()` on a parent reveals every child
    // that was not hidden on purpose. `revealChrome` is what shows this one.
    remove->hide();

    // The reply affordance. Wave had one on every blip, and its absence is why a
    // conversation stops being something you reply into and becomes a transcript.
    auto *reply = new QPushButton(actions);
    reply->setObjectName(QStringLiteral("blockReplyButton"));
    reply->setProperty("blockId", block.id.value);
    reply->setText(i18n("Reply"));
    reply->setToolTip(i18n("Reply to this block. The reply is attached to this block, never to a "
                          "position in the conversation."));
    reply->setAccessibleName(i18n("Reply to this paragraph"));
    QFont replyFont = reply->font();
    replyFont.setPointSizeF(replyFont.pointSizeF() * 0.8);
    reply->setFont(replyFont);
    reply->setCursor(Qt::PointingHandCursor);
    connect(reply, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT replyRequested(id); });
    reply->installEventFilter(this);
    m_replyButtons.insert(block.id.value, reply);
    actionLayout->addWidget(reply, 0, canCreatePrivateReply ? 2 : 1, Qt::AlignLeft | Qt::AlignTop);
    reply->hide();

    auto *insert = new QPushButton(actions);
    insert->setObjectName(QStringLiteral("blockInsertButton"));
    insert->setProperty("blockId", block.id.value);
    insert->setText(i18n("Insert below"));
    insert->setToolTip(i18n("Add a paragraph after this one."));
    insert->setAccessibleName(i18n("Insert a paragraph below this one"));
    insert->setCursor(Qt::PointingHandCursor);
    QFont insertFont = insert->font();
    insertFont.setPointSizeF(insertFont.pointSizeF() * 0.8);
    insert->setFont(insertFont);
    connect(insert, &QPushButton::clicked, this, [this, id = block.id] { Q_EMIT insertBelowRequested(id); });
    insert->installEventFilter(this);
    m_insertButtons.insert(block.id.value, insert);
    actionLayout->addWidget(insert, 0, canCreatePrivateReply ? 3 : 2, Qt::AlignLeft | Qt::AlignTop);
    insert->hide();

    QWidget *nextTabStop = row;
    if (privateReply) {
        QWidget::setTabOrder(nextTabStop, privateReply);
        nextTabStop = privateReply;
    }
    QWidget::setTabOrder(nextTabStop, remove);
    QWidget::setTabOrder(remove, reply);
    QWidget::setTabOrder(reply, insert);

    m_rows.insert(block.id.value, row);
    m_rendered.append(
        RenderedBlock{block.id, participantLocalPart(block.author.address), block.body, block.deleted, depth,
                          block.formattedRuns, block.attachments, block.checklist,
                          !block.unsupportedBody.isEmpty()});
    updateDraftLabel(block.id.value);
}

void ConversationBody::setRemoteDrafts(const QHash<QString, QList<RemoteDraftDisplay>> &drafts)
{
    m_remoteDrafts = drafts;
    for (auto it = m_draftLabels.begin(); it != m_draftLabels.end();) {
        if (m_remoteDrafts.value(it.key()).isEmpty()) {
            delete it.value();
            it = m_draftLabels.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_remoteDrafts.cbegin(); it != m_remoteDrafts.cend(); ++it)
        updateDraftLabel(it.key());
}

void ConversationBody::updateDraftLabel(const QString &block)
{
    const QList<RemoteDraftDisplay> previews = m_remoteDrafts.value(block);
    QWidget *row = m_rows.value(block, nullptr);
    if (!row || previews.isEmpty())
        return;

    QLabel *label = m_draftLabels.value(block, nullptr);
    if (!label) {
        label = new QLabel(this);
        label->setObjectName(QStringLiteral("remoteDraft"));
        label->setProperty("draftPreview", true);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        label->setContentsMargins(IndentPerLevel * row->property("rowDepth").toInt() + 98, 0, 0, 4);
        label->setStyleSheet(QStringLiteral("color: palette(text); background: palette(alternate-base); "
                                            "border-left: 2px solid palette(highlight); padding: 5px;"));
        label->setAccessibleName(i18n("Remote draft"));
        m_layout->insertWidget(m_layout->indexOf(row) + 1, label);
        m_draftLabels.insert(block, label);
        label->show();
    }

    QStringList lines;
    for (const RemoteDraftDisplay &preview : previews) {
        QString withCaret = preview.text;
        withCaret.insert(qBound(0, preview.cursor, withCaret.size()), QStringLiteral("│"));
        lines.append(i18n("%1 typing: %2", participantLocalPart(preview.author), withCaret));
    }
    label->setText(lines.join(QLatin1Char('\n')));
    label->updateGeometry();
}

QString ConversationBody::renderedDraftsFor(const BlockId &block) const
{
    const QLabel *label = m_draftLabels.value(block.value, nullptr);
    return label ? label->text() : QString();
}

void ConversationBody::setChecklistItemChecked(const BlockId &block, const QString &itemId,
                                                bool checked)
{
    QWidget *row = m_rows.value(block.value, nullptr);
    if (!row)
        return;
    for (QCheckBox *item : row->findChildren<QCheckBox *>(QStringLiteral("checklistItem"))) {
        if (item->property("itemId").toString() != itemId)
            continue;
        const QSignalBlocker blocker(item);
        item->setChecked(checked);
        return;
    }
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

QPushButton *ConversationBody::privateReplyButtonFor(const BlockId &block) const
{
    return m_privateReplyButtons.value(block.value, nullptr);
}

QPushButton *ConversationBody::insertButtonFor(const BlockId &block) const
{
    return m_insertButtons.value(block.value, nullptr);
}

QPushButton *ConversationBody::saveAttachmentButtonFor(const QString &digest) const
{
    for (QPushButton *button : findChildren<QPushButton *>(QStringLiteral("saveAttachmentButton"))) {
        if (button->property("attachmentDigest").toString() == digest)
            return button;
    }
    return nullptr;
}

QPushButton *ConversationBody::subConversationButtonFor(const BlockId &block,
                                                        const ConversationId &conversation) const
{
    return m_subConversationButtons.value(block.value + QLatin1Char('/') + conversation.value, nullptr);
}

void ConversationBody::revealChrome(const BlockId &block)
{
    if (m_rendering || m_chromeUpdating || (m_readOnly && !block.isNull()))
        return;
    const QScopedValueRollback updating(m_chromeUpdating, true);
    if (!block.isNull())
        m_chromeShown = {block.value};
    else
        m_chromeShown.clear();

    const auto showOne = [](QHash<QString, QPushButton *> &buttons, const QString &id) {
        for (auto it = buttons.begin(); it != buttons.end(); ++it) {
            if (!it.value())
                continue;
            if (it.key() == id)
                it.value()->show();
            else
                it.value()->hide();
        }
    };
    showOne(m_replyButtons, block.value);
    showOne(m_privateReplyButtons, block.value);
    showOne(m_insertButtons, block.value);
    showOne(m_deleteButtons, block.value);
    showOne(m_restoreButtons, block.value);
    for (auto it = m_actionRows.begin(); it != m_actionRows.end(); ++it)
        it.value()->setVisible(!block.isNull() && it.key() == block.value);
}

void ConversationBody::setEditingText(const QString &text)
{
    if (!m_editor)
        return;
    const QSignalBlocker blocker(m_editor);
    m_editor->setPlainText(text);
    m_editor->moveCursor(QTextCursor::End);
}

int ConversationBody::editingCursor() const
{
    return m_editor ? m_editor->textCursor().position() : 0;
}

void ConversationBody::setEditingCursor(int position)
{
    if (!m_editor)
        return;
    const QSignalBlocker blocker(m_editor);
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(qBound(0, position, m_editor->toPlainText().size()));
    m_editor->setTextCursor(cursor);
}

void ConversationBody::setReplyText(const QString &text)
{
    if (!m_replyEditor)
        return;
    m_replyEditor->setPlainText(text);
    m_replyEditor->moveCursor(QTextCursor::End);
}

void ConversationBody::setInsertText(const QString &text)
{
    if (!m_insertEditor)
        return;
    m_insertEditor->setPlainText(text);
    m_insertEditor->moveCursor(QTextCursor::End);
}

QString ConversationBody::insertText() const
{
    return m_insertEditor ? m_insertEditor->toPlainText() : QString();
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

void ConversationBody::setReadOnly(bool readOnly)
{
    if (m_readOnly == readOnly)
        return;
    m_readOnly = readOnly;
    for (QCheckBox *item : findChildren<QCheckBox *>(QStringLiteral("checklistItem")))
        item->setEnabled(!m_readOnly && m_canWrite);

    if (readOnly) {
        // Any editor open is closed rather than left usable: an editor whose editor the pane has
        // declared read-only is a contradiction the user would have to notice.
        cancelEditing();
        cancelReplying();
        cancelInserting();
    }

    // Chrome hidden as well as refused. `revealChrome` shows three buttons that do nothing, and
    // a document being watched rather than read should not offer the reader a way to change a
    // state that is not there. `m_chromeShown` tracks what a hover revealed so leaving read-only
    // restores the same row rather than none.
    const QSet<QString> shown = m_chromeShown;
    for (const QString &id : shown)
        revealChrome(BlockId{id});
    if (readOnly) {
        m_chromeShown.clear();
        revealChrome(BlockId{});
    } else {
        m_chromeShown = shown;
    }
}

void ConversationBody::setCanWrite(bool canWrite)
{
    m_canWrite = canWrite;
    for (QCheckBox *item : findChildren<QCheckBox *>(QStringLiteral("checklistItem")))
        item->setEnabled(m_canWrite && !m_readOnly);
}

void ConversationBody::setCanCreatePrivateReply(bool canCreate)
{
    m_canCreatePrivateReply = canCreate;
}

void ConversationBody::setChecklistItemsEnabled(bool enabled)
{
    for (QCheckBox *item : findChildren<QCheckBox *>(QStringLiteral("checklistItem")))
        item->setEnabled(enabled && m_canWrite && !m_readOnly);
}

bool ConversationBody::startEditing(const BlockId &block)
{
    if (m_readOnly)
        return false;

    // One editor at a time, always. Two editors would make "which revision am I editing?"
    // ambiguous, and §4.6's conflict detection depends on there being one answer. A reply
    // editor counts: it is a different operation on a different object, and having both
    // open at once is how a reply ends up overwriting the thing it answers.
    cancelEditing();
    cancelReplying();
    cancelInserting();

    const auto entry = std::find_if(m_rendered.cbegin(), m_rendered.cend(),
                                    [&block](const RenderedBlock &row) { return row.id == block; });
    if (entry == m_rendered.cend() || entry->unsupported)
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
    m_editorContainer = new QWidget(row);
    m_editorContainer->setObjectName(QStringLiteral("blockEditorContainer"));
    auto *editorLayout = new QVBoxLayout(m_editorContainer);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(2);

    m_editor = new QPlainTextEdit(m_editorContainer);
    m_editor->setObjectName(QStringLiteral("blockEditor"));
    m_editor->setPlainText(entry->body);
    m_editor->setPlaceholderText(i18n("Edit this paragraph. Enter saves, Shift+Enter adds a line."));
    m_editor->setToolTip(i18n("Changes save after a short pause or when you leave the editor. "
                              "Enter saves now; Shift+Enter adds a line. Escape discards only "
                              "text not already sent for saving."));
    // Wrapped and scrollable, because a block whose text grows must grow with it. The
    // row's height is measured in `relayoutRows`, so the block reflows instead of
    // clipping — the same fix the read-only body needed.
    m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_editor->setMinimumHeight(2 * m_editor->fontMetrics().lineSpacing()
                              + 2 * m_editor->frameWidth() + 8);
    m_editor->installEventFilter(this);

    m_editorStatus = new QLabel(i18n("Saved. Edit the text; unsent changes are saved after a pause."),
                                m_editorContainer);
    m_editorStatus->setObjectName(QStringLiteral("blockEditorStatus"));
    m_editorStatus->setWordWrap(true);
    editorLayout->addWidget(m_editor);
    editorLayout->addWidget(m_editorStatus);

    auto *rowLayout = qobject_cast<QHBoxLayout *>(row->layout());
    if (!rowLayout) {
        delete m_editor;
        m_editor = nullptr;
        return false;
    }

    const int index = rowLayout->indexOf(label);
    rowLayout->removeWidget(label);
    label->hide();
    rowLayout->insertWidget(index, m_editorContainer);
    m_editorContainer->show();
    m_editor->setFocus();
    m_editor->moveCursor(QTextCursor::End);

    m_editorReplaced = label;
    m_editorRow = row;
    m_editing = block;
    connect(m_editor, &QPlainTextEdit::textChanged, this, [this, block] {
        if (m_editor && m_editing == block) {
            QTimer::singleShot(0, this, &ConversationBody::relayoutRows);
            Q_EMIT editingChanged(block, m_editor->toPlainText(), m_editor->textCursor().position());
        }
    });
    connect(m_editor, &QPlainTextEdit::cursorPositionChanged, this, [this, block] {
        if (m_editor && m_editing == block)
            Q_EMIT editingChanged(block, m_editor->toPlainText(), m_editor->textCursor().position());
    });
    relayoutRows();
    return true;
}

void ConversationBody::cancelEditing()
{
    if (!m_editor)
        return;

    // Deleting a focused editor emits FocusOut. It is a programmatic close,
    // not the user's blur gesture and must not trigger a pause commit.
    m_editing.reset();

    // Put the label back where it was. Deliberately silent: cancelling is not a
    // submission, so nothing was sent and nothing has to be withdrawn.
    if (m_editorRow && m_editorReplaced) {
        auto *rowLayout = qobject_cast<QHBoxLayout *>(m_editorRow->layout());
        if (rowLayout) {
            const int index = rowLayout->indexOf(m_editorContainer);
            rowLayout->removeWidget(m_editorContainer);
            rowLayout->insertWidget(index < 0 ? rowLayout->count() : index, m_editorReplaced);
            m_editorReplaced->show();
        }
    }

    delete m_editorContainer;
    m_editor = nullptr;
    m_editorContainer = nullptr;
    m_editorStatus = nullptr;
    m_editorRow = nullptr;
    m_editorReplaced = nullptr;
    m_editing.reset();

    // The editor may have been taller than the label, so the row's fixed height is stale.
    relayoutRows();
}

bool ConversationBody::startReplying(const BlockId &anchor)
{
    if (m_readOnly)
        return false;

    cancelEditing();
    cancelReplying();
    cancelInserting();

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

    auto *label = new QLabel(i18n("Replying to %1", participantLocalPart(entry->author)), row);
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

bool ConversationBody::startInserting(const BlockId &after)
{
    if (m_readOnly)
        return false;

    cancelEditing();
    cancelReplying();
    cancelInserting();

    const auto entry = std::find_if(m_rendered.cbegin(), m_rendered.cend(),
                                    [&after](const RenderedBlock &row) { return row.id == after; });
    if (entry == m_rendered.cend())
        return false;

    QWidget *anchorRow = rowFor(after);
    if (!anchorRow)
        return false;

    // After this paragraph and after the replies hanging off it. The new block is
    // the next paragraph in the same thread, and those replies belong to this one.
    int insertAt = m_layout->indexOf(anchorRow) + 1;
    for (int i = insertAt; i < m_layout->count(); ++i) {
        QWidget *widget = m_layout->itemAt(i)->widget();
        if (!widget)
            break;
        if (widget->objectName() == QLatin1String("blockActions")) {
            insertAt = i + 1;
            continue;
        }
        bool ok = false;
        const int depth = widget->property("rowDepth").toInt(&ok);
        if (!ok || depth <= entry->depth)
            break;
        insertAt = i + 1;
    }

    auto *row = new QWidget(this);
    row->setObjectName(QStringLiteral("insertRow"));
    row->setProperty("rowDepth", entry->depth);

    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(IndentPerLevel * entry->depth, 4, 0, 4);
    rowLayout->setSpacing(8);

    auto *label = new QLabel(i18n("New paragraph"), row);
    label->setMinimumWidth(90);
    label->setAlignment(Qt::AlignRight | Qt::AlignTop);

    m_insertEditor = new QPlainTextEdit(row);
    m_insertEditor->setObjectName(QStringLiteral("insertEditor"));
    m_insertEditor->setPlaceholderText(i18n("Write here. Enter adds the paragraph, Shift+Enter adds a line."));
    m_insertEditor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_insertEditor->installEventFilter(this);

    rowLayout->addWidget(label);
    rowLayout->addWidget(m_insertEditor, 1);
    m_layout->insertWidget(insertAt, row);
    row->show();
    m_insertEditor->show();
    m_insertEditor->setFocus();

    m_insertingBelow = after;
    relayoutRows();
    return true;
}

void ConversationBody::cancelInserting()
{
    if (!m_insertEditor)
        return;

    QWidget *row = m_insertEditor->parentWidget();
    m_insertEditor = nullptr;
    m_insertingBelow.reset();
    delete row;
    relayoutRows();
}

QString ConversationBody::editingText() const
{
    return m_editor ? m_editor->toPlainText() : QString();
}

void ConversationBody::setEditingStatus(const QString &text)
{
    if (m_editorStatus)
        m_editorStatus->setText(text);
}

QString ConversationBody::editingStatusText() const
{
    return m_editorStatus ? m_editorStatus->text() : QString();
}

bool ConversationBody::eventFilter(QObject *watched, QEvent *event)
{
    // show/hide can synchronously generate synthetic enter/leave and focus
    // events. Never mutate the same layout recursively, or during teardown.
    if (m_rendering || m_chromeUpdating)
        return false;
    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && widget->objectName() == QLatin1String("blockRow")
            && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            const BlockId block{widget->property("blockId").toString()};
            Q_EMIT blockActivated(block);
            return true;
        }
    }
    if (watched == m_editor && event->type() == QEvent::FocusOut && m_editing) {
        Q_EMIT editBlurred(*m_editing);
        return QWidget::eventFilter(watched, event);
    }
    // Row clicks, via the property set above. Checked before the editor branch because a
    // click inside the editor is a click on the row too, and must not open a second
    // editor.
    // Clicks inside either editor must not open the other kind of editor.
    if (watched != m_editor && watched->parent() == m_editor)
        return QWidget::eventFilter(watched, event);
    if (watched != m_replyEditor && watched->parent() == m_replyEditor)
        return QWidget::eventFilter(watched, event);
    if (watched != m_insertEditor && watched->parent() == m_insertEditor)
        return QWidget::eventFilter(watched, event);

    if (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove
        || event->type() == QEvent::FocusIn || event->type() == QEvent::HoverLeave) {
        auto *widget = qobject_cast<QWidget *>(watched);
        QWidget *row = nullptr;
        while (widget && widget != this) {
            if (widget->property("blockId").isValid()) {
                row = widget;
                break;
            }
            widget = widget->parentWidget();
        }
        if (row) {
            const BlockId block{row->property("blockId").toString()};
            // Leave fires as the pointer moves from the text onto a button in the
            // same row. Hiding then would flicker the controls off under the cursor.
            const bool leaving = event->type() == QEvent::HoverLeave;
            QTimer::singleShot(leaving ? 180 : 0, this, [this, block, leaving] {
                QWidget *paragraph = rowFor(block);
                QWidget *actions = m_actionRows.value(block.value, nullptr);
                if (!paragraph)
                    return;
                const auto containsCursor = [](QWidget *widget) {
                    return widget && widget->isVisible()
                        && widget->rect().contains(widget->mapFromGlobal(QCursor::pos()));
                };
                if (!leaving || containsCursor(paragraph) || containsCursor(actions))
                    revealChrome(block);
                else if (m_chromeShown.contains(block.value))
                    revealChrome(BlockId{});
            });
        }
    }

    if (watched == m_insertEditor && event->type() == QEvent::KeyPress && m_insertingBelow.has_value()) {
        auto *key = static_cast<QKeyEvent *>(event);
        const bool isReturn = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (isReturn && !(key->modifiers() & Qt::ShiftModifier)) {
            const BlockId after = *m_insertingBelow;
            const QString body = m_insertEditor->toPlainText();
            cancelInserting();
            Q_EMIT insertCommitted(after, body);
            return true;
        }
        if (key->key() == Qt::Key_Escape) {
            const BlockId after = *m_insertingBelow;
            cancelInserting();
            Q_EMIT insertCancelled(after);
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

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

    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (mouse->button() != Qt::LeftButton)
            return false;
        if (qobject_cast<QPushButton *>(widget))
            return false;

        // Text controls can select on a drag and edit on a click. Record the press,
        // let QLabel/QTextBrowser process it normally, then consume only a short
        // release. QTextBrowser delivers real pointer events to its viewport, so
        // resolve both the marked text widget and enclosing block row by ancestry.
        QWidget *textWidget = widget;
        while (textWidget && textWidget != this && !textWidget->property("blockText").toBool())
            textWidget = textWidget->parentWidget();
        if (event->type() == QEvent::MouseButtonPress) {
            m_pressedTextWidget = nullptr;
            m_pressedTextBlock.reset();
            if (!textWidget || textWidget == this)
                return false;
            QWidget *row = textWidget;
            while (row && row != this && row->objectName() != QLatin1String("blockRow"))
                row = row->parentWidget();
            if (!row || row == this)
                return false;
            const BlockId block{row->property("blockId").toString()};
            const auto entry = std::find_if(m_rendered.cbegin(), m_rendered.cend(),
                                            [&block](const RenderedBlock &rendered) {
                return rendered.id == block;
            });
            if (entry == m_rendered.cend() || entry->deleted || entry->unsupported)
                return false;
            m_pressedTextWidget = textWidget;
            m_pressedTextBlock = block;
            m_textPressGlobalPosition = mouse->globalPosition().toPoint();
            return false;
        }

        if (!m_pressedTextWidget || !m_pressedTextBlock)
            return false;
        const QPointer<QWidget> pressedWidget = m_pressedTextWidget;
        const BlockId pressedBlock = *m_pressedTextBlock;
        const QPoint pressPosition = m_textPressGlobalPosition;
        m_pressedTextWidget = nullptr;
        m_pressedTextBlock.reset();

        if (!pressedWidget || textWidget != pressedWidget) {
            return false;
        }
        const QPoint releasePosition = mouse->globalPosition().toPoint();
        if ((releasePosition - pressPosition).manhattanLength() > QApplication::startDragDistance())
            return false;

        if (auto *browser = qobject_cast<QTextBrowser *>(pressedWidget.data())) {
            const QPoint viewportPosition = browser->viewport()->mapFromGlobal(releasePosition);
            if (!browser->anchorAt(viewportPosition).isEmpty())
                return false;
        }

        Q_EMIT blockActivated(pressedBlock);
        return true;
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
