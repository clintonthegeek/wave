// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/WaveTransport.h"

#include <QHash>
#include <QList>
#include <QString>

#include <optional>

namespace Wave
{

/// One key for "this person, this block". The actor address is empty on the
/// client, which has only one identity; the server fills it so two people
/// typing in one paragraph do not collapse into each other.
inline QString draftPreviewKey(const Actor &author, const ConversationId &conversation,
                               const BlockId &block)
{
    return author.address + QLatin1Char('\n') + conversation.value + QLatin1Char('\n') + block.value;
}

/// Holds a draft that arrived inside the throttle window and hands back the
/// latest one when the window ends.
///
/// The first draft in a quiet window is returned immediately, so a single
/// keystroke is not delayed. Anything further for the same key inside
/// `DraftPreviewIntervalMs` replaces what is held. Callers send only what
/// `note` and `flush` return. A withdraw cancels the held one; it does not
/// erase the window, so a burst cannot be restarted by withdrawing.
class DraftCoalescer
{
public:
    struct Held
    {
        Actor author;
        DraftPreview draft;
    };

    /// The draft to send now, or nothing when this one is held for later.
    std::optional<Held> note(const QString &key, const Actor &author, const DraftPreview &draft,
                             qint64 nowMs);

    /// Drops a held draft for `key`. True when one was waiting to be sent.
    bool cancel(const QString &key);

    /// Held drafts whose window has elapsed. Each becomes the start of a new window.
    QList<Held> flush(qint64 nowMs);

    /// When the next held draft is due, or -1 when nothing is held.
    qint64 nextDue(qint64 nowMs) const;

    void clear() { m_slots.clear(); }

private:
    struct Slot
    {
        Held held;
        qint64 lastSent = -1;
        bool pending = false;
        qint64 holdUntil = 0;
    };

    QHash<QString, Slot> m_slots;
};

} // namespace Wave
