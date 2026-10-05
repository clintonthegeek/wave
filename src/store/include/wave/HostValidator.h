// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationProjection.h"
#include "wave/Operation.h"
#include "wave/Refusal.h"

#include <QByteArray>
#include <QList>
#include <QString>

namespace Wave
{

/// §4's preconditions and §7.3's three outcomes, decided before anything is
/// written.
///
/// The load-bearing thing about this file is the boundary between `Rejected` and
/// `Refusal`, because §7.3 says the difference is security-relevant and §4.0 spells
/// out which word means what:
///
///   * **Rejected** — the actor was entitled and the operation was wrong. It may
///     carry a `detail`, because a rejection implies the actor already had the
///     content. Stale `expected_revision`, a `block_id` that already exists, a
///     malformed identifier, an unknown payload field, a position intent naming a
///     block that is not there.
///   * **Refusal** — the actor was not permitted, or the request was one this
///     protocol answers with a constant and nothing else. Not a participant, not
///     an owner when ownership is required, a reader trying to write, a
///     `block.move` that would make a thread its own ancestor, removing the last
///     owner. **No detail, no reason, no target.** `Refusal` cannot be constructed
///     with any of them, so getting this wrong does not merely risk leaking a
///     conversation's existence, it fails to compile in the way that leaks one.
///
/// ## Validate independently, commit all-or-nothing (§7.1)
///
/// Two questions, and the spec answers both:
///
///   * Each operation is validated against the projection as its predecessors in
///     *this batch* leave it, and a failure does not stop the ones after it from
///     being validated. A batch of one rename plus two inserts is the case §7.1
///     names, and validating each against the pre-batch state would reject the
///     second insert every time — which is the "batches of one forever" outcome
///     the section is arguing against.
///   * If any operation fails, none is committed. `HostValidator` never writes
///     anything, so that half is enforced by `EventStore::appendBatch` being one
///     transaction; `commits()` is the predicate that says which case this was, and
///     it is a function of the outcomes so a caller cannot get it wrong by
///     accident.
///
/// The three spec sentences that disagree about which word a condition uses are
/// resolved here rather than left to a caller, and each resolution is called out at
/// the code that makes it.
class HostValidator
{
public:
    /// Validates every operation in `batch` and returns one outcome each, in
    /// submission order (§7.2 step 4).
    ///
    /// `actor` is the authenticated principal, taken from the transport and never
    /// from the payload: §0 rule 3 makes authorisation the server's job, and a
    /// payload naming its own author is exactly the thing it must not be.
    ///
    /// `state` is the projection as it stands *now* — before the batch. Each
    /// operation that validates is folded into a working copy for the ones after it,
    /// and the working copy is thrown away whether or not the whole batch commits.
    /// A non-empty `state.conversation` is the caller's statement that the
    /// conversation exists, which is what `conversation.create`'s "MUST NOT already
    /// exist" precondition reads.
    QList<OperationOutcome> validateBatch(const OperationBatch &batch,
                                          const Actor &actor,
                                          const ProjectionState &state) const;

    /// The §7.1 commit rule. True when every operation validated, and the only
    /// case in which the batch may be written.
    static bool commits(const QList<OperationOutcome> &outcomes);

    /// Validates one operation for one actor.
    static OperationOutcome validate(const Operation &operation,
                                     const Actor &actor,
                                     const ProjectionState &state);

    /// Validates an operation that arrived as bytes rather than as a typed value.
    ///
    /// §4.0: "Unknown fields MUST be rejected, not ignored — silently ignoring a
    /// field is how two implementations diverge." A typed `Operation` cannot carry
    /// an unknown field, so this entry point exists to make the rejection reachable
    /// at all: it is what a transport's wire decoder hands the host, and the host
    /// checks it rather than trusting the decoder.
    static OperationOutcome validateEncoded(const Actor &actor,
                                            const QString &typeId,
                                            const QByteArray &canonicalPayload,
                                            const ProjectionState &state);

    /// §4.5 and §4.5.2: the checks that are about *where* a block goes, split out
    /// because `block.insert` and `block.move` share them and because §4.5.1's
    /// asymmetry lives here.
    ///
    /// Returns the outcome for the first failed check, or an `Applied` carrying
    /// `NoSeq` when every check passed. The seq is not known here; the caller's is.
    ///
    /// * `existingThread` is set when the target thread was named by
    ///   `parent_thread_id` and must already exist; a reply thread derived from an
    ///   anchor is created implicitly instead (§4.5.1).
    /// * `neighbourIsDeleted` reports whether a position intent named a block that
    ///   is a tombstone, which §4.5.2 rejects for a *placement*: you cannot say
    ///   "immediately after that paragraph" about a paragraph someone deleted.
    static OperationOutcome checkPlacement(const std::optional<ThreadId> &parentThread,
                                           const std::optional<BlockId> &anchorBlock,
                                           const std::optional<InsertIntent> &intent,
                                           const ProjectionState &state,
                                           ThreadId *resolvedThread);

    /// §3.1's role table, as one predicate. Reads only the projection: the ACL is
    /// part of the conversation model, not a property of a connection.
    static bool mayWriteBlocks(const ProjectionState &state, const Actor &actor);
    static bool mayAdminister(const ProjectionState &state, const Actor &actor);

private:
    static OperationOutcome validateInsert(const InsertBlock &payload,
                                           const Actor &actor,
                                           const ProjectionState &state);
    static OperationOutcome validateMove(const MoveBlock &payload,
                                         const Actor &actor,
                                         const ProjectionState &state);
    static OperationOutcome validateReplaceBody(const ReplaceBody &payload,
                                                const Actor &actor,
                                                const ProjectionState &state);
    static OperationOutcome validateSetDeleted(const SetDeleted &payload,
                                               const Actor &actor,
                                               const ProjectionState &state);
    static OperationOutcome validateRename(const RenameConversation &payload,
                                            const Actor &actor,
                                            const ProjectionState &state);
    static OperationOutcome validateAddParticipant(const AddParticipant &payload,
                                                   const Actor &actor,
                                                   const ProjectionState &state);
    static OperationOutcome validateRemoveParticipant(const RemoveParticipant &payload,
                                                      const Actor &actor,
                                                      const ProjectionState &state);
    static OperationOutcome validateCreate(const CreateConversation &payload,
                                           const Actor &actor,
                                           const ProjectionState &state);
};

} // namespace Wave
