// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Refusal.h"

namespace Wave
{

const Refusal &Refusal::instance()
{
    // Function-local static, so the one refusal value is constructed on first
    // use and there is no global initialisation order to get wrong.
    static const Refusal theOneRefusal;
    return theOneRefusal;
}

QString Refusal::reason() const
{
    // §7.3: "The response is a fixed string plus a machine-readable code from a
    // closed enumeration that carries no information. Detail goes to the host's
    // logs."
    //
    // Not i18n'd, and that is deliberate rather than an oversight. This string is
    // not shown to a user — a refusal tells an actor nothing, including who to
    // ask — so translating it would suggest it means something to somebody.
    return QStringLiteral("not permitted");
}

QString rejectionReasonId(Rejected::Reason reason)
{
    switch (reason) {
    case Rejected::Reason::ConversationExists:
        return QStringLiteral("conversation-exists");
    case Rejected::Reason::BlockAlreadyExists:
        return QStringLiteral("block-already-exists");
    case Rejected::Reason::BlockMissing:
        return QStringLiteral("block-missing");
    case Rejected::Reason::BlockDeleted:
        return QStringLiteral("block-deleted");
    case Rejected::Reason::ThreadMissing:
        return QStringLiteral("thread-missing");
    case Rejected::Reason::NamedBlockMissing:
        return QStringLiteral("named-block-missing");
    case Rejected::Reason::StaleRevision:
        return QStringLiteral("stale-revision");
    }
    return QStringLiteral("rejected");
}

} // namespace Wave
