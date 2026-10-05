// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QList>
#include <QString>

#include <QWidget>

class QLabel;
class QVBoxLayout;
class QWidget;

namespace Wave
{

/// One rendered block, as this widget produced it.
///
/// Exposed so a test asserts *what was rendered* rather than re-deriving it from the
/// `ConversationView` it was given. A test that recomputes the expected tree from the
/// input proves the input round-tripped, not that the rendering matched — which is
/// how a renderer that draws nothing passes its own test.
struct RenderedBlock
{
    /// The block's stable id. Present because it is what a reply anchors to and what
    /// a later click edits: content addressing, not an offset.
    BlockId id;
    /// §1.1's local part only, for display. Deriving the local part from an address
    /// is a display concern and lives here, in the widget, not in `Types.h` — which
    /// deliberately has no address parser, because splitting an address decides who a
    /// request is from.
    QString author;
    QString body;
    bool deleted = false;
    /// Nesting depth, 0 for the root thread. A *rendering* of manifest structure: see
    /// the note in `ConversationBody`.
    int depth = 0;

    friend bool operator==(const RenderedBlock &, const RenderedBlock &) = default;
};

/// Renders a `ConversationView`'s blocks, and nothing else.
///
/// ## Nesting is a rendering, never the shape
///
/// AGENTS.md is explicit: structure is separate from content, and replies must not
/// be modelled as nested containers in the canonical shape. This widget honours that
/// by never constructing a nested container at all — every block is a *sibling* in one
/// flat `QVBoxLayout`, and depth is carried in `RenderedBlock` for indentation
/// styling. A `QTreeWidget` whose items contain children would be a nested shape,
/// and the only thing separating it from the canonical model is which side of the
/// screen it is on.
///
/// ## Why flat, in preference to a tree widget
///
/// A tree view's model *is* a tree, and a tree model makes "is this nested?" the
/// default answer for every future question — including "where does a new block go?"
/// and "what happens to this subtree when I delete it?". Stage 1's hard parts are
/// ordering and anchoring, and neither needs a tree to express. If a later stage wants
/// collapse/expand, that is a view concern on top of the same flat list.
///
/// ## Depth comes from the manifest, not from the widget
///
/// Depth is derived from the thread tree — which thread anchors which — and never
/// cached in the source or recomputed from widget geometry. Schema §3.2 says so
/// outright: `thread_order` "deliberately exposes no depth column. Nesting depth is
/// derived from the thread tree at read time, because it is a function of state that
/// can change; a cached depth is a lie waiting for a `block.move`."
class ConversationBody : public QWidget
{
    Q_OBJECT

public:
    explicit ConversationBody(QWidget *parent = nullptr);
    ~ConversationBody() override;

    /// Renders `threads` as one flat list, root thread first.
    ///
    /// The parameter is the thread list rather than the whole view so the widget has
    /// no way to reach for a title or a participant list, and therefore no way to
    /// present something as conversation content that is not.
    void renderThreads(const QList<ThreadSummary> &threads);

    /// The blocks in the order they were rendered. This is the flat list; the order
    /// is the manifest's, resolved by the read side (§1.2's total order).
    QList<RenderedBlock> rendered() const { return m_rendered; }

    /// How many blocks are shown. Zero is a legitimate answer for a conversation
    /// whose every block is deleted.
    int blockCount() const { return m_rendered.size(); }

    /// The text of the placeholder shown when there are no live blocks.
    QString emptyText() const;

    /// The deepest nesting level rendered, 0 when everything is in the root thread.
    /// Asserted by the shell test so "replies are not rendered as children" has a
    /// number attached.
    int maxDepth() const;

protected:
    /// The width changed, so every wrapped body has to be re-measured.
    ///
    /// Out of line rather than inline because the reason is not obvious and the comment
    /// is load-bearing: a word-wrapped `QLabel` cannot be sized by a layout, and this is
    /// where the real width finally exists.
    void resizeEvent(QResizeEvent *event) override;

private:
    /// Appends one block's row to the flat layout, indented by `depth`.
    void appendBlock(const BlockSummary &block, int depth);

    /// Re-measures every wrapped body at the width actually available.
    void relayoutRows();

    QVBoxLayout *m_layout = nullptr;
    QList<RenderedBlock> m_rendered;
};

} // namespace Wave