// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Document.h"

namespace Wave
{

Document::Document(QObject *parent)
    : QObject(parent)
{
}

Document::~Document() = default;

BlockBody::BlockBody()
    : m_format(BodyFormat::textPlain())
{
}

BlockBody BlockBody::plainText(const QString &text)
{
    BlockBody result;
    if (!text.isEmpty()) {
        result.m_nodes.append(TypedNode{TypedNodeKind::Text, text, QString()});
    }
    return result;
}

BlockBody BlockBody::fromNodes(BodyFormat format, QList<TypedNode> nodes)
{
    BlockBody result;
    // An unregistered identifier cannot become a body format. §4.0 rejects
    // unknown fields rather than ignoring them, and a format is a field.
    result.m_format = format.isValid() ? format : BodyFormat::textPlain();
    result.m_nodes = std::move(nodes);
    return result;
}

QString BlockBody::toPlainText() const
{
    QString text;
    for (const auto &node : m_nodes) {
        switch (node.kind) {
        case TypedNodeKind::Text:
        case TypedNodeKind::Emphasis:
        case TypedNodeKind::Link:
            text += node.text;
            break;
        case TypedNodeKind::LineBreak:
            text += QLatin1Char('\n');
            break;
        case TypedNodeKind::Attachment:
            // A typed node with no inline text (§4.5.3; stage 8). Rendering it
            // as its filename would be inventing content.
            break;
        }
    }
    return text;
}

QString bodyWriteResultId(BodyWriteResult result)
{
    switch (result) {
    case BodyWriteResult::Written:
        return QStringLiteral("written");
    case BodyWriteResult::RevisionMismatch:
        return QStringLiteral("revision-mismatch");
    case BodyWriteResult::BlockMissing:
        return QStringLiteral("block-missing");
    case BodyWriteResult::BlockDeleted:
        return QStringLiteral("block-deleted");
    case BodyWriteResult::UnsupportedFormat:
        return QStringLiteral("unsupported-format");
    }
    return QStringLiteral("written");
}

} // namespace Wave
