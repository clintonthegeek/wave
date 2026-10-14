// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/ConversationWriter.h"

#include <QRandomGenerator>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace Wave
{

namespace
{

/// §4.5.1 and §1.1 both call the root thread `root` and both mean it literally. It is
/// not derived from anything, so it cannot be computed — and §1.1 is explicit that a
/// thread id carries no meaning beyond identity, so nothing may inspect the `t:` prefix
/// of a derived one.
ThreadId rootThread()
{
    return ThreadId{QStringLiteral("root")};
}

QString randomConversationLocalPart()
{
    QByteArray bytes(16, '\0');
    QRandomGenerator *generator = QRandomGenerator::system();
    for (qsizetype offset = 0; offset < bytes.size(); offset += 4) {
        const quint32 word = generator->generate();
        for (qsizetype byte = 0; byte < 4; ++byte) {
            bytes[offset + byte] = static_cast<char>((word >> (24 - byte * 8)) & 0xff);
        }
    }
    return QString::fromLatin1(bytes.toHex());
}

} // namespace

ConversationWriter::ConversationWriter(WaveTransport *transport, QObject *parent)
    : QObject(parent)
    , m_transport(transport)
{
    // One permanent connection, not a lambda per submission.
    //
    // At stage 1 every answer arrives before `submit` returns, so a per-call lambda
    // would work and the shape would be invisible. At stage 2 it would be a bug: the
    // lambda would die with the stack frame and every outcome would be silently
    // dropped, with the optimistic block stuck on screen forever. Connecting once and
    // matching by `batch_id` is the only shape that survives that change, and it costs
    // nothing now.
    if (m_transport) {
        connect(m_transport, &WaveTransport::batchResolved, this, &ConversationWriter::onBatchResolved);
        connect(m_transport, &WaveTransport::batchDurablyQueued, this,
                [this](const ConversationId &conversation, const QString &batchId) {
                    if (m_pending.contains(batchId))
                        Q_EMIT batchDurablyQueued(conversation, batchId);
                });
        connect(m_transport, &WaveTransport::recoveryReplacementStored, this,
                [this](const OperationBatch &replacement) {
                    if (m_pending.contains(replacement.batchId))
                        Q_EMIT recoveryBatchStored(replacement);
                });
        connect(m_transport, &WaveTransport::draftPreviewed, this, &ConversationWriter::draftPreviewed);
        connect(m_transport, &WaveTransport::draftWithdrawn, this, &ConversationWriter::draftWithdrawn);
        connect(m_transport, &WaveTransport::connectionStateChanged, this,
                [this](ConnectionState state) {
                    if (state != ConnectionState::Online)
                        Q_EMIT draftConnectionLost();
                });
    }
}

ConversationWriter::~ConversationWriter() = default;

void ConversationWriter::publishDraft(const DraftPreview &draft)
{
    if (m_transport)
        m_transport->publishDraft(draft);
}

void ConversationWriter::withdrawDraft(const ConversationId &conversation, const BlockId &block)
{
    if (m_transport)
        m_transport->withdrawDraft(conversation, block);
}

void ConversationWriter::setActor(const Actor &actor)
{
    m_actor = actor;
}

QString ConversationWriter::newSubmissionId()
{
    // §7.1 and ADR 0006: the submission id is a UUIDv4, fresh per action, and reused
    // only by a retry of *that* action. Fresh here on every call, never derived from a
    // clock or a counter, so two submissions in the same millisecond cannot collide —
    // which is the defect T-008 found in per-process counters.
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

BlockId ConversationWriter::newBlockId()
{
    return BlockId{QUuid::createUuid().toString(QUuid::WithoutBraces)};
}

/// Turns one submitted operation's outcomes into an answer plus a message.
///
/// §7.2 step 4: one outcome per submitted operation, in submission order. The first
/// non-`Applied` outcome decides, because a batch that is not wholly applied commits
/// nothing (§7.1) and a caller that read the first success would be wrong.
///
/// The default branch exists so adding a fifth alternative to `OperationOutcome` fails
/// to compile here rather than being silently treated as success.
static ConversationWriter::Submission judge(const QList<OperationOutcome> &outcomes,
                                           QString &message,
                                           bool &wasStaleRevision)
{
    wasStaleRevision = false;

    bool sawApplied = false;
    for (const OperationOutcome &outcome : outcomes) {
        if (std::holds_alternative<Applied>(outcome)) {
            sawApplied = true;
            continue;
        }

        if (std::holds_alternative<Rejected>(outcome)) {
            const Rejected &rejected = std::get<Rejected>(outcome);
            wasStaleRevision = rejected.reason == Rejected::Reason::StaleRevision;
            // The reason *code* is reported, not a prose sentence. §7.3 requires a
            // refusal to be byte-identical regardless of reason, so there is
            // deliberately nothing to render in prose for a refusal; and a client-side
            // sentence about a rejection risks becoming the thing an unauthorised caller
            // reads. `StaleRevision` is the one the pane phrases itself, from
            // `lastWasAStaleRevision()`, because a conflict is not a refusal.
            message = QStringLiteral("the host rejected this operation (code %1)")
                          .arg(static_cast<int>(rejected.reason));
            return ConversationWriter::Submission::Refused;
        }

        if (std::holds_alternative<Refusal>(outcome)) {
            // §7.3: a refusal cannot carry a reason. `Refusal` has no constructor and
            // exactly one instance precisely so nothing can put detail here, and this
            // respects that — the message says only that it was refused.
            message = QStringLiteral("the host refused this operation");
            return ConversationWriter::Submission::Refused;
        }

        if (std::holds_alternative<Failed>(outcome)) {
            // T-204. §7.3's "the host erred" is a different answer from "you may not", and it is
            // the *common* answer from stage 2 on: every batch submitted while the socket is down
            // arrives here, and so does every batch whose answer was lost with the connection.
            //
            // This used to fall through to the assertion below and abort the process — a
            // reachable path, not a defensive one. `tst_optimistic` found it in its first run,
            // because `judge` enumerates three of the four alternatives the protocol defines.
            //
            // The reason *is* reported: `Failed` is the one outcome that carries a free-form
            // string precisely because it discloses nothing about the conversation.
            message = QStringLiteral("the host reported an error: %1").arg(std::get<Failed>(outcome).reason);
            return ConversationWriter::Submission::Failed;
        }

        Q_ASSERT_X(false, "ConversationWriter", "unhandled OperationOutcome alternative");
        message = QStringLiteral("the host returned an outcome this build does not understand");
        return ConversationWriter::Submission::Refused;
    }

    if (sawApplied) {
        message.clear();
        return ConversationWriter::Submission::Applied;
    }

    // §7.2 step 4 promises exactly one outcome per submitted operation. Zero outcomes
    // is a transport that broke its contract, and it is reported as a failure rather
    // than treated as success — but distinctly, because at stage 2 this is also what an
    // unanswered submission looks like from the wrong side.
    message = QStringLiteral("the host answered nothing for this operation, which the transport contract forbids");
    return ConversationWriter::Submission::Refused;
}

ConversationWriter::Submission ConversationWriter::submitOne(const ConversationId &conversation,
                                                            const Operation &operation,
                                                            const QString &recoverySourceBatchId,
                                                            bool optimisticContribution,
                                                            bool optimisticReply)
{
    const auto *edit = std::get_if<ReplaceBody>(&operation);
    const auto *delta = std::get_if<ApplyDelta>(&operation);
    const std::optional<BlockId> bodyEditBlock = edit
        ? std::optional<BlockId>(edit->block)
        : delta ? std::optional<BlockId>(delta->block) : std::nullopt;
    return submitOperations(conversation, {operation}, recoverySourceBatchId,
                            bodyEditBlock, optimisticContribution, optimisticReply);
}

ConversationWriter::Submission ConversationWriter::submitOperations(
    const ConversationId &conversation, const QList<Operation> &operations,
    const QString &recoverySourceBatchId, std::optional<BlockId> bodyEditBlock,
    bool optimisticContribution, bool optimisticReply)
{
    m_lastSubmittedBatchId.clear();
    m_lastWasStaleRevision = false;

    if (!m_transport) {
        m_error = QStringLiteral("no transport is attached, so nothing can be written");
        m_lastSubmission = ConversationWriter::Submission::Refused;
        return m_lastSubmission;
    }
    if (m_actor.isNull()) {
        // §4.1: "The actor MUST be authenticated." Authentication is a transport fact
        // and a null actor is the one case visible here — §0 rule 3 makes the transport
        // responsible for establishing it, so a writer with no actor is a
        // misconfiguration rather than something to paper over.
        m_error = QStringLiteral("no local actor is set, so the host has nothing to attribute this to");
        m_lastSubmission = ConversationWriter::Submission::Refused;
        return m_lastSubmission;
    }

    OperationBatch batch = OperationBatch::create(conversation, operations);
    m_lastSubmittedBatchId = batch.batchId;

    // Recorded *before* submitting, because the answer may arrive during `submit` and
    // the dispatcher matches on this entry. Recording after would lose the immediate
    // answer.
    m_pending.insert(batch.batchId,
                     Awaiting{conversation, batch.batchId, bodyEditBlock});

    if (optimisticContribution)
        Q_EMIT optimisticBatchStarted(conversation, batch.batchId, optimisticReply);

    if (bodyEditBlock)
        Q_EMIT bodyEditBatchSubmitted(conversation, *bodyEditBlock, batch.batchId);

    ++m_inFlight;
    if (recoverySourceBatchId.isEmpty()) {
        m_transport->submit(batch);
    } else if (const auto failure = m_transport->replaceRecovery(recoverySourceBatchId, batch)) {
        m_pending.remove(batch.batchId);
        --m_inFlight;
        m_error = failure->reason;
        m_lastSubmission = ConversationWriter::Submission::Failed;
        return m_lastSubmission;
    }
    --m_inFlight;

    // Still here means no answer arrived, which at stage 1 is a broken transport and at
    // stage 2 is the normal case. The pending entry is left in place either way; only
    // `onBatchResolved` removes it.
    const auto it = m_pending.constFind(batch.batchId);
    if (it != m_pending.constEnd()) {
        m_lastSubmission = ConversationWriter::Submission::InFlight;
        m_error.clear();
        return m_lastSubmission;
    }

    // The dispatcher ran and removed the entry. Report what it decided.
    m_lastSubmission = m_lastAnswer;
    return m_lastSubmission;
}

void ConversationWriter::onBatchResolved(const ConversationId &conversation,
                                         const QString &batchId,
                                         const QList<OperationOutcome> &outcomes)
{
    const auto it = m_pending.find(batchId);
    if (it == m_pending.end())
        return; // Not ours. A different writer, or a retry we already answered.

    const std::optional<BlockId> editBlock = it->bodyEditBlock;
    const auto privateChild = m_pendingSubConversations.find(conversation.value);
    const std::optional<PendingSubConversation> childContext =
        privateChild == m_pendingSubConversations.end()
            ? std::nullopt : std::optional<PendingSubConversation>(privateChild.value());
    if (childContext)
        m_pendingSubConversations.erase(privateChild);
    const ConversationWriter::Submission verdict = judge(outcomes, m_error, m_lastWasStaleRevision);
    m_pending.erase(it);
    m_lastAnswer = verdict;
    const QString reason = verdict == Submission::Applied ? QString() : m_error;
    Q_EMIT batchSettled(conversation, batchId, verdict, reason);
    if (childContext)
        Q_EMIT subConversationSettled(childContext->parent, conversation,
                                      childContext->anchor, verdict, reason);
    if (editBlock)
        Q_EMIT bodyEditResolved(conversation, *editBlock, verdict, m_lastWasStaleRevision);

    if (verdict == Submission::Applied) {
        m_error.clear();
        Q_EMIT submitted(conversation);
        return;
    }

    // A late answer for something the caller was already told did not land would be confusing,
    // so this is only emitted for a submission the caller is still holding open. `Failed` counts
    // as told: an offline submit is answered synchronously and the caller withdraws on it.
    if (m_lastSubmission != Submission::Refused && m_lastSubmission != Submission::Failed)
        Q_EMIT submissionFailed(conversation, m_error);
}

std::optional<BlockId> ConversationWriter::appendToRoot(const ConversationId &conversation,
                                                        const QString &body)
{
    const BlockId block = newBlockId();

    InsertBlock insert;
    insert.block = block;
    // §4.5: exactly one of parent/anchor. `root` is named, not derived, and it is not
    // an anchor — an anchor would put this in a *reply* thread.
    insert.parentThread = rootThread();
    insert.anchorBlock = std::nullopt;
    // No `positionIntent`. §4.5.2's intent is "immediately after that named block", and
    // "at the end" has no named neighbour. Sending an intent naming the current last
    // block would be a claim about the conversation's tail that can go stale between the
    // read and the write, and `NamedBlockMissing` would reject it for no good reason.
    // §4.5.2's rule that an empty thread's first block gets `first()` is the store's.
    insert.positionIntent = std::nullopt;
    insert.body = body;
    // §4.5.3: `text/plain` is a *choice*, not a default, and there is no formatting at
    // stage 1. `text/plain` is the only format whose semantics are honest about what
    // this code does.
    insert.bodyFormat = BodyFormat::textPlain();

    // `InFlight` is a success from here: the block exists as far as the caller is
    // concerned and the host will say later. Only `Refused` loses the id, because the id
    // will name nothing in any log.
    if (submitOne(conversation, insert, {}, true, false) == Submission::Refused)
        return std::nullopt;

    return block;
}

std::optional<BlockId> ConversationWriter::appendTypedToRoot(const ConversationId &conversation,
                                                             const QString &body,
                                                             BodyFormat format)
{
    if (format != BodyFormat::waveBlocksJson()) {
        m_error = QStringLiteral("structured contributions require application/wave-blocks+json");
        m_lastSubmission = Submission::Refused;
        m_lastWasStaleRevision = false;
        return std::nullopt;
    }
    QString parseError;
    const auto parsed = BlockBody::fromCanonicalBody(format, body, &parseError);
    if (!parsed || parsed->hasUnsupportedNodes()) {
        m_error = parseError.isEmpty()
            ? QStringLiteral("structured contribution is invalid") : parseError;
        m_lastSubmission = Submission::Refused;
        m_lastWasStaleRevision = false;
        return std::nullopt;
    }

    const BlockId block = newBlockId();
    InsertBlock insert;
    insert.block = block;
    insert.parentThread = rootThread();
    insert.anchorBlock = std::nullopt;
    insert.positionIntent = std::nullopt;
    insert.body = body;
    insert.bodyFormat = format;
    if (submitOne(conversation, insert, {}, true, false) == Submission::Refused)
        return std::nullopt;
    return block;
}

std::optional<ConversationId> ConversationWriter::createConversation(const Host &host,
                                                                    const QString &title)
{
    const std::optional<QString> canonicalDomain = canonicalProviderDomain(host.domain);
    if (!canonicalDomain) {
        // §4.1 names an accepting host. A null one cannot be well-formed, and
        // submitting an invalid provider domain would spend a batch id on a
        // rejection the client can see. T-701 canonicalizes valid input before
        // persisting either the host or the id.
        m_error = QStringLiteral("provider domain is invalid, so a conversation id cannot be formed");
        m_lastSubmission = Submission::Refused;
        m_lastWasStaleRevision = false;
        return std::nullopt;
    }

    // Spec 0004: all 16 bytes come from Qt's system CSPRNG; hex is lowercase.
    const QString local = randomConversationLocalPart();
    const Host canonicalHost{*canonicalDomain};
    const ConversationId id{local + QLatin1Char('@') + canonicalHost.domain};

    CreateConversation payload;
    payload.conversation = id;
    payload.host = canonicalHost;
    payload.title = title;
    payload.anchor = std::nullopt;

    if (submitOne(id, payload) == Submission::Refused)
        return std::nullopt;

    return id;
}

std::optional<ConversationId> ConversationWriter::createSubConversation(
    const Host &home, const ConversationId &parent, const BlockId &anchor,
    const QString &title, const QList<Actor> &invitees)
{
    const std::optional<QString> canonicalDomain = canonicalProviderDomain(home.domain);
    if (!canonicalDomain || parent.isNull() || anchor.isNull()
        || parent.hostSuffix() != *canonicalDomain) {
        m_error = QStringLiteral("private reply must use a live parent anchor at its canonical home");
        m_lastSubmission = Submission::Refused;
        m_lastWasStaleRevision = false;
        return std::nullopt;
    }
    if (m_actor.isNull()) {
        m_error = QStringLiteral("no local actor is set, so the host has nothing to attribute this to");
        m_lastSubmission = Submission::Refused;
        m_lastWasStaleRevision = false;
        return std::nullopt;
    }

    QSet<QString> seen;
    QList<Operation> operations;
    const Host canonicalHome{*canonicalDomain};
    const ConversationId child{randomConversationLocalPart() + QLatin1Char('@') + *canonicalDomain};
    CreateConversation create;
    create.conversation = child;
    create.host = canonicalHome;
    create.title = title;
    create.anchor = ConversationAnchor{parent, Anchor{anchor, Position::null()}};
    operations.append(Operation{create});
    for (const Actor &invitee : invitees) {
        if (invitee.isNull() || invitee == m_actor || seen.contains(invitee.address)) {
            m_error = QStringLiteral("private reply invitees must be unique actors other than the creator");
            m_lastSubmission = Submission::Refused;
            m_lastWasStaleRevision = false;
            return std::nullopt;
        }
        seen.insert(invitee.address);
        operations.append(Operation{AddParticipant{invitee, Role::Participant}});
    }

    m_pendingSubConversations.insert(child.value, PendingSubConversation{parent, anchor});
    if (submitOperations(child, operations, {}, std::nullopt, false, false)
        == Submission::Refused) {
        m_pendingSubConversations.remove(child.value);
        return std::nullopt;
    }
    return child;
}

std::optional<BlockId> ConversationWriter::insertInThread(const ConversationId &conversation,
                                                         const ThreadId &thread,
                                                         const InsertIntent &intent,
                                                         const QString &body)
{
    if (thread.isNull()) {
        // §4.5: exactly one of parent thread and anchor. An empty thread is
        // neither, and the host's name for that mistake is `AmbiguousTarget`.
        // Refusing here keeps the batch from existing.
        m_error = QStringLiteral("no thread was given, so the block has nowhere to go");
        m_lastSubmission = Submission::Refused;
        m_lastWasStaleRevision = false;
        return std::nullopt;
    }

    const BlockId block = newBlockId();

    InsertBlock insert;
    insert.block = block;
    insert.parentThread = thread;
    insert.anchorBlock = std::nullopt;
    insert.positionIntent = intent;
    insert.body = body;
    insert.bodyFormat = BodyFormat::textPlain();

    if (submitOne(conversation, insert) == Submission::Refused)
        return std::nullopt;

    return block;
}

bool ConversationWriter::replaceBody(const ConversationId &conversation,
                                     const BlockId &block,
                                     Revision expectedRevision,
                                     const QString &body)
{
    if (m_textUpdateFactory) {
        const DocumentUpdateResult update = m_textUpdateFactory(conversation, block,
                                                                 expectedRevision, body);
        if (update.status == DocumentUpdateStatus::Applied && !update.update.isEmpty())
            return applyTextUpdate(conversation, block, update.update);
        if (update.status != DocumentUpdateStatus::Unsupported || !update.plainTextReplacementAllowed) {
            m_error = update.status == DocumentUpdateStatus::Unsupported
                    && !update.plainTextReplacementAllowed
                ? QStringLiteral("typed content cannot be preserved by the plain-text editor")
                : (update.detail.isEmpty() ? QStringLiteral("could not create document update")
                                           : update.detail);
            m_lastSubmission = Submission::Refused;
            return false;
        }
    }
    ReplaceBody replace;
    replace.block = block;
    // §4.6: `expected_revision` is how a concurrent edit is detected, and sending
    // `NoRevision` would be a client asserting the block does not exist. It would be
    // rejected — correctly — so this does not paper over it.
    replace.expectedRevision = expectedRevision;
    replace.body = body;
    replace.bodyFormat = BodyFormat::textPlain();

    return submitOne(conversation, replace) != Submission::Refused;
}

bool ConversationWriter::replaceTypedBody(const ConversationId &conversation,
                                           const BlockId &block,
                                           Revision expectedRevision,
                                           const QString &body,
                                           BodyFormat format)
{
    if (!format.isValid() || format == BodyFormat::textPlain()) {
        m_error = QStringLiteral("typed body replacement requires a registered structured format");
        m_lastSubmission = Submission::Refused;
        return false;
    }
    ReplaceBody replace;
    replace.block = block;
    replace.expectedRevision = expectedRevision;
    replace.body = body;
    replace.bodyFormat = std::move(format);
    return submitOne(conversation, replace) != Submission::Refused;
}

bool ConversationWriter::applyTextUpdate(const ConversationId &conversation,
                                         const BlockId &block,
                                         const QByteArray &update,
                                         std::uint64_t documentEpoch)
{
    if (update.isEmpty() || update.size() > 1398108 || !update.startsWith("wdlt1:")
        || documentEpoch != 1) {
        m_error = QStringLiteral("invalid or unsupported document update");
        m_lastSubmission = Submission::Refused;
        return false;
    }
    return submitOne(conversation, ApplyDelta{block, documentEpoch, update}) != Submission::Refused;
}

bool ConversationWriter::applyFormatMutation(const ConversationId &conversation,
                                              const BlockId &block,
                                              const FormatMutation &mutation,
                                              std::uint64_t documentEpoch)
{
    if (documentEpoch != 1 || mutation.spanId.isEmpty()) {
        m_error = QStringLiteral("invalid or unsupported format mutation");
        m_lastSubmission = Submission::Refused;
        return false;
    }
    return submitOne(conversation, ApplyDelta{block, documentEpoch, {}, std::nullopt, mutation}) != Submission::Refused;
}

bool ConversationWriter::rename(const ConversationId &conversation, const QString &title)
{
    RenameConversation payload;
    payload.title = title;

    // No expected revision. §4.2 is last-write-wins with no merge and says so; a conflict
    // check here would invent a conflict the operation does not have, and the refusals
    // would be a client's opinion rather than the host's.
    return submitOne(conversation, payload) != Submission::Refused;
}

bool ConversationWriter::addParticipant(const ConversationId &conversation,
                                       const Actor &participant,
                                       Role role)
{
    AddParticipant payload;
    payload.participant = participant;
    payload.role = role;

    return submitOne(conversation, payload) != Submission::Refused;
}

bool ConversationWriter::removeParticipant(const ConversationId &conversation, const Actor &participant)
{
    RemoveParticipant payload;
    payload.participant = participant;

    return submitOne(conversation, payload) != Submission::Refused;
}

bool ConversationWriter::setDeleted(const ConversationId &conversation, const BlockId &block, bool deleted)
{
    SetDeleted setDeleted;
    setDeleted.block = block;
    // The flag as given, not `!deleted` and not a constant. §4.8's invertibility note is
    // about *undo* — the inverse sets the flag to its value immediately before the event,
    // which is not the same as negating what was submitted. This call is not an undo; it
    // is a setter, and honouring the argument is the whole of it.
    setDeleted.deleted = deleted;

    return submitOne(conversation, setDeleted) != Submission::Refused;
}

std::optional<BlockId> ConversationWriter::appendReply(const ConversationId &conversation,
                                                      const BlockId &anchorBlock,
                                                      const QString &body)
{
    const BlockId block = newBlockId();

    InsertBlock insert;
    insert.block = block;
    // §4.5: `anchor_block_id` alone — never a parent thread alongside it.
    insert.anchorBlock = anchorBlock;
    insert.parentThread = std::nullopt;
    // No intent. A reply goes *into* its own thread, and that thread is empty, so §4.5.2's
    // "immediately after that block" has nothing to name.
    insert.positionIntent = std::nullopt;
    insert.body = body;
    insert.bodyFormat = BodyFormat::textPlain();

    // No deleted check on `anchorBlock`. §4.8 is explicit that deleting a block does
    // not delete its replies and that they remain anchored to a tombstone; refusing
    // here would make that rule unobservable from the one API that creates replies.
    // `InFlight` is a success from here: the block exists as far as the caller is
    // concerned and the host will say later. Only `Refused` loses the id, because the id
    // will name nothing in any log.
    if (submitOne(conversation, insert, {}, true, true) == Submission::Refused)
        return std::nullopt;

    return block;
}

ConversationWriter::Submission ConversationWriter::replaceRecoveryContribution(
    const ConversationRecoveryItem &item, const QString &body, bool rebaseToRoot)
{
    if (item.batch.operations.size() != 1) {
        m_error = QStringLiteral("this recovery item is not a single paragraph contribution");
        m_lastSubmission = Submission::Refused;
        return m_lastSubmission;
    }
    const auto *original = std::get_if<InsertBlock>(&item.batch.operations.first());
    if (!original) {
        m_error = QStringLiteral("this recovery item is not a paragraph contribution");
        m_lastSubmission = Submission::Refused;
        return m_lastSubmission;
    }
    InsertBlock replacement = *original;
    replacement.body = body;
    if (rebaseToRoot) {
        replacement.anchorBlock.reset();
        replacement.parentThread = ThreadId{QStringLiteral("root")};
        replacement.positionIntent.reset();
    }
    return submitOne(item.batch.conversation, Operation{replacement}, item.batch.batchId);
}

ConversationWriter::Submission ConversationWriter::replaceRecoveryBody(
    const ConversationRecoveryItem &item, Revision currentRevision, const QString &body)
{
    if (item.batch.operations.size() != 1) {
        m_error = QStringLiteral("this recovery item is not a single body edit");
        m_lastSubmission = Submission::Refused;
        return m_lastSubmission;
    }
    const auto *original = std::get_if<ReplaceBody>(&item.batch.operations.first());
    if (!original) {
        m_error = QStringLiteral("this recovery item is not a body edit");
        m_lastSubmission = Submission::Refused;
        return m_lastSubmission;
    }
    ReplaceBody replacement = *original;
    replacement.expectedRevision = currentRevision;
    replacement.body = body;
    replacement.documentUpdate.reset();
    return submitOne(item.batch.conversation, Operation{replacement}, item.batch.batchId);
}

std::optional<Failed> ConversationWriter::discardRecoveryItem(const QString &sourceBatchId)
{
    if (!m_transport)
        return Failed{QStringLiteral("no transport is attached, so local recovery cannot be updated"), false};
    return m_transport->discardRecovery(sourceBatchId);
}

} // namespace Wave
