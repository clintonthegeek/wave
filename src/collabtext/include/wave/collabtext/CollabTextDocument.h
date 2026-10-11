// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Document.h"

#include <collabtext/Engine.h>

#include <QHash>

#include <functional>
#include <memory>

namespace Wave::CollabTextAdapter
{

/// Injected per-stream writer authority. Read projections use deterministic
/// ProjectionAllocator identities; local edits require a durable producer.
using WriterIdentityFactory = std::function<CollabText::Crdt::SharedIdentityAllocator(
    const ConversationId &, const BlockId &, std::uint64_t epoch)>;
using LocalHistoryLoad = std::function<bool(const ConversationId &, const BlockId &, std::uint64_t,
                                            QByteArray &, QString &)>;
using LocalHistorySave = std::function<bool(const ConversationId &, const BlockId &, std::uint64_t,
                                            const QByteArray &, QString &)>;

/// Pinned CollabText implementation of Wave's block-body seam. Structural
/// order, reply structure, event sequencing and authorization remain outside.
class CollabTextDocument final : public Document
{
    Q_OBJECT

public:
    CollabTextDocument(ConversationId conversation,
                       std::uint64_t epoch,
                       WriterIdentityFactory writerIdentity = {},
                       LocalHistoryLoad loadLocalHistory = {},
                       LocalHistorySave saveLocalHistory = {},
                       QObject *parent = nullptr);
    ~CollabTextDocument() override;

    void createBlock(const BlockId &block, const BlockBody &body, Revision initialRevision) override;
    void clear() override;
    QList<BlockId> blockIds() const override;
    bool contains(const BlockId &block) const override;
    std::optional<BlockBody> body(const BlockId &block) const override;
    Revision revision(const BlockId &block) const override;
    BodyWriteResult setBody(const BlockId &block, Revision expectedRevision, const BlockBody &body) override;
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
    DocumentUpdateResult applyAcceptedUpdate(const BlockId &block, const QByteArray &update) override;
    DocumentUpdateResult applyFormatMutation(const BlockId &block,
                                             const FormatMutation &mutation) override;
    std::optional<FormatMutation> createFormatMutation(const BlockId &block,
                                                       qsizetype start,
                                                       qsizetype end,
                                                       InlineFormatKind kind,
                                                       const QString &target,
                                                       const QString &spanId) override;
    std::optional<DocumentUpdateProducer> producerIdentity(const QByteArray &update) const override;
    Position anchorAt(const BlockId &block, qsizetype offset, AnchorAffinity affinity) override;
    AnchorResolution resolveAnchor(const BlockId &block, const Position &position) const override;

private:
    struct Entry;
    std::shared_ptr<Entry> createEntry(const BlockId &block) const;

    ConversationId m_conversation;
    std::uint64_t m_epoch;
    WriterIdentityFactory m_writerIdentity;
    LocalHistoryLoad m_loadLocalHistory;
    LocalHistorySave m_saveLocalHistory;
    QHash<QString, std::shared_ptr<Entry>> m_entries;
};

} // namespace Wave::CollabTextAdapter
