// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>

namespace Wave
{

/// The host's ordering-key generator: the component protocol §1.2 calls
/// `Document`'s.
///
/// **It is here and not behind `Document` because the frozen `Document` seam
/// deliberately has no order API** — `blockIds()` is unordered on purpose and
/// §4.7 puts ordering in the projection's physical storage. §1.2 and §4.7 pull
/// in opposite directions on where a key generator lives; this file is the
/// reconciliation, and it is called out in the T-006 report rather than papered
/// over. What §1.2's *rules* are all still obeyed:
///
///   * Keys are opaque, lexicographically-comparable strings. Clients never
///     generate, parse or construct one; conversation-model code never reads one.
///   * Keys are dense: inserting between two neighbours rewrites nothing.
///   * `(sort_key, block_id)` is a total order, so two replicas cannot disagree on
///     a tie-break.
///
/// ## The encoding
///
/// 62 symbols in ASCII order — `0-9`, `A-Z`, `a-z` — so a key is an alphanumeric
/// string and `ORDER BY sort_key COLLATE BINARY` is a plain byte comparison
/// (schema §1.5: binary, not `NOCASE`; these are opaque bytes, not text).
/// Alphanumeric rather than raw bytes is deliberate: the column is `TEXT`, a
/// `STRICT` table refuses a blob, and a key containing a NUL or an invalid UTF-8
/// sequence would be a corrupt `QString` the moment anything read it back.
///
/// A key of digits `d₁…dₙ` denotes the base-62 *fraction*
/// `V = d₁/62 + d₂/62² + … + dₙ/62ⁿ`. Lexicographic byte order and numeric order
/// of `V` are the same order, which is the property the whole scheme rests on,
/// and every key this class returns has a strictly greater `V` than the bound it
/// was derived from.
///
/// The empty string is **not** a key. It is the "-infinity" bound `between`
/// accepts, so that one function answers "before everything" as well as
/// "between these two".
///
/// ## The cost, stated rather than discovered later
///
/// Keys grow in width as a thread grows, and nothing ever shrinks: density
/// (§1.2) means no existing key may be rewritten, and a key space with
/// `62ⁿ` positions at width `n` cannot be walked one step at a time without
/// spending a width. `atEnd` therefore adds one character per 61 appends, and
/// repeated insertion at one point adds about one character per five. This is the
/// price of the choice §1.2 makes deliberately — integer ordinals would be
/// short and would need rewriting, which is exactly the last-writer-drops-a-
/// reply failure the section exists to prevent — and §12 already names the key
/// format provisional. A future ordering adapter must rebuild compatible order
/// from accepted structural events; opaque keys are not engine position tokens.
struct OrderKeys
{
    /// A key strictly between `lower` and `upper`, compared as byte strings. An
    /// empty `lower` means "before everything" and an empty `upper` means "after
    /// everything", so this one function answers start, end and between.
    ///
    /// Always succeeds. Density is the whole requirement of §1.2 and a generator
    /// that could run out of room would turn every later insert into a rewrite.
    static QByteArray between(const QByteArray &lower, const QByteArray &upper);

    /// The key a thread's first block gets. Not a bound on later keys: inserting
    /// before it produces a *smaller* key, which is the point.
    static QByteArray first();

    /// The key after `last`, for a block appended at the end of a thread. The
    /// same thing as `between(last, {})`.
    static QByteArray atEnd(const QByteArray &last);
};

} // namespace Wave
