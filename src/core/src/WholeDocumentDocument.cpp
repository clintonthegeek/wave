// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/WholeDocumentDocument.h"

#include <QString>

namespace Wave
{

WholeDocumentDocument::WholeDocumentDocument(QObject *parent)
    : Document(parent)
{
}

WholeDocumentDocument::~WholeDocumentDocument() = default;

void WholeDocumentDocument::createBlock(const BlockId &block, const BlockBody &body, Revision initialRevision)
{
    // Last writer wins by `createBlock` order, which for a replay is `seq` order
    // and for an applied batch is the batch's own order. Either way the log
    // decided, not this engine: `block.insert` creates from nothing, exactly
    // once (§4.5).
    Entry entry;
    entry.body = body;
    entry.revision = initialRevision;
    m_entries.insert(block.value, std::move(entry));
}

void WholeDocumentDocument::clear()
{
    // Announce the drops: "drop the derived tables and replay" (§5) and playback
    // to a sequence number (§9.2) both rebuild through this call, and a
    // subscriber holding block handles needs to hear about it.
    const auto previous = blockIds();
    m_entries.clear();
    for (const auto &block : previous) {
        Q_EMIT blockDropped(block);
    }
}

QList<BlockId> WholeDocumentDocument::blockIds() const
{
    // Deliberately unordered. Order is `ORDER BY sort_key, block_id` over the
    // projection (§1.2); an engine that also returned an order would be a second
    // source of structural truth, and §4.7 is explicit that a move is a manifest
    // event.
    QList<BlockId> ids;
    ids.reserve(m_entries.size());
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
        ids.append(BlockId{it.key()});
    }
    return ids;
}

bool WholeDocumentDocument::contains(const BlockId &block) const
{
    return m_entries.contains(block.value);
}

std::optional<BlockBody> WholeDocumentDocument::body(const BlockId &block) const
{
    const auto it = m_entries.constFind(block.value);
    if (it == m_entries.cend()) {
        return std::nullopt;
    }
    return it->body;
}

Revision WholeDocumentDocument::revision(const BlockId &block) const
{
    const auto it = m_entries.constFind(block.value);
    return it == m_entries.cend() ? NoRevision : it->revision;
}

BodyWriteResult WholeDocumentDocument::setBody(const BlockId &block, Revision expectedRevision, const BlockBody &body)
{
    const auto it = m_entries.find(block.value);
    if (it == m_entries.end()) {
        return BodyWriteResult::BlockMissing;
    }
    if (it->revision != expectedRevision) {
        return BodyWriteResult::RevisionMismatch;
    }

    it->body = body;
    // §4.6: a body replacement increments the revision. A move does not (§4.7),
    // which is the whole reason the two counters exist.
    it->revision = Revision{it->revision.value + 1};

    Q_EMIT bodyChanged(block, it->body, it->revision);
    return BodyWriteResult::Written;
}

DocumentUpdateResult WholeDocumentDocument::createTextUpdate(const BlockId &block,
                                                              qsizetype start,
                                                              qsizetype removeLength,
                                                              const QString &insertText)
{
    Q_UNUSED(start)
    Q_UNUSED(removeLength)
    Q_UNUSED(insertText)
    const auto current = body(block);
    return {current ? DocumentUpdateStatus::Unsupported : DocumentUpdateStatus::BlockMissing,
            {}, QStringLiteral("whole-body Document does not support shared text updates"),
            current && current->format() == BodyFormat::textPlain()};
}

DocumentMarkerUpdateResult WholeDocumentDocument::createMarkerUpdate(const BlockId &block,
                                                                      qsizetype offset,
                                                                      AnchorAffinity affinity)
{
    Q_UNUSED(offset)
    Q_UNUSED(affinity)
    return {contains(block) ? DocumentUpdateStatus::Unsupported : DocumentUpdateStatus::BlockMissing,
            {}, Position::null(), QStringLiteral("whole-document adapter has no inline markers")};
}

DocumentMarkerUpdateResult WholeDocumentDocument::createMarkerCompensationUpdate(const BlockId &block,
                                                                                  const Position &position,
                                                                                  bool restore)
{
    Q_UNUSED(position)
    Q_UNUSED(restore)
    return {contains(block) ? DocumentUpdateStatus::Unsupported : DocumentUpdateStatus::BlockMissing,
            {}, Position::null(), QStringLiteral("whole-document adapter has no inline markers")};
}

void WholeDocumentDocument::rememberAnchorPosition(const BlockId &block, const Position &position)
{
    Q_UNUSED(block)
    Q_UNUSED(position)
}

DocumentUpdateResult WholeDocumentDocument::applyAcceptedUpdate(const BlockId &block,
                                                                const QByteArray &update)
{
    Q_UNUSED(update)
    return {contains(block) ? DocumentUpdateStatus::Unsupported : DocumentUpdateStatus::BlockMissing,
            {}, QStringLiteral("whole-body Document cannot apply shared text updates")};
}

DocumentUpdateResult WholeDocumentDocument::applyFormatMutation(const BlockId &block, const FormatMutation &mutation)
{
    Q_UNUSED(mutation)
    return {contains(block) ? DocumentUpdateStatus::Unsupported : DocumentUpdateStatus::BlockMissing,
            {}, QStringLiteral("whole-document adapter cannot represent identity-bounded formatting")};
}

std::optional<FormatMutation> WholeDocumentDocument::createFormatMutation(const BlockId &block,
                                                                          qsizetype start, qsizetype end,
                                                                          InlineFormatKind kind,
                                                                          const QString &target,
                                                                          const QString &spanId)
{
    Q_UNUSED(start) Q_UNUSED(end) Q_UNUSED(kind) Q_UNUSED(target) Q_UNUSED(spanId)
    return std::nullopt;
}

std::optional<DocumentUpdateProducer> WholeDocumentDocument::producerIdentity(const QByteArray &update) const
{
    Q_UNUSED(update)
    return std::nullopt;
}

Position WholeDocumentDocument::anchorAt(const BlockId &block, qsizetype offset, AnchorAffinity affinity)
{
    Q_UNUSED(block)
    Q_UNUSED(offset)
    Q_UNUSED(affinity)

    // A null Position, and it is the *correct* answer rather than a stub: there
    // is no engine behind this one that can express a position within a block,
    // and §1 defines a null position as "the whole block". §12 confirms it —
    // `position` stays null until stage 4 and anchors remain valid while null.
    //
    // What this does mean is that `affinity` has nowhere to go yet. That is fine
    // today and fatal later: the day a real engine arrives, affinity is the first
    // thing it must honour, because an engine that ignores it makes left- and
    // right-affinity anchors behave identically and inline replies jump (ADR
    // 0004, defect 1). Keeping the parameter in the interface now is what makes
    // that a bug in an adapter we own.
    return Position::null();
}

AnchorResolution WholeDocumentDocument::resolveAnchor(const BlockId &block, const Position &position) const
{
    if (!contains(block)) {
        return AnchorStatus::Gone;
    }
    if (!position.isNull()) {
        // This adapter supports whole-block positions only. A nonempty token,
        // including one a future engine wrote correctly, is unreadable here.
        // `Detached` would rehome it onto the block (ADR 0009). That answer is
        // legal only for an adapter that understood the token and can see that
        // its node is gone. This one cannot tell those apart, so the token
        // stays Stale and is not drawn as a whole-block anchor.
        return AnchorStatus::Stale;
    }
    return ResolvedOffset{0};
}

} // namespace Wave
