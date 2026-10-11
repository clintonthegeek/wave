// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Document.h"
#include "wave/Position.h"
#include "wave/Types.h"

#include <QHash>
#include <QList>

namespace Wave
{

/// The stages 1–3 `Document`: one string per block, replaced wholesale.
///
/// It is intentionally stupid, because the plan is that a hard subsystem
/// replaces an intentionally stupid subsystem behind an unchanged interface
/// (ROADMAP.md). Stage 4 substitutes a CRDT under the same header and the
/// conversation model does not notice; until then this makes stages 1–3 work,
/// which is the majority of the value of this project.
class WholeDocumentDocument : public Document
{
    Q_OBJECT

public:
    explicit WholeDocumentDocument(QObject *parent = nullptr);
    ~WholeDocumentDocument() override;

    void createBlock(const BlockId &block,
                     const BlockBody &body,
                     Revision initialRevision) override;

    void clear() override;

    QList<BlockId> blockIds() const override;
    bool contains(const BlockId &block) const override;
    std::optional<BlockBody> body(const BlockId &block) const override;
    Revision revision(const BlockId &block) const override;

    BodyWriteResult setBody(const BlockId &block,
                                  Revision expectedRevision,
                                  const BlockBody &body) override;
    DocumentUpdateResult createTextUpdate(const BlockId &block,
                                          qsizetype start,
                                          qsizetype removeLength,
                                          const QString &insertText) override;
    DocumentMarkerUpdateResult createMarkerUpdate(const BlockId &block,
                                                   qsizetype offset,
                                                   AnchorAffinity affinity) override;
    DocumentMarkerUpdateResult createMarkerCompensationUpdate(const BlockId &block,
                                                               const Position &position,
                                                               bool restore) override;
    void rememberAnchorPosition(const BlockId &block, const Position &position) override;
    DocumentUpdateResult applyAcceptedUpdate(const BlockId &block,
                                             const QByteArray &update) override;
    DocumentUpdateResult applyFormatMutation(const BlockId &block, const FormatMutation &mutation) override;
    std::optional<FormatMutation> createFormatMutation(const BlockId &block, qsizetype start, qsizetype end,
                                                        InlineFormatKind kind, const QString &target,
                                                        const QString &spanId) override;
    std::optional<DocumentUpdateProducer> producerIdentity(const QByteArray &update) const override;

    Position anchorAt(const BlockId &block, qsizetype offset, AnchorAffinity affinity) override;
    AnchorResolution resolveAnchor(const BlockId &block, const Position &position) const override;

private:
    struct Entry
    {
        BlockBody body;
        Revision revision = NoRevision;
    };

    QHash<QString, Entry> m_entries;
};

} // namespace Wave
