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

/// Binds a `QString` that may be **null** as an empty string rather than as SQL NULL.
///
/// `QString()` is *null* and `QString("")` is *empty* — two different states that Qt's
/// `QVariant` driver does not distinguish when binding: a null `QString` becomes a null
/// `QVariant`, and a null `QVariant` is bound as `NULL`. Every `TEXT NOT NULL` column
/// therefore rejects it.
///
/// This is not hypothetical and it was not found by reading. §4.2 makes an empty title a
/// legal state — it is what "never renamed" looks like, and T-111 exists so an untitled wave
/// can be named rather than called "Untitled" — and writing one failed with
/// `NOT NULL constraint failed: conversation_state.title`. Worse, the failure was **silent
/// to the caller**: the event log had already accepted the event, `applyBatch` reported it
/// committed, and the only sign was a `qWarning` from the projection while the read side
/// kept serving the previous title. A projection that cannot apply a committed event breaks
/// the one invariant the whole design rests on, which is that the log is canonical and
/// replay reconstructs everything.
///
/// Every text column a projection writes goes through here rather than through
/// `addBindValue` directly, so the next `TEXT NOT NULL DEFAULT ''` column is covered by
/// construction instead of by remembering.
inline void bindText(QSqlQuery &query, const QString &value)
{
    // `QStringLiteral("")` rather than `QString("")`: the former points at a real
    // (empty) string literal and is therefore *not* null, which is the entire point.
    query.addBindValue(value.isNull() ? QStringLiteral("") : value);
}

} // namespace Wave