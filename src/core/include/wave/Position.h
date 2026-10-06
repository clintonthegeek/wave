// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QByteArray>
#include <variant>
#include <QString>

/// `Position` and `Anchor`: the two types that make "anchors are content
/// addresses, never character offsets" (§0 rule 2) a property of the code.
///
/// `Position` is *ours*, deliberately. It is not collabtext's `Crdt::Anchor`
/// and it is not a bare integer offset. ADR 0004 requires this adapter
/// direction specifically: an engine that ignores affinity, or that silently
/// resolves an unresolved anchor to end-of-document, then becomes a bug inside
/// an adapter we own rather than corruption in our canonical event log.
namespace Wave
{

/// A location *within* a block. Always optional and always opaque: a null
/// Position means "the whole block" (§1), which is what every anchor in Wave
/// 0.1 is, because `position` stays null until stage 4 (§12).
///
/// **What may not appear behind this type.** An implementation owns the
/// encoding, and the encoding is written into the canonical event log (§10:
/// anchors gain an optional position and remain valid without one). So:
///
///   * The bytes after the version prefix are the engine's business. Nothing
///     above `Document` may parse them, order them, or compare two of them for
///     anything but equality.
///   * The version prefix is *our* compatibility contract, and it is part of
///     the protocol, not of any engine. ADR 0004's integration rule 3 applies:
///     anything we persist must be our own encoding, versioned by us.
///   * No constructor from an engine type. `fromToken` is the only way in, and
///     it preserves unknown bytes for history verification. Adapters must
///     report unsupported tokens as Stale, never reinterpret them.
class Position
{
public:
    /// The version prefix of a serialised Position. Bump the digit and the
    /// adapter writes a new encoding. Unknown tokens remain non-null and intact;
    /// an adapter that cannot resolve them must return Stale, never whole-block.
    static QByteArray versionPrefix();

    /// "The whole block." The overwhelmingly common case before stage 4.
    static Position null() { return Position(); }

    /// Preserves a persisted token, including unknown encodings. Only absent or
    /// empty means whole-block. Unknown nonempty tokens must resolve as Stale.
    static Position fromToken(const QByteArray &token);

    bool isNull() const { return m_token.isEmpty(); }

    /// The canonical serialisation, or an empty QByteArray for the null
    /// Position. Opaque to callers.
    QByteArray token() const;

    /// The engine-defined payload, without the version prefix. Exposed for
    /// `Document` implementations and their tests; still opaque to callers.
    const QByteArray &body() const { return m_body; }

    friend bool operator==(const Position &, const Position &) = default;

private:
    // Private so that "no position" is only ever spelled `Position::null()`, and
    // so there is no default-constructed Position to accidentally anchor to.
    Position() = default;
    QByteArray m_body; // decoded payload for the current wrapper version only
    QByteArray m_token; // preserved serialization, including unknown versions
};

/// Which side of the offset an anchor sticks to when the text around it moves.
///
/// Explicit in the type, and a required argument of `anchorAt`, because
/// collabtext writes its bias field and never reads it — left- and
/// right-affinity anchors therefore behave identically under insertion, with
/// no test coverage for the right case (ADR 0004, defect 1). Making affinity a
/// non-optional parameter means the day an engine ignores it, the adapter has
/// somewhere to say so.
enum class AnchorAffinity : std::uint8_t {
    /// Stick to the character before the offset, so an insert at the offset
    /// pushes the anchor right.
    Left,
    /// Stick to the character after the offset, so an insert at the offset
    /// leaves the anchor where it is.
    Right,
};

/// A stable content address a reply attaches to: a block id plus an optional
/// position within that block (§1). This — not an integer character offset —
/// is what makes inserting text elsewhere in the conversation fail to detach a
/// reply.
struct Anchor
{
    BlockId block;
    /// Defaults to `Position::null()`, which §1 defines as "the whole block". A
    /// member has to be default-initialisable for `Anchor` to be an aggregate at
    /// all, and defaulting to the spec's own null case is the only value that is
    /// correct here.
    Position position = Position::null();

    friend bool operator==(const Anchor &, const Anchor &) = default;
};

/// The `anchor` field of a sub-conversation (§4.1.1, stage 6). Carries a
/// conversation id because a sub-conversation is its own object anchored into a
/// parent.
///
/// Security, and it is why this type holds nothing else: the parent MUST NOT be
/// readable through the anchor, and a sub-conversation's existence is disclosed
/// only to its own participants.
struct ConversationAnchor
{
    ConversationId conversation;
    Anchor anchor;

    friend bool operator==(const ConversationAnchor &, const ConversationAnchor &) = default;
};

/// A QDebug-friendly rendering that does not invite anyone to parse the body.
QString describe(const Position &position);

/// Outcome of resolving a `Position` against a current document state.
///
/// The point of this type is that a located anchor and a wrong one are not
/// the same value. An unresolved anchor that quietly becomes offset 0, or
/// quietly becomes end-of-block, is silent data corruption for an inline
/// reply — see ADR 0004 defect 2. ADR 0009 splits the failures: an unreadable
/// token, a block that is here while its anchor node is not, and a block that
/// is absent are three answers. Every implementation of
/// `Document::resolveAnchor` must be able to say which, and callers must be
/// able to act on the difference.
struct ResolvedOffset
{
    qsizetype offset = 0;

    friend bool operator==(const ResolvedOffset &, const ResolvedOffset &) = default;
};

/// Failure of `resolveAnchor`. A success is a `ResolvedOffset`, not one of these.
///
/// `Resolved` names that success class so a caller can talk about it. An
/// adapter MUST report a located anchor as `ResolvedOffset`, never as
/// `AnchorStatus::Resolved`, so a success always carries its offset.
enum class AnchorStatus : std::uint8_t {
    Resolved, ///< The success class. Returned as `ResolvedOffset`, not as this enumerator.
    Stale,    ///< This adapter cannot interpret the token. The bytes stay. This is not a whole-block anchor.
    Detached, ///< The block is present, the token is understood, and the anchor node is gone (ADR 0009). Render on the block. Keep the thread and the token.
    Gone,     ///< The block itself is not in this document. A tombstone that still holds its body is not this.
};

using AnchorResolution = std::variant<ResolvedOffset, AnchorStatus>;

/// Renders a resolution for diagnostics, distinguishing a located offset from
/// each failure. The text is for humans and tests. Nothing parses it back.
QString describe(const AnchorResolution &resolution);

} // namespace Wave
