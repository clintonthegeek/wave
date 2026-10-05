// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QSqlQuery>

namespace Wave
{

/// Binds a 64-bit integer to a STRICT INTEGER column.
///
/// `QVariant` has converting constructors from both `qlonglong` and `qulonglong`,
/// so passing a bare `std::int64_t` is ambiguous on any platform where it is a
/// distinct type from either — which is everywhere. Nine of the store's binds
/// hit that, and each site that "fixed" it with a cast fixed only its own.
///
/// Going through `qlonglong` is not a workaround: SQLite's INTEGER is a signed
/// 64-bit value, and an explicit conversion says that rather than letting overload
/// resolution guess. It also matters for the STRICT tables, which will refuse a
/// value that arrived as anything but an integer.
inline void bindSeq(QSqlQuery &query, Seq seq)
{
    query.addBindValue(static_cast<qlonglong>(seq.value));
}

inline void bindInt64(QSqlQuery &query, std::int64_t value)
{
    query.addBindValue(static_cast<qlonglong>(value));
}

/// Binds an optional sequence: `NULL` when absent, which is how `left_seq` and a
/// null `Position` are represented rather than by a sentinel value. A sentinel
/// would be indistinguishable from a real sequence number zero, and sequence
/// numbers start at one, so the ambiguity would be theoretical — but "theoretical"
/// is how schema bugs survive.
inline void bindOptionalSeq(QSqlQuery &query, const std::optional<Seq> &seq)
{
    if (seq.has_value()) {
        bindSeq(query, *seq);
    } else {
        query.addBindValue(QVariant());
    }
}

} // namespace Wave