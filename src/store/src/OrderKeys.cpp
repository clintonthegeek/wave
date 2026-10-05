// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/OrderKeys.h"

namespace Wave
{

namespace
{

/// The alphabet, in ascending byte order. Ascending is the whole reason the
/// indices below mean what they do: index order and byte order agree, so
/// comparing two encoded keys as strings is comparing their numeric values.
constexpr char Alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
constexpr int AlphabetSize = 62;
constexpr char MaxSymbol = Alphabet[AlphabetSize - 1];
constexpr char MinSymbol = Alphabet[1];

int symbolAt(char symbol)
{
    const auto byte = static_cast<unsigned char>(symbol);
    if (byte >= '0' && byte <= '9') {
        return byte - '0';
    }
    if (byte >= 'A' && byte <= 'Z') {
        return byte - 'A' + 10;
    }
    return byte - 'a' + 36;
}

} // namespace

QByteArray OrderKeys::first()
{
    // Symbol 1, the smallest symbol that is not also the "no key" value. Symbol 0
    // denotes a fraction of exactly zero, which is the empty string's value, so a
    // key of "0" would be a second spelling of "no key at all".
    return QByteArray(1, MinSymbol);
}

QByteArray OrderKeys::atEnd(const QByteArray &last)
{
    if (last.isEmpty()) {
        return first();
    }

    // Increment the rightmost symbol that is not already the maximum, and set the
    // symbols after it to zero. A trailing zero contributes nothing to V, so the
    // suffix is then trimmed: "20" and "2" denote the same fraction, and the
    // shorter spelling is the one worth storing.
    //
    // When every symbol is already the maximum there is no larger key of this
    // width — V is capped just below 1 — so one symbol is appended instead. That
    // is the linear-growth case, and it is the cost density buys (§1.2).
    QByteArray out = last;
    qsizetype at = out.size() - 1;
    while (at >= 0 && out.at(at) == MaxSymbol) {
        --at;
    }
    if (at < 0) {
        return last + QByteArray(1, MinSymbol);
    }
    out[at] = Alphabet[symbolAt(out.at(at)) + 1];
    for (qsizetype i = at + 1; i < out.size(); ++i) {
        out[i] = Alphabet[0];
    }
    while (out.size() > 1 && out.at(out.size() - 1) == Alphabet[0]) {
        out.chop(1);
    }
    return out;
}

QByteArray OrderKeys::between(const QByteArray &lower, const QByteArray &upper)
{
    if (upper.isEmpty()) {
        return atEnd(lower);
    }
    // The caller resolves an intent against a real thread, so the neighbours
    // bracket a position that exists and are ordered. A generator that silently
    // answered an unordered pair would put a block somewhere nobody asked for.
    Q_ASSERT(lower < upper);

    // Walk both bounds together. `out` tracks `upper`'s prefix, so every step
    // stays strictly inside the interval, and the walk ends the moment it can
    // finish rather than always emitting a maximal-width key.
    QByteArray out;
    for (qsizetype i = 0; i <= upper.size(); ++i) {
        const int lowSymbol = i < lower.size() ? symbolAt(lower.at(i)) : 0;
        const int highSymbol = i < upper.size() ? symbolAt(upper.at(i)) : 0;
        const int room = highSymbol - lowSymbol;

        if (room >= 2) {
            // Strictly between at this position. Near the middle of the gap, and
            // never symbol 0 unless the bounds themselves both start with zeros,
            // in which case the key is small on purpose.
            out.append(Alphabet[lowSymbol + 1 + (room - 2) / 2]);
            return out;
        }
        if (room == 1) {
            // Adjacent: no symbol fits strictly between, so one of the two bounds
            // has to be matched and the resolution moves into its tail. Matching
            // `lower` is always the safe branch: the result is then below `upper`
            // by construction and above `lower` because `atEnd` of its tail is
            // above that tail.
            out.append(Alphabet[lowSymbol]);
            out.append(atEnd(lower.mid(i + 1)));
            return out;
        }
        // The bounds agree here. Keep the shared symbol and look deeper; `upper`
        // cannot run out first, because a value above `lower` needs a symbol
        // somewhere that `lower` does not have.
        out.append(Alphabet[highSymbol]);
    }

    Q_UNREACHABLE();
}

} // namespace Wave
