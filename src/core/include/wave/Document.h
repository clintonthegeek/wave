// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Position.h"
#include "wave/Operation.h"
#include "wave/Types.h"

#include <QList>
#include <QObject>
#include <QByteArray>
#include <QString>

#include <optional>
#include <cstdint>

namespace Wave
{

/// A node of a typed block body.
///
/// `body_format: application/wave-blocks+json` is a *node array* (§4.5.3).
/// Registered nodes are closed by the binding protocol and specs; an
/// implementation preserves an unrecognized historical node instead of
/// dropping content or treating it as executable markup.
enum class TypedNodeKind : std::uint8_t {
    Text,        // the only kind Wave 0.1 requires
    LineBreak,
    Emphasis,    // stage 1's inline formatting, §12's largest provisional area
    Link,
    Attachment,  // stage 8, a typed node and never a blob (§4.5.3)
    Checklist,   // stage 8, declarative checklist/v1 data
    Unsupported, // historical node from a format this reader does not know
};

struct TypedNode
{
    TypedNodeKind kind = TypedNodeKind::Text;
    QString text;
    /// Link target, for `Link` only. Kept beside the text rather than inside it
    /// so that no markup is ever smuggled through as a string.
    QString target;
    bool bold = false;
    bool italic = false;
    std::optional<AttachmentReference> attachment;
    std::optional<ChecklistData> checklist;
    /// Original JSON node for an unsupported historical node.
    QString rawJson;

    friend bool operator==(const TypedNode &, const TypedNode &) = default;
};

/// A block body in the engine's representation.
///
/// `format` is the protocol's registered identifier — it does not change when
/// the engine does, which is why it comes from `Types.h` rather than from here.
/// The nodes are the engine's business, and the mapping between the two is the
/// implementation's private problem: `block.replace_body` is retained forever
/// as a whole-document replacement through whatever engine is underneath (§10),
/// so a body must be expressible in the protocol's shape no matter what sits
/// behind this class.
///
/// **No HTML, ever.** Wave's format was deliberately not HTML because structured
/// HTML behaves badly under concurrent transformation, and this goes further: the
/// block model is flat, a block is a peer and not a container, so there is
/// nothing to interleave (§4.5.3). A body that would require embedding markup to
/// express is a body this protocol cannot represent, and that is the correct
/// outcome rather than a gap.
class BlockBody
{
public:
    /// An empty `text/plain` body.
    BlockBody();

    static BlockBody plainText(const QString &text);
    static BlockBody fromNodes(BodyFormat format, QList<TypedNode> nodes);
    static std::optional<BlockBody> fromCanonicalBody(BodyFormat format,
                                                       const QString &body,
                                                       QString *error = nullptr);

    BodyFormat format() const { return m_format; }
    const QList<TypedNode> &nodes() const { return m_nodes; }
    /// Returns the canonical body, or the exact historical input when it
    /// contains an unsupported node. Such a body is readable but not writable.
    QString canonicalBody() const;
    bool hasUnsupportedNodes() const;

    /// The body's text with all formatting flattened. For search, for
    /// notification text, and for the `text/plain` format itself. Not a
    /// round-trip: there is no `fromPlainText` that recovers formatting, because
    /// there is no such thing to recover.
    QString toPlainText() const;

    bool isEmpty() const { return m_nodes.isEmpty(); }
    int nodeCount() const { return int(m_nodes.size()); }

    friend bool operator==(const BlockBody &, const BlockBody &) = default;

private:
    BodyFormat m_format;
    QList<TypedNode> m_nodes;
    QString m_originalCanonicalBody;
};

/// The outcome of a local body write, which is the local half of §4.6's
/// preconditions. It exists so an edit can be refused on the spot rather than
/// optimistically applied and then rolled back; the host's answer still wins
/// (§7.2), because the local check is a rendering convenience and never an
/// authorisation decision (§0 rule 3).
enum class BodyWriteResult : std::uint8_t {
    Written,
    RevisionMismatch, // §4.6: `expected_revision` is no longer current
    BlockMissing,
    BlockDeleted,
    UnsupportedFormat,
};

/// Engine-neutral result for local and accepted shared-text operations (ADR 0013).
enum class DocumentUpdateStatus : std::uint8_t {
    Applied,
    Duplicate,
    Deferred,
    Rejected,
    ResourceLimited,
    Unsupported,
    BlockMissing,
};

struct DocumentUpdateResult
{
    DocumentUpdateStatus status;
    /// Complete Wave `wdlt1:` wrapper, present only when a local update was
    /// applied and must be published or when a caller is relaying accepted bytes.
    QByteArray update;
    QString detail;
    /// An `Unsupported` local text update may fall back to §4.6 whole-body
    /// replacement only when the engine confirms the current body is plain
    /// text. Structured content must never be flattened by that compatibility
    /// path (ADR 0028).
    bool plainTextReplacementAllowed = false;
};

/// A locally generated zero-width identity marker and its durable update.
struct DocumentMarkerUpdateResult
{
    DocumentUpdateStatus status;
    QByteArray update;
    Position position = Position::null();
    QString detail;
};

/// Engine-neutral identity extracted from one opaque operation. The host uses
/// this only to bind the CRDT producer to the authenticated Wave principal and
/// document stream; it is never an authorization credential.
struct DocumentUpdateProducer
{
    QByteArray actorId;
    std::uint64_t counter = 0;
};

QString bodyWriteResultId(BodyWriteResult result);

/// The block-content engine seam.
///
/// One implementation exists today (`WholeDocumentDocument`, whole-body
/// replacement, for stages 1–3) and a CRDT-backed one arrives at stage 4
/// (T-401). ADR 0004 is why this interface is shaped the way it is.
///
/// ## What may appear behind this interface
///
/// A shared text buffer, garbage-collection bookkeeping, a Lamport clock, a
/// durable-format writer, a formatting tree, whatever the chosen engine needs.
/// The engine's own types must not escape: `anchorAt` hands back *our*
/// `Position` and an adapter maps `Crdt::Anchor` onto it inside the
/// implementation. That direction is deliberate (ADR 0004): collabtext writes
/// its bias and never reads it, and silently resolves unresolved anchors to
/// end-of-document. Behind this seam those are bugs in code we own; in front of
/// it they would be silent corruption of a canonical event log.
///
/// ## What must not
///
///   * **An engine type in any signature.** If a caller needs
///     `Crdt::Anchor`, or `Buffer`, or a `collabtext` header, this interface is
///     broken — not the caller.
///   * **Character offsets as anchors.** `anchorAt` takes an offset as *input*,
///     because that is what an editor has, and returns an opaque `Position`.
///     The offset never becomes an identity. `resolveAnchor` takes a `Position`
///     and returns an offset for the editor's benefit (§0 rule 2).
///   * **Ordering, threading, titles, participants or deletion state.** Those are
///     structure, and structure is the projection's job (§4.7: a move is a
///     manifest event, not a document event). `blockIds()` is unordered on
///     purpose.
///   * **Process-global state.** §9.2 requires playback to a sequence number
///     without mutating the live projection, which means a second `Document`
///     must be able to exist alongside the first.
class Document : public QObject
{
    Q_OBJECT

public:
    explicit Document(QObject *parent = nullptr);
    ~Document() override;

    Document(const Document &) = delete;
    Document &operator=(const Document &) = delete;

    /// How an applied `block.insert` reaches the engine.
    ///
    /// The engine is a projection target, never a source of truth: it is told
    /// what the log says and it never invents state the log does not contain
    /// (§0 rule 1). `createBlock` is therefore not "add a block" — the log
    /// already has one.
    virtual void createBlock(const BlockId &block, const BlockBody &body, Revision initialRevision) = 0;

    /// Drops everything. Replay rebuilds by calling `createBlock` again; this
    /// exists so "drop the derived tables and replay" is expressible (§5).
    virtual void clear() = 0;

    /// The blocks this engine knows about. **Unordered.** Ordering is
    /// `ORDER BY sort_key, block_id` over the projection (§1.2), and an engine
    /// that also owned order would be a second source of structural truth.
    virtual QList<BlockId> blockIds() const = 0;

    virtual bool contains(const BlockId &block) const = 0;

    /// Empty optional for a block this engine has not seen. Not a default
    /// `BlockBody`: "no such block" and "an empty block" are different facts and
    /// collapsing them would hide a missing block behind an empty paragraph.
    virtual std::optional<BlockBody> body(const BlockId &block) const = 0;

    /// The engine's local view of a block's revision.
    ///
    /// Before there is a host (stages 1–3) this is the only revision there is,
    /// and `setBody` needs something to check `expectedRevision` against. From
    /// stage 2 the host assigns revisions and this value is a local convenience:
    /// it MUST NOT be read as authorisation, because it is not (§0 rule 3).
    virtual Revision revision(const BlockId &block) const = 0;

    /// Replaces a block's whole body, gated on `expectedRevision` (§4.6).
    ///
    /// Deliberately whole-body even after the CRDT arrives: §10 keeps
    /// `block.replace_body` forever as a compatibility operation, so this method
    /// does not become a delta entry point. Stage-4 edits require an
    /// engine-neutral capability defined by ADR 0013; never bypass this seam.
    virtual BodyWriteResult setBody(const BlockId &block, Revision expectedRevision, const BlockBody &body) = 0;

    /// Applies a local UTF-16 text edit immediately and returns the exact
    /// versioned Wave update that must be published. Identity-bounded
    /// formatting uses the separate typed capability below.
    virtual DocumentUpdateResult createTextUpdate(const BlockId &block,
                                                  qsizetype start,
                                                  qsizetype removeLength,
                                                  const QString &insertText) = 0;

    /// Creates a marker update on an isolated local writer at a UTF-16 editor
    /// offset. It does not mutate this accepted projection.
    virtual DocumentMarkerUpdateResult createMarkerUpdate(const BlockId &block,
                                                           qsizetype offset,
                                                           AnchorAffinity affinity) = 0;

    /// Creates the paired accepted marker removal or restoration operation for
    /// an existing scoped marker identity. `restore=true` uses the engine's
    /// compensating insertion and preserves that identity.
    virtual DocumentMarkerUpdateResult createMarkerCompensationUpdate(const BlockId &block,
                                                                       const Position &position,
                                                                       bool restore) = 0;

    /// Retains a position observed in an accepted structural event. This is
    /// derived projection state, not a new event or an allocation.
    virtual void rememberAnchorPosition(const BlockId &block, const Position &position) = 0;

    /// Applies one accepted Wave update to this projection. The input bytes
    /// are opaque above this seam and must be retained exactly by the caller.
    virtual DocumentUpdateResult applyAcceptedUpdate(const BlockId &block,
                                                     const QByteArray &update) = 0;

    /// Applies or creates an identity-bounded formatting mutation. The
    /// boundary bytes are versioned CTPT/1 tokens; engine types stay behind
    /// this seam.
    virtual DocumentUpdateResult applyFormatMutation(const BlockId &block,
                                                     const FormatMutation &mutation) = 0;
    virtual std::optional<FormatMutation> createFormatMutation(const BlockId &block,
                                                               qsizetype start,
                                                               qsizetype end,
                                                               InlineFormatKind kind,
                                                               const QString &target,
                                                               const QString &spanId) = 0;

    /// Inspects the producer identity carried by a well-formed opaque update.
    /// It does not mutate document state. Unsupported whole-document adapters
    /// return no identity.
    virtual std::optional<DocumentUpdateProducer> producerIdentity(const QByteArray &update) const = 0;

    /// Takes an editor offset in `block` and returns a stable address for it.
    ///
    /// `affinity` is required, not optional: which side of the offset the anchor
    /// sticks to is the difference between a reply staying put and a reply
    /// jumping when someone types at the same spot (see `AnchorAffinity`).
    ///
    /// May return a null `Position` — before stage 4 that is the only thing it
    /// can return, and "null means the whole block" is the spec's own meaning
    /// (§1), not a failure.
    virtual Position anchorAt(const BlockId &block, qsizetype offset, AnchorAffinity affinity) = 0;

    /// Resolves a `Position` to a current editor offset in `block`, locally and
    /// without a server round-trip. A within-block address is an identity in
    /// the block body (ADR 0009). Finding that same identity, wherever the
    /// text around it has moved, is a success. Wave's private-reply
    /// offset-plus-version needed a server transform; the client that shipped
    /// did not implement it, and this method does not grow one.
    ///
    /// A null `Position` resolves to 0 for an existing block: the whole block,
    /// on purpose. A missing block reports `Gone`. A nonempty token this
    /// adapter cannot interpret reports `Stale` and is not drawn as a
    /// whole-block anchor. A token this adapter understands, whose anchor node
    /// is no longer in the block, reports `Detached`: the thread renders on
    /// the block, and the stored token is left alone.
    ///
    /// **Failure MUST be reported, never encoded as an offset.** `Detached` is
    /// not offset 0, `Stale` is not end-of-block, and a neighbour the engine
    /// snapped to is not a resolved identity. collabtext resolves an
    /// unresolvable anchor to end-of-document with no error, which is silent
    /// data corruption for an inline reply (ADR 0004, defect 2). A signature
    /// that can only return an offset makes that corruption unrepresentable,
    /// so the typed result is part of the contract, not a refinement of it.
    virtual AnchorResolution resolveAnchor(const BlockId &block, const Position &position) const = 0;

Q_SIGNALS:
    void bodyChanged(const BlockId &block, const BlockBody &body, Revision revision);

    /// A block left the engine. A tombstone is not a removal: §4.8 retains
    /// content so that anything anchored to the block keeps resolving.
    void blockDropped(const BlockId &block);
};

} // namespace Wave
