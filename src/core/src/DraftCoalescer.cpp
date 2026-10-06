// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/DraftCoalescer.h"

namespace Wave
{

std::optional<DraftCoalescer::Held> DraftCoalescer::note(const QString &key, const Actor &author,
                                                        const DraftPreview &draft, qint64 nowMs)
{
    Slot &slot = m_slots[key];
    slot.held = Held{author, draft};
    if (slot.lastSent < 0 || nowMs - slot.lastSent >= DraftPreviewIntervalMs) {
        slot.lastSent = nowMs;
        slot.pending = false;
        return slot.held;
    }
    slot.pending = true;
    slot.holdUntil = slot.lastSent + DraftPreviewIntervalMs;
    return std::nullopt;
}

bool DraftCoalescer::cancel(const QString &key)
{
    const auto it = m_slots.find(key);
    if (it == m_slots.end())
        return false;
    const bool wasPending = it->pending;
    it->pending = false;
    return wasPending;
}

QList<DraftCoalescer::Held> DraftCoalescer::flush(qint64 nowMs)
{
    QList<Held> due;
    for (auto it = m_slots.begin(); it != m_slots.end(); ++it) {
        if (!it->pending || nowMs < it->holdUntil)
            continue;
        it->pending = false;
        it->lastSent = nowMs;
        due.append(it->held);
    }
    return due;
}

qint64 DraftCoalescer::nextDue(qint64 nowMs) const
{
    Q_UNUSED(nowMs)
    qint64 due = -1;
    for (auto it = m_slots.cbegin(); it != m_slots.cend(); ++it) {
        if (!it->pending)
            continue;
        if (due < 0 || it->holdUntil < due)
            due = it->holdUntil;
    }
    return due;
}

} // namespace Wave
