// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Position.h"
#include "wave/Refusal.h"
#include "wave/Types.h"

#include <QList>
#include <QString>

#include <variant>

/// The eight operations of docs/specs/0001-wave-0.1-protocol.md §4.
///
/// The set is closed. §4 says so twice — "everything the product needs is
/// either one of these or a composition of them", and "a new operation requires
/// a spec amendment here first". A `std::variant` is the closest C++ gets to a
/// closed type: adding a ninth alternative stops every exhaustive `visit` in
/// the tree from compiling, which is the behaviour a spec amendment deserves.
///
/// **Naming note.** §4.5.2 calls the `position` field of `block.insert` a
/// *position intent*, and §1 calls a position an engine-specific location within
/// a block. Two different things, two names here: `InsertIntent` for the
/// block-id-relative intent the host resolves to a `sort_key`, and `Wave::Position`
/// for the engine's opaque location. The spec should distinguish them too.
namespace Wave
{

enum class OperationType : std::uint8_t {
    CreateConversation,     // §4.1
    RenameConversation,     // §4.2
    AddParticipant,         // §4.3
    RemoveParticipant,      // §4.4
    InsertBlock,            // §4.5
    ReplaceBody,            // §4.6
    MoveBlock,              // §4.7
    SetDeleted,             // §4.8
};

// ---------------------------------------------------------------------------
// Payloads. Field names and field sets follow the spec's JSONC exactly: a
// payload MUST contain only the fields listed (§4.0).
// ---------------------------------------------------------------------------

/// `conversation.create` (§4.1). `anchor` is null until stage 6, when a
/// conversation created with one is a sub-conversation with its own
/// participant set, its own log and its own ACL.
struct CreateConversation
{
    ConversationId conversation;
    Host host;
    QString title;
    std::optional<ConversationAnchor> anchor;
};

/// `conversation.rename` (§4.2). Owner only. Last write wins by seq; renaming
/// is not concurrently editable and does not pretend to be.
struct RenameConversation
{
    QString title;
};

/// `conversation.add_participant` (§4.3). Owner only. Note the asymmetry §3.2
/// insists on: the inverse is `RemoveParticipant`, but removal is never a
/// rollback of a grant *for authorisation purposes*.
struct AddParticipant
{
    Actor participant;
    Role role = Role::Participant;
};

/// `conversation.remove_participant` (§4.4). Revokes future disclosure. It
/// does not recall content already delivered, and this protocol says so rather
/// than claiming otherwise.
struct RemoveParticipant
{
    Actor participant;
};

/// Where in a thread a new or moved block goes, expressed as intent rather than
/// as a coordinate (§4.5.2). The client says "immediately after that block" and
/// the host resolves it to a `sort_key`, which is why a lost race costs the user
/// nothing: the intent is re-resolvable, not a stale coordinate.
class InsertIntent
{
public:
    enum class Kind : std::uint8_t {
        Before, // immediately before the named block
        After,  // immediately after the named block
        End,    // at the end of the thread
    };

    static InsertIntent before(const BlockId &neighbour) { return InsertIntent(Kind::Before, neighbour); }
    static InsertIntent after(const BlockId &neighbour) { return InsertIntent(Kind::After, neighbour); }
    static InsertIntent end() { return InsertIntent(Kind::End, BlockId{}); }

    Kind kind() const { return m_kind; }
    /// The block this intent names, for the two kinds that name one. A named
    /// block must exist in the same thread and must not be deleted, or the
    /// operation is rejected (§4.5.2).
    const BlockId &neighbour() const { return m_neighbour; }
    bool namesNeighbour() const { return m_kind != Kind::End; }

    friend bool operator==(const InsertIntent &, const InsertIntent &) = default;

private:
    InsertIntent(Kind kind, BlockId neighbour)
        : m_kind(kind)
        , m_neighbour(std::move(neighbour))
    {
    }

    Kind m_kind;
    BlockId m_neighbour;
};

/// `block.insert` (§4.5). The workhorse: a contribution, a reply, or (stage 8)
/// an attachment.
///
/// Exactly one of `parentThread` and `anchorBlock` must be set. When
/// `anchorBlock` is set the reply thread for that block is used or created
/// implicitly, and a tombstoned anchor still anchors (§4.5.1) — which is the
/// behaviour that makes inline threading survive deletion.
///
/// Note the wording tension the spec does not resolve: §4.5's preconditions say
/// an `anchor_block_id` "MUST exist and MUST NOT be deleted", while §4.5.1
/// immediately says a deleted block still anchors. The reading this header
/// assumes is that a *new* reply may not anchor to a deleted block, and an
/// *existing* reply thread outlives it — which is the only reading under which
/// §4.5.1's "inline threading survives deletion" means anything. Worth an
/// amendment to §4.5 rather than leaving two sentences to disagree.
///
/// `body` and `bodyFormat` are the *protocol's* view of a body, not the
/// document engine's. That separation is load-bearing: §10 keeps
/// `block.replace_body` forever, applied as a whole-document replacement through
/// whatever engine is underneath, so the payload must not change shape when the
/// engine does. The engine's own representation lives behind `Document`.
struct InsertBlock
{
    BlockId block;
    std::optional<ThreadId> parentThread;
    std::optional<BlockId> anchorBlock;
    std::optional<InsertIntent> positionIntent;
    QString body;
    /// §4.5.3 registers `text/plain` as the plain-text format and `attrs` carries
    /// block-level attributes for it, so it is the correct default for a member
    /// that has to be default-initialisable.
    BodyFormat bodyFormat = BodyFormat::textPlain();
    BlockAttrs attrs;
};

/// `block.replace_body` (§4.6). The stage-2 conflict mechanism, meant to be
/// crude: two people editing one block, one wins, the other is rejected and
/// shown the conflict. It is replaced, not extended, at stage 4.
///
/// The inverse is computed against the log, not carried in the operation —
/// Wave's `deleteCharacters` carried the deleted characters, and halving the
/// payload is worth the difference (§4.6).
struct ReplaceBody
{
    BlockId block;
    Revision expectedRevision;
    QString body;
    /// §4.5.3 registers `text/plain` as the plain-text format and `attrs` carries
    /// block-level attributes for it, so it is the correct default for a member
    /// that has to be default-initialisable.
    BodyFormat bodyFormat = BodyFormat::textPlain();
};

/// `block.move` (§4.7). Re-parents and/or re-orders. Structure, not content:
/// `revision` is deliberately not incremented, so an unrelated concurrent body
/// edit cannot collide with a move. Cycles are refused (§7.3), not rejected —
/// they are a malformed request, not a conflict.
struct MoveBlock
{
    BlockId block;
    std::optional<ThreadId> parentThread;
    std::optional<BlockId> anchorBlock;
    std::optional<InsertIntent> positionIntent;
};

/// `block.set_deleted` (§4.8). A boolean setter rather than a `delete`, because
/// its inverse is itself with the flag negated and it leaves content retained
/// rather than erased — which is what lets anything anchored to the block keep
/// resolving. Deleting a block does not delete its replies; they stay anchored
/// to the tombstone.
struct SetDeleted
{
    BlockId block;
    bool deleted = true;
};

// ---------------------------------------------------------------------------
// One operation is one of the eight, and nothing else
// ---------------------------------------------------------------------------

/// One operation. `std::monostate` is absent on purpose: an `Operation` must
/// name one of the eight, because an operation that names none of them is the
/// thing §4.0 forbids ("unknown fields MUST be rejected, not ignored").
using OperationPayload = std::variant<
    CreateConversation,
    RenameConversation,
    AddParticipant,
    RemoveParticipant,
    InsertBlock,
    ReplaceBody,
    MoveBlock,
    SetDeleted>;

using Operation = OperationPayload;

OperationType operationType(const Operation &operation);

/// Whether an inverse exists. True for seven of the eight; false for
/// `conversation.create`, which is terminal by design — you cannot un-create a
/// shared object other people may already have seen, so an optimistic
/// application of it is discarded rather than reversed (§4.1, §11).
///
/// This is a property of the *operation*, checked by reconciliation before it
/// looks for an inverse. Putting it here means the answer cannot drift from the
/// operation set.
bool isInvertible(OperationType type);

// ---------------------------------------------------------------------------
// Batches (§7.1)
// ---------------------------------------------------------------------------
/// A batch of operations submitted atomically: all applied, or none.
///
/// `batchId` is a deterministic content hash of the batch's contents, not a
/// random id. XEP-0198 §4 concedes "there is no way to prevent" duplicate
/// resend, and a random id only dedupes retries inside one process's lifetime;
/// a content hash also dedupes a batch retried from a restored backup or after
/// a crash. The host MUST treat a repeated `batchId` as success and return the
/// original result.
struct OperationBatch
{
    ConversationId conversation;
    QString batchId;
    QList<Operation> operations;

    /// Builds a batch and computes its content hash.
    ///
    /// Builds a batch and assigns it a `batchId`.
    ///
    /// **The id identifies a *submission*, not the content.** That distinction is
    /// load-bearing and was got wrong first: a pure content hash makes two genuinely
    /// different submissions indistinguishable, because the same operations can
    /// legitimately be sent twice with different intent. Re-adding a participant
    /// that was just removed serialises to exactly the same bytes as adding them
    /// the first time, so the host saw the second as a *retry* of the first and
    /// silently applied nothing. The rollback looked like it worked and nothing had
    /// happened.
    ///
    /// So the id mixes a per-process submission counter with the content hash: two
    /// `create` calls always differ, and a retry of *one* batch object reuses its
    /// id, which is the property §7.1 actually needs.
    ///
    /// The canonical rendering behind `batchId` is provisional: T-002 owns the
    /// frozen form, and nothing has ever persisted a batch id, so changing it
    /// today costs nothing. The day something does persist one it is a wire
    /// change, and that is the right time to stop.
    static OperationBatch create(const ConversationId &conversation, const QList<Operation> &operations);

    bool isEmpty() const { return operations.isEmpty(); }
};

} // namespace Wave
