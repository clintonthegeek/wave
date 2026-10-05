// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/EmptyConversationSource.h"

namespace Wave
{

EmptyConversationSource::EmptyConversationSource(QObject *parent)
    : ConversationSource(parent)
{
}

EmptyConversationSource::~EmptyConversationSource() = default;

QList<ConversationSummary> EmptyConversationSource::conversations() const
{
    return {};
}

std::optional<ConversationView> EmptyConversationSource::conversation(const ConversationId &) const
{
    return std::nullopt;
}

QString EmptyConversationSource::describe() const
{
    return QStringLiteral("empty (no conversation store attached)");
}

} // namespace Wave
