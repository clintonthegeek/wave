// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QHash>

#include <compare>
#include <cstdint>
#include <optional>
#include <utility>

/// The vocabulary of docs/specs/0001-wave-0.1-protocol.md, restated in C++.
///
/// These types exist so that the rules the protocol states in prose are rules
/// the compiler enforces. Three of them are worth calling out:
///
///   * `Seq` and `Revision` are distinct types. The spec keeps two counters
///     apart on purpose (§1, §4.6); making them one integer type would put
///     "did I mean the conversation or the block?" into every call site.
///   * `SortKey` cannot be constructed by client code, only adopted. Clients
///     MUST NOT generate, parse or construct sort keys (§1.2).
///   * `BodyFormat` is a closed registry, so an unregistered format cannot be
///     named. `text/plain` is not a default; it is a choice (§4.5.3).
///
/// What may not live here: anything that reads or writes state. This header
/// describes coordinates, not the conversation.
namespace Wave
{

// ---------------------------------------------------------------------------
// Counters
// ---------------------------------------------------------------------------

/// A conversation's monotonic event counter, assigned by the host. Strictly
/// increasing, never reused. Gaps are normal and MUST be tolerated: a gap is
/// what an ACL-filtered event looks like to an actor who cannot see it (§2).
template<typename Tag>
struct Counter
{
    using value_type = std::int64_t;

    std::int64_t value = 0;

    constexpr Counter() = default;
    // Explicit, so an int can never be passed off as a sequence number by
    // accident at a call site.
    constexpr explicit Counter(std::int64_t raw) : value(raw) {}

    friend constexpr auto operator<=>(const Counter &, const Counter &) = default;
};

struct SeqTag {};
struct RevisionTag {};

/// The conversation-level counter. Zero means "before the first event".
using Seq = Counter<SeqTag>;
inline constexpr Seq NoSeq{0};

/// Read-only semantic navigation categories over accepted conversation events.
enum class SemanticEventKind : std::uint8_t { Edit, Contribution, ParticipantChange };

/// The authorized ceiling and optional next matching event. A missing outer
/// optional means the conversation is not readable; an empty `match` means the
/// reader is already at the last matching event.
struct SemanticEventResult
{
    Seq authorizedHead;
    std::optional<Seq> match;
};

/// The per-block counter, incremented by each body replacement. This is the
/// conflict-detection unit and it is deliberately *not* `Seq`: a move changes
/// structure and does not increment it, so an unrelated concurrent body edit
/// must not collide with a move (§4.6, §4.7).
using Revision = Counter<RevisionTag>;
inline constexpr Revision NoRevision{0};

/// What a block's revision is immediately after `block.insert` created it (§4.5).
inline constexpr Revision FirstRevision{1};

// ---------------------------------------------------------------------------
// Addresses
// ---------------------------------------------------------------------------

/// A provider: the canonical lowercase IDNA A-label DNS domain of an actor
/// address. Exactly one host is authoritative for a conversation at every
/// stage (§1, spec 0004). Use `canonicalProviderDomain` for user/config input.
struct Host
{
    QString domain;

    bool isNull() const { return domain.isEmpty(); }
    friend bool operator==(const Host &, const Host &) = default;
};

/// Converts a provider DNS domain to its persisted form: lowercase IDNA
/// A-labels, with no trailing dot or IP literal. Empty means invalid. Kept in
/// Wave::Core so writers can form canonical conversation ids without depending
/// on the store's event validator.
std::optional<QString> canonicalProviderDomain(const QString &domain);

/// An addressable participant, `<username>@<host>` in Wave's address shape.
/// Becomes a JID at stage 7 (ADR 0002), which is why nothing above
/// `FederationAdapter` may assume it is one.
///
/// There is deliberately no parser and no formatter here. Splitting an address
/// into its parts is authorisation-adjacent — it decides who a request is from
/// — and it belongs with the validators that enforce §7.3, not in a header the
/// conversation model includes for its convenience.
struct Actor
{
    QString address;

    bool isNull() const { return address.isEmpty(); }
    friend bool operator==(const Actor &, const Actor &) = default;
};

// ---------------------------------------------------------------------------
// Identifiers (§1.1)
// ---------------------------------------------------------------------------

/// `<32 lowercase hex>@<host>`. The `@host` part names the authoritative host
/// and is fixed at creation; a conversation is never re-hosted.
struct ConversationId
{
    QString value;

    bool isNull() const { return value.isEmpty(); }
    /// The host part of the address, without parsing the local part. Used for
    /// "am I the authority for this conversation?" checks, which is a routing
    /// question rather than an authorisation one.
    QString hostSuffix() const
    {
        const qsizetype at = value.lastIndexOf(QLatin1Char('@'));
        return at < 0 ? QString() : value.mid(at + 1);
    }
    friend bool operator==(const ConversationId &, const ConversationId &) = default;
};

/// UUIDv4, canonical hyphenated form. Globally unique, and it MUST NOT encode
/// creation time, position or authorship: it is public and must leak nothing
/// (§1.1). This is the anchor — a reply attaches to one of these, never to a
/// character offset (§0 rule 2).
struct BlockId
{
    QString value;

    bool isNull() const { return value.isEmpty(); }
    friend bool operator==(const BlockId &, const BlockId &) = default;
};

/// `sha256(canonical(event))` truncated to 128 bits, lowercase hex. A content
/// hash, not a random id (§1.1) — which is what makes a batch retried from a
/// restored backup dedupe correctly (§7.1).
struct EventId
{
    QString value;

    bool isNull() const { return value.isEmpty(); }
    friend bool operator==(const EventId &, const EventId &) = default;
};

/// `root`, or `"t:" + first 16 hex of sha256(anchor_block_id)`.
///
/// Opaque, and it carries no meaning — exactly as in Wave. It is derived rather
/// than assigned so that replicas agree without coordinating, and so a reply
/// thread outlives deletion of its anchor block (§1.1, §4.5.1). Nothing may
/// parse the `t:` prefix: two replies to the same block share a thread, and
/// that is the whole meaning of the value.
struct ThreadId
{
    QString value;

    bool isNull() const { return value.isEmpty(); }
    friend bool operator==(const ThreadId &, const ThreadId &) = default;
};

// ---------------------------------------------------------------------------
// Ordering keys (§1.2)
// ---------------------------------------------------------------------------

/// The host-assigned ordering key for a block. Opaque, lexicographically
/// comparable, and dense: inserting between two neighbours must not require
/// rewriting any existing key.
///
/// Clients may compare two keys for equality or order. Clients MUST NOT
/// generate, parse or construct one, so this type has no public constructor:
/// `adoptAsHostGenerated` is for the host's key generator (which does not exist
/// until stage 2), `adoptFromStorage` is for reading a key back out of the log.
class SortKey
{
public:
    /// Never construct one. Ask the host.
    static SortKey adoptAsHostGenerated(const QByteArray &bytes)
    {
        return SortKey(bytes);
    }

    /// The only path by which a client ever holds a sort key: decoding one that
    /// a host put in the log.
    static SortKey adoptFromStorage(const QByteArray &bytes)
    {
        return SortKey(bytes);
    }

    QByteArray bytes() const { return m_bytes; }
    bool isNull() const { return m_bytes.isEmpty(); }

    /// Ordering a thread is ORDER BY sort_key under binary collation, with
    /// block_id breaking ties so two replicas never disagree (§1.2).
    friend bool operator<(const SortKey &lhs, const SortKey &rhs)
    {
        return lhs.m_bytes < rhs.m_bytes;
    }
    friend bool operator==(const SortKey &lhs, const SortKey &rhs)
    {
        return lhs.m_bytes == rhs.m_bytes;
    }

private:
    explicit SortKey(const QByteArray &bytes) : m_bytes(bytes) { }

    QByteArray m_bytes;
};

// ---------------------------------------------------------------------------
// History verification (§9.1)
// ---------------------------------------------------------------------------

/// 21 bytes of chained history hash. `H(n) = SHA256(H(n-1) || canonical(event))[0..21]`,
/// stored per event as `prev_hash` / `history_hash` and quoted at both ends of
/// every history request. A bare `seq` cursor cannot detect that the two ends
/// disagree about the past; this costs 42 bytes per event and is nearly free
/// now.
class HistoryHash
{
public:
    static constexpr int ByteLength = 21;

    HistoryHash() = default;
    explicit HistoryHash(const QByteArray &bytes) : m_bytes(bytes) { }

    QByteArray bytes() const { return m_bytes; }
    bool isValid() const { return m_bytes.size() == ByteLength; }

    friend bool operator==(const HistoryHash &, const HistoryHash &) = default;

private:
    QByteArray m_bytes;
};

// ---------------------------------------------------------------------------
// Roles (§3.1)
// ---------------------------------------------------------------------------

/// Wave's BOTH/EDIT/READ/DENY levels are not adopted; its own access-control
/// whitepaper called them "still to be defined". These are ours, and `owner` is
/// the grant-issuing role: a conversation must always have one.
enum class Role : std::uint8_t {
    Owner,
    Participant,
    Reader,
};

QString roleId(Role role);

// ---------------------------------------------------------------------------
// Body formats (§4.5.3)
// ---------------------------------------------------------------------------

/// A registered `body_format` identifier. The registry is closed in the
/// constructor's absence: an unregistered format cannot be named, so no code
/// path can invent one and quietly diverge from the spec's two values.
class BodyFormat
{
public:
    /// Plain text. `attrs` carries block-level attributes only.
    static BodyFormat textPlain();
    /// A JSON array of typed inline nodes. Gadgets and attachments (stage 8)
    /// become nodes here, never blobs of markup.
    static BodyFormat waveBlocksJson();

    /// Resolves a registered identifier, or an invalid format if the
    /// identifier is not registered. Unknown fields are rejected, not ignored
    /// (§4.0); a format is a field.
    static BodyFormat fromId(const QString &id);
    static bool isRegisteredId(const QString &id);

    QString id() const { return m_id; }
    bool isValid() const { return !m_id.isEmpty(); }
    bool isPlainText() const { return m_id == QLatin1String("text/plain"); }

    friend bool operator==(const BodyFormat &, const BodyFormat &) = default;

private:
    explicit BodyFormat(QString id) : m_id(std::move(id)) { }

    QString m_id;
};

/// A validated immutable blob reference used by the typed attachment node.
/// The digest is public metadata, never a bearer authorization token.
class AttachmentReference
{
public:
    static constexpr qint64 MaximumBytes = 26'214'400;

    static std::optional<AttachmentReference> create(QString digest,
                                                       QString mediaType,
                                                       qint64 size,
                                                       QString name);
    static std::optional<AttachmentReference> fromBytes(const QString &mediaType,
                                                          const QString &name,
                                                          const QByteArray &bytes);

    const QString &digest() const { return m_digest; }
    const QString &mediaType() const { return m_mediaType; }
    qint64 size() const { return m_size; }
    const QString &name() const { return m_name; }

    friend bool operator==(const AttachmentReference &, const AttachmentReference &) = default;

private:
    AttachmentReference(QString digest, QString mediaType, qint64 size, QString name)
        : m_digest(std::move(digest)), m_mediaType(std::move(mediaType)),
          m_size(size), m_name(std::move(name))
    {
    }

    QString m_digest;
    QString m_mediaType;
    qint64 m_size;
    QString m_name;
};

// ---------------------------------------------------------------------------
// Block attributes (§4.5.3)
// ---------------------------------------------------------------------------

/// Block-level attributes. The four recognised keys are named; anything else is
/// preserved verbatim in `unrecognised` rather than dropped, because §12 names
/// the key set as provisional and additive, and a silently discarded attribute
/// is content loss.
struct BlockAttrs
{
    enum class Kind : std::uint8_t {
        Paragraph, // default
        Heading,
        ListItem,
        Quote,
        Code,
        Attachment, // stage 8
    };

    Kind kind = Kind::Paragraph;
    /// Heading level, or list nesting depth. Unset means "whatever the renderer
    /// does for this kind", which is a different statement from zero.
    std::optional<qsizetype> level;
    QString marker;
    /// BCP 47 tag for this block.
    QString lang;

    QMap<QString, QString> unrecognised;

    friend bool operator==(const BlockAttrs &, const BlockAttrs &) = default;
};

/// A presentation run reconstructed from the typed block body. Text and link
/// data remain separate; consumers never need to parse markup.
struct InlineFormatRun
{
    QString text;
    QString linkTarget;
    bool bold = false;
    bool italic = false;
    friend bool operator==(const InlineFormatRun &, const InlineFormatRun &) = default;
};

/// Declarative checklist state carried by the registered checklist/v1 body node.
struct ChecklistItem
{
    QString id;
    QString text;
    bool checked = false;
    friend bool operator==(const ChecklistItem &, const ChecklistItem &) = default;
};

struct ChecklistData
{
    QString label;
    QList<ChecklistItem> items;
    friend bool operator==(const ChecklistData &, const ChecklistData &) = default;
};

QString blockKindId(BlockAttrs::Kind kind);

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------

/// `qHash` for any `Counter` — `Seq`, `Revision`, and whatever comes next.
///
/// Generic rather than one overload per tag, because a per-tag list is a list to forget: T-203
/// wanted a `QSet<Seq>` to prove no two events share a sequence number, and the only ways to get
/// one were to add `Seq` by hand or to stop asserting the thing. Hashing `value` is the whole of
/// the answer; the tag exists to stop two counters being confused for one another in a
/// *type*, and it does not need to survive into the hash.
///
/// `quint64` because Qt 6 wants a `size_t` and `std::int64_t` is signed — a negative sequence
/// number is nonsense, but hashing the signed value would be a defined-if-silly result rather
/// than a compile error, and this file prefers the error.
///
/// **`::qHash`, not `qHash`.** Unqualified lookup inside `namespace Wave` finds *this* function
/// and stops there — it never falls through to the global overloads Qt provides — so the
/// unqualified call failed to compile with a message about `size_t&` that had nothing to do with
/// anything I had written.
///
/// **`<QHash>`, not `<qhash.h>`.** `tst_seam_independence` allowlists the class headers a seam may
/// include, and `QHash` is on it while the lowercase C header is not — so the include the build
/// actually wanted was refused, which is the guard doing its job rather than being an obstacle to
/// a quiet override.
template<typename Tag>
size_t qHash(const Counter<Tag> &counter, size_t seed) noexcept
{
    return ::qHash(static_cast<quint64>(counter.value), seed);
}

/// `qHash` for the identifier types, so they can be keys.
///
/// Present because `QHash` demands one and its absence is a compile error that says nothing
/// useful — and because the alternative is every caller converting to `QString` first, which
/// loses the type at exactly the point a typo would matter. T-202's socket server keys a
/// delivered-sequence map by `ConversationId`.
///
/// `size_t`, not `uint`: Qt 6 requires the seed-sized overload, and a 32-bit `uint` version
/// alongside it is what makes `QHash` pick the narrow one on some platforms.
inline size_t qHash(const ConversationId &id, size_t seed) noexcept
{
    return qHash(id.value, seed);
}

inline size_t qHash(const Actor &actor, size_t seed) noexcept
{
    return qHash(actor.address, seed);
}

inline size_t qHash(const BlockId &id, size_t seed) noexcept
{
    return qHash(id.value, seed);
}

} // namespace Wave
