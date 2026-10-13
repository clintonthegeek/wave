// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Document.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <cmath>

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

std::optional<BlockBody> BlockBody::fromCanonicalBody(BodyFormat format,
                                                       const QString &body,
                                                       QString *error)
{
    if (!format.isValid()) {
        if (error)
            *error = QStringLiteral("body format is not registered");
        return std::nullopt;
    }
    if (format == BodyFormat::textPlain())
        return plainText(body);
    if (format != BodyFormat::waveBlocksJson()) {
        if (error)
            *error = QStringLiteral("unsupported body format");
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray()) {
        if (error)
            *error = QStringLiteral("typed body must be a JSON array");
        return std::nullopt;
    }

    QList<TypedNode> nodes;
    for (const QJsonValue &value : document.array()) {
        if (!value.isObject()) {
            if (error)
                *error = QStringLiteral("typed body node must be an object");
            return std::nullopt;
        }
        const QJsonObject object = value.toObject();
        const QString type = object.value(QStringLiteral("type")).toString();
        const QStringList keyList = object.keys();
        const QSet<QString> keys(keyList.cbegin(), keyList.cend());
        if (type == QStringLiteral("text")) {
            if (keys != QSet<QString>{QStringLiteral("type"), QStringLiteral("text")}
                || !object.value(QStringLiteral("text")).isString()) {
                if (error)
                    *error = QStringLiteral("malformed text node");
                return std::nullopt;
            }
            nodes.append(TypedNode{TypedNodeKind::Text,
                                   object.value(QStringLiteral("text")).toString(),
                                   QString()});
        } else if (type == QStringLiteral("attachment")) {
            if (keys != QSet<QString>{QStringLiteral("type"), QStringLiteral("version"),
                                      QStringLiteral("blob"), QStringLiteral("media_type"),
                                      QStringLiteral("size"), QStringLiteral("name")}
                || !object.value(QStringLiteral("version")).isDouble()
                || object.value(QStringLiteral("version")).toInt(-1) != 1
                || !object.value(QStringLiteral("blob")).isString()
                || !object.value(QStringLiteral("media_type")).isString()
                || !object.value(QStringLiteral("size")).isDouble()
                || !object.value(QStringLiteral("name")).isString()) {
                if (error)
                    *error = QStringLiteral("malformed attachment node");
                return std::nullopt;
            }
            const QJsonValue sizeValue = object.value(QStringLiteral("size"));
            const double sizeNumber = sizeValue.toDouble(-1.0);
            if (sizeNumber < 0.0 || sizeNumber > AttachmentReference::MaximumBytes
                || std::floor(sizeNumber) != sizeNumber) {
                if (error)
                    *error = QStringLiteral("attachment size is outside its exact integer range");
                return std::nullopt;
            }
            auto reference = AttachmentReference::create(
                object.value(QStringLiteral("blob")).toString(),
                object.value(QStringLiteral("media_type")).toString(),
                static_cast<qint64>(sizeNumber),
                object.value(QStringLiteral("name")).toString());
            if (!reference) {
                if (error)
                    *error = QStringLiteral("invalid attachment reference metadata");
                return std::nullopt;
            }
            TypedNode node;
            node.kind = TypedNodeKind::Attachment;
            node.attachment = std::move(reference);
            nodes.append(std::move(node));
        } else {
            if (error)
                *error = QStringLiteral("unregistered typed body node");
            return std::nullopt;
        }
    }
    return fromNodes(format, std::move(nodes));
}

QString BlockBody::canonicalBody() const
{
    if (m_format == BodyFormat::textPlain())
        return toPlainText();
    QJsonArray array;
    for (const TypedNode &node : m_nodes) {
        if (node.kind == TypedNodeKind::Text) {
            array.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                     {QStringLiteral("text"), node.text}});
        } else if (node.kind == TypedNodeKind::Attachment && node.attachment) {
            const AttachmentReference &reference = *node.attachment;
            array.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("attachment")},
                                     {QStringLiteral("version"), 1},
                                     {QStringLiteral("blob"), reference.digest()},
                                     {QStringLiteral("media_type"), reference.mediaType()},
                                     {QStringLiteral("size"), static_cast<double>(reference.size())},
                                     {QStringLiteral("name"), reference.name()}});
        }
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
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
