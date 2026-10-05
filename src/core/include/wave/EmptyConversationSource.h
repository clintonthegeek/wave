// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"

#include <QObject>

namespace Wave
{

/// The source the three-pane shell ships with: it has no conversations.
///
/// ## This is not a stub, it is the honest stage-1 answer
///
/// T-101's brief is "read-only over empty state". There is no conversation model
/// until T-102 and no block rendering until T-103, so a source that reported
/// invented rows would produce a UI indistinguishable from the finished thing —
/// and this repository has already lost time to a placeholder that looked like
/// progress (`MainWindow`'s stage-0 note says exactly that).
///
/// So it reports none, and says so in `describe()`. The alternative was a
/// hard-coded list, which costs the same and teaches the reader that a fake
/// conversation is a conversation.
///
/// T-102 replaces this class with `StoreConversationSource` behind the same
/// interface. Nothing in `src/app` changes when it does — that is the whole
/// argument of ADR 0007.
class EmptyConversationSource : public ConversationSource
{
    Q_OBJECT

public:
    explicit EmptyConversationSource(QObject *parent = nullptr);
    ~EmptyConversationSource() override;

    QList<ConversationSummary> conversations() const override;
    std::optional<ConversationView> conversation(const ConversationId &id) const override;
    QString describe() const override;
};

} // namespace Wave

