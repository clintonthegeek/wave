// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/ConversationSearch.h"

namespace Wave
{

qsizetype searchUnicodeScalarCount(const QString &text)
{
    qsizetype count = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i).isHighSurrogate() && i + 1 < text.size()
            && text.at(i + 1).isLowSurrogate())
            ++i;
        ++count;
    }
    return count;
}

} // namespace Wave
