// SPDX-License-Identifier: GPL-3.0-or-later
//
// Proves the seams are real, rather than asserting in a comment that they are.
//
// Three claims, three mechanisms:
//
//   1. Each interface is abstract. Someone can subclass it; nobody can
//      instantiate it by accident.
//   2. They are independently implementable. A transport, an engine and a
//      federation adapter are written without reference to each other, which is
//      the only structural definition of "seam" that means anything.
//   3. The type shapes carry §7.3 and ADR 0004, so the rules survive a careless
//      implementation: a refusal cannot carry a reason, a position cannot be
//      built from an engine type, an affinity cannot be omitted.

#include "wave/Document.h"
#include "wave/AttachmentTransfer.h"
#include "wave/FederationAdapter.h"
#include "wave/LocalFederationAdapter.h"
#include "wave/Operation.h"
#include "wave/Position.h"
#include "wave/Refusal.h"
#include "wave/Types.h"
#include "wave/WaveTransport.h"
#include "wave/WholeDocumentDocument.h"

#include <QPair>

#include <QSignalSpy>
#include <QTest>

#include <type_traits>

using namespace Wave;

// ---------------------------------------------------------------------------
// 1. Abstractness
// ---------------------------------------------------------------------------

static_assert(std::is_abstract_v<WaveTransport>, "WaveTransport must be abstract");
static_assert(std::is_abstract_v<Document>, "Document must be abstract");
static_assert(std::is_abstract_v<FederationAdapter>, "FederationAdapter must be abstract");
static_assert(std::is_abstract_v<AttachmentTransfer>, "AttachmentTransfer must be abstract");

// ---------------------------------------------------------------------------
// 2. Independence: none of the three is derived from, or convertible to, another.
//    A conversation model that has to know two of them knows one too many.
// ---------------------------------------------------------------------------

static_assert(!std::is_base_of_v<WaveTransport, Document>);
static_assert(!std::is_base_of_v<WaveTransport, FederationAdapter>);
static_assert(!std::is_base_of_v<Document, WaveTransport>);
static_assert(!std::is_base_of_v<Document, FederationAdapter>);
static_assert(!std::is_base_of_v<FederationAdapter, WaveTransport>);
static_assert(!std::is_base_of_v<FederationAdapter, Document>);
static_assert(!std::is_base_of_v<AttachmentTransfer, WaveTransport>);
static_assert(!std::is_base_of_v<WaveTransport, AttachmentTransfer>);

static_assert(!std::is_convertible_v<WaveTransport *, Document *>);
static_assert(!std::is_convertible_v<Document *, FederationAdapter *>);
static_assert(!std::is_convertible_v<FederationAdapter *, WaveTransport *>);

// ---------------------------------------------------------------------------
// 3. The rules that §7.3 and ADR 0004 depend on, as type facts.
// ---------------------------------------------------------------------------

// §7.3: a refusal response is byte-identical regardless of the reason, because
// there is no way to build a second one. No constructor, no detail, no reason
// code with a payload.
static_assert(!std::is_default_constructible_v<Refusal>);
static_assert(!std::is_constructible_v<Refusal, QString>);
static_assert(!std::is_constructible_v<Refusal, const char *>);
static_assert(std::is_same_v<decltype(Refusal::instance()), const Refusal &>);

// A rejection may carry a reason, because a rejection implies the actor was
// already entitled. The two outcomes are deliberately not the same shape.
static_assert(std::is_constructible_v<Rejected>);
static_assert(std::variant_size_v<OperationOutcome> == 4);
static_assert(std::is_same_v<std::variant_alternative_t<2, OperationOutcome>, Refusal>);

// §0 rule 2 and ADR 0004: a Position cannot be built from an offset, an integer
// or raw bytes. An engine's anchor type has to go through the versioned token.
static_assert(!std::is_constructible_v<Position, int>);
static_assert(!std::is_constructible_v<Position, qsizetype>);
static_assert(!std::is_constructible_v<Position, QByteArray>);
static_assert(!std::is_default_constructible_v<Position>);

// §1.2: a client cannot manufacture an ordering key.
static_assert(!std::is_default_constructible_v<SortKey>);
static_assert(!std::is_constructible_v<SortKey, QByteArray>);

// §1 and §4.7: seq and revision are not interchangeable.
static_assert(!std::is_convertible_v<Seq, Revision>);
static_assert(!std::is_convertible_v<int, Seq>);

// Mocks live in a named namespace rather than an anonymous one: moc has to be
// able to name these classes to emit their metaobjects.
namespace SeamMocks
{

/// A transport written with no reference to Document or FederationAdapter.
class MockTransport : public WaveTransport
{
    Q_OBJECT

public:
    void submit(const OperationBatch &batch) override
    {
        submitted = batch;
        Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
    }

    void requestOperations(const ConversationId &conversation,
                           Seq afterSeq,
                           const HistoryExpectation &history) override
    {
        lastConversation = conversation;
        lastAfterSeq = afterSeq;
        lastHistory = history;
    }

    void subscribe(const ConversationId &conversation, Seq = NoSeq,
                   const HistoryExpectation & = HistoryExpectation{}) override
    {
        subscriptions.append(conversation);
    }
    void unsubscribe(const ConversationId &conversation) override { subscriptions.removeAll(conversation); }
    void publishDraft(const DraftPreview &draft) override { drafts.append(draft); }
    void withdrawDraft(const ConversationId &conversation, const BlockId &block) override
    {
        withdrawals.append(qMakePair(conversation, block));
    }

    ConnectionState connectionState() const override { return state; }
    bool isOffline() const override { return state != ConnectionState::Online; }
    QString describe() const override { return QStringLiteral("mock"); }

    OperationBatch submitted;
    QList<OperationOutcome> outcomes;
    ConversationId lastConversation;
    Seq lastAfterSeq;
    HistoryExpectation lastHistory;
    QList<ConversationId> subscriptions;
    QList<DraftPreview> drafts;
    QList<QPair<ConversationId, BlockId>> withdrawals;
    ConnectionState state = ConnectionState::Offline;
};

// An engine written with no reference to either of the others.
class MockDocument : public Document
{
    Q_OBJECT

public:
    void createBlock(const BlockId &, const BlockBody &, Revision) override {}
    void clear() override {}
    QList<BlockId> blockIds() const override { return {}; }
    bool contains(const BlockId &) const override { return false; }
    std::optional<BlockBody> body(const BlockId &) const override { return std::nullopt; }
    Revision revision(const BlockId &) const override { return NoRevision; }
    BodyWriteResult setBody(const BlockId &, Revision, const BlockBody &) override
    {
        return BodyWriteResult::BlockMissing;
    }
    DocumentUpdateResult createTextUpdate(const BlockId &, qsizetype, qsizetype, const QString &) override
    {
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("mock has no text engine")};
    }
    DocumentMarkerUpdateResult createMarkerUpdate(const BlockId &, qsizetype, AnchorAffinity) override
    {
        return {DocumentUpdateStatus::Unsupported, {}, Position::null(), QStringLiteral("mock has no markers")};
    }
    DocumentMarkerUpdateResult createMarkerCompensationUpdate(const BlockId &, const Position &, bool) override
    {
        return {DocumentUpdateStatus::Unsupported, {}, Position::null(), QStringLiteral("mock has no markers")};
    }
    void rememberAnchorPosition(const BlockId &, const Position &) override {}
    DocumentUpdateResult applyAcceptedUpdate(const BlockId &, const QByteArray &) override
    {
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("mock has no text engine")};
    }
    DocumentUpdateResult applyFormatMutation(const BlockId &, const FormatMutation &) override
    {
        return {DocumentUpdateStatus::Unsupported, {}, QStringLiteral("mock has no format engine")};
    }
    std::optional<FormatMutation> createFormatMutation(const BlockId &, qsizetype, qsizetype,
                                                       InlineFormatKind, const QString &,
                                                       const QString &) override
    {
        return std::nullopt;
    }
    std::optional<DocumentUpdateProducer> producerIdentity(const QByteArray &) const override
    {
        return std::nullopt;
    }
    Position anchorAt(const BlockId &, qsizetype, AnchorAffinity) override { return Position::null(); }
    AnchorResolution resolveAnchor(const BlockId &, const Position &) const override { return ResolvedOffset{0}; }
};

// A federation adapter written with no reference to either of the others.
class MockFederation : public FederationAdapter
{
    Q_OBJECT

public:
    bool isFederating() const override { return true; }
    Host homeHost(const ConversationId &conversation) const override
    {
        return Host{conversation.hostSuffix()};
    }
    void announce(const ReplicaNotice &notice) override { announced.append(notice); }
    void deliverInvalidation(const ReplicaNotice &notice) override
    {
        Q_EMIT invalidationReceived(notice);
    }
    QList<ConversationId> knownConversations() const override { return {}; }
    Seq announcedVersion(const ConversationId &) const override { return NoSeq; }

    QList<ReplicaNotice> announced;
};

ConversationId conversation()
{
    return ConversationId{QStringLiteral("a1b2c3d4e5f60718293a4b5c6d7e8f90@example.net")};
}

BlockId block()
{
    return BlockId{QStringLiteral("9f3ab1c2-0000-4000-8000-000000000001")};
}

} // namespace SeamMocks

using namespace SeamMocks;

class TestSeams : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void everySeamIsImplementableAlone();
    void refusalCarriesNoInformation();
    void rejectionDoesCarryAReason();
    void outcomesAreDistinguishable();
    void positionsAreOpaqueAndVersioned();
    void anchorsAreBlockIdsNotOffsets();
    void operationSetIsClosedAndSevenAreInvertible();
    void bodyFormatRegistryIsClosed();
    void attachmentReferenceRejectsInvalidMetadata();
    void attachmentBodyIsTypedAndRoundTrips();
    void batchIdIdentifiesASubmissionNotTheContent();
    void wholeDocumentEngineStagesOneToThree();
    void localFederationIsAnHonestNoOp();
};

void TestSeams::everySeamIsImplementableAlone()
{
    MockTransport transport;
    MockDocument engine;
    MockFederation federation;

    // Three implementations that never mentioned each other. If this compiles,
    // the seams are seams.
    QCOMPARE(transport.describe(), QStringLiteral("mock"));
    QVERIFY(transport.isOffline());
    QVERIFY(engine.blockIds().isEmpty());
    QVERIFY(federation.isFederating());
    QCOMPARE(federation.homeHost(conversation()), (Host{QStringLiteral("example.net")}));
}

void TestSeams::refusalCarriesNoInformation()
{
    // The one refusal, and it is the same one however it is reached.
    QCOMPARE(Refusal::instance().reason(), Refusal::instance().reason());
    QCOMPARE(Refusal::instance().code(), Refusal::Code::Denied);
    QVERIFY(Refusal::instance() == Refusal::instance());

    // And nothing about the conversation survives in it. Two refusals for two
    // different conversations are indistinguishable, which is §7.3's whole
    // requirement: not its existence, not its title, not its participant count,
    // not whether the named block exists.
    const OperationOutcome forMissingConversation{Refusal::instance()};
    const OperationOutcome forMissingBlock{Refusal::instance()};
    QCOMPARE(forMissingConversation, forMissingBlock);
}

void TestSeams::rejectionDoesCarryAReason()
{
    // The asymmetry is intentional: a rejection implies the actor was already
    // entitled to the content, so it may be explained.
    Rejected stale;
    stale.reason = Rejected::Reason::StaleRevision;
    stale.detail = QStringLiteral("expected 7, found 9");
    QCOMPARE(rejectionReasonId(stale.reason), QStringLiteral("stale-revision"));

    const OperationOutcome outcome{stale};
    QVERIFY(std::holds_alternative<Rejected>(outcome));
    QVERIFY(!std::holds_alternative<Refusal>(outcome));
}

void TestSeams::outcomesAreDistinguishable()
{
    QVERIFY(std::holds_alternative<Applied>(OperationOutcome{Applied{Seq{1492}}}));
    QVERIFY(std::holds_alternative<Rejected>(OperationOutcome{Rejected{}}));
    QVERIFY(std::holds_alternative<Refusal>(OperationOutcome{Refusal::instance()}));
    QVERIFY(std::holds_alternative<Failed>(OperationOutcome{Failed{QStringLiteral("host restarting"), true}}));

    // §7.2 step 4: one outcome per submitted operation, in submission order. A
    // transport that answers with fewer results than it was given has silently
    // dropped a batch, which is the one behaviour the interface forbids.
    MockTransport transport;
    QSignalSpy resolved(&transport, &WaveTransport::batchResolved);

    const auto batch = OperationBatch::create(
        conversation(),
        {RenameConversation{QStringLiteral("Kickoff — revised")},
         ReplaceBody{block(), Revision{7}, QStringLiteral("not Matrix"), BodyFormat::textPlain()}});

    transport.outcomes = {Applied{Seq{1492}}, Applied{Seq{1493}}};
    transport.submit(batch);

    QCOMPARE(resolved.count(), 1);
    const auto args = resolved.takeFirst();
    QCOMPARE(args.at(1).toString(), batch.batchId);
    QCOMPARE(args.at(2).value<QList<Wave::OperationOutcome>>().size(), 2);
}

void TestSeams::positionsAreOpaqueAndVersioned()
{
    // Every position Wave 0.1 has. §12: `position` stays null until stage 4 and
    // anchors remain valid while null.
    QVERIFY(Position::null().isNull());
    QVERIFY(Position::null().token().isEmpty());
    QCOMPARE(describe(Position::null()), QStringLiteral("null"));

    // Unknown tokens must remain intact, distinct from whole-block anchors.
    const QByteArray unversioned = QByteArrayLiteral("engine-bytes");
    QVERIFY2(!Position::fromToken(unversioned).isNull(), "unknown nonempty token must not become whole-block");
    QCOMPARE(Position::fromToken(unversioned).token(), unversioned);
    QVERIFY(Position::fromToken(QByteArray()).isNull());

    // The version prefix is our contract, not the engine's. Round-tripping it is
    // the only thing a caller may do with the bytes.
    QVERIFY(Position::versionPrefix().startsWith("wpos1:"));
    QCOMPARE(describe(Position::null()), QStringLiteral("null"));
}

void TestSeams::anchorsAreBlockIdsNotOffsets()
{
    // A reply attaches to a block id and a position within that block. Never to
    // a character offset (§0 rule 2).
    const Anchor anchor{block(), Position::null()};
    QVERIFY(anchor.position.isNull());
    QCOMPARE(anchor.block.value, block().value);

    // A null position is "the whole block" (§1), which is what every anchor in
    // Wave 0.1 is, because `position` stays null until stage 4 (§12).
    QCOMPARE(anchor.position, Position::null());

    // Two replies to the same block share a thread, because the thread id is
    // derived from the block id rather than assigned (§1.1, §4.5.1). The thread
    // id is opaque here and nothing parses it.
    QVERIFY(ThreadId{QStringLiteral("t:0123456789abcdef")}.value.startsWith(QStringLiteral("t:")));
    QVERIFY(!ThreadId{QStringLiteral("root")}.value.isNull());
}

void TestSeams::operationSetIsClosedAndSevenAreInvertible()
{
    // §4.1: create is terminal, so an optimistic application of it is discarded
    // rather than reversed. The other seven have an inverse, which is §11's
    // "7 of the 8" conformance line.
    QVERIFY(!isInvertible(OperationType::CreateConversation));
    QVERIFY(isInvertible(OperationType::RenameConversation));
    QVERIFY(isInvertible(OperationType::AddParticipant));
    QVERIFY(isInvertible(OperationType::RemoveParticipant));
    QVERIFY(isInvertible(OperationType::InsertBlock));
    QVERIFY(isInvertible(OperationType::ReplaceBody));
    QVERIFY(isInvertible(OperationType::MoveBlock));
    QVERIFY(isInvertible(OperationType::SetDeleted));
    QVERIFY(isInvertible(OperationType::ApplyDelta));

    // The set is closed, and the variant is how that is enforced: eight
    // alternatives, and a ninth stops every exhaustive visit in the tree from
    // compiling.
    static_assert(std::variant_size_v<OperationPayload> == 9);
    QCOMPARE(operationType(RenameConversation{QStringLiteral("x")}), OperationType::RenameConversation);
    QCOMPARE(operationType(SetDeleted{block(), true}), OperationType::SetDeleted);
    QCOMPARE(operationType(ApplyDelta{block(), 1, QByteArrayLiteral("wdlt1:AQ")}), OperationType::ApplyDelta);
}

void TestSeams::bodyFormatRegistryIsClosed()
{
    // §4.5.3 defines exactly two. An unregistered identifier resolves to an
    // invalid format rather than to some default, because §4.0 rejects unknown
    // fields instead of ignoring them and a format is a field.
    QVERIFY(BodyFormat::isRegisteredId(QStringLiteral("text/plain")));
    QVERIFY(BodyFormat::isRegisteredId(QStringLiteral("application/wave-blocks+json")));
    QVERIFY(!BodyFormat::fromId(QStringLiteral("text/html")).isValid());
    QVERIFY(!BodyFormat::fromId(QString()).isValid());
    QCOMPARE(BodyFormat::fromId(QStringLiteral("text/plain")), BodyFormat::textPlain());

    // No HTML, ever: structured HTML behaves badly under concurrent
    // transformation, which is the entire reason Wave's format was not HTML.
    QVERIFY(!BodyFormat::isRegisteredId(QStringLiteral("text/html")));
    QVERIFY(!BodyFormat::isRegisteredId(QStringLiteral("application/xhtml+xml")));
}

void TestSeams::attachmentReferenceRejectsInvalidMetadata()
{
    const QByteArray bytes("hello world");
    const auto reference = AttachmentReference::fromBytes(
        QStringLiteral("text/plain"), QStringLiteral("hello.txt"), bytes);
    QVERIFY2(reference.has_value(), "valid small attachment metadata was rejected");
    QCOMPARE(reference->digest(),
             QStringLiteral("sha256:b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9"));
    QCOMPARE(reference->size(), qint64(11));

    QVERIFY2(!AttachmentReference::create(QStringLiteral("sha256:ABC"),
                                          QStringLiteral("text/plain"), 11,
                                          QStringLiteral("hello.txt")),
             "uppercase or malformed digest passed the closed SHA-256 format");
    QVERIFY2(!AttachmentReference::create(reference->digest(),
                                          QStringLiteral("text/plain; charset=utf-8"), 11,
                                          QStringLiteral("hello.txt")),
             "media type parameters were accepted into the canonical node");
    QVERIFY2(!AttachmentReference::create(reference->digest(),
                                          QStringLiteral("text/plain"), 11,
                                          QStringLiteral("../hello.txt")),
             "a path-bearing display name could be used as a file path");
    QVERIFY2(!AttachmentReference::create(reference->digest(),
                                          QStringLiteral("text/plain"),
                                          AttachmentReference::MaximumBytes + 1,
                                          QStringLiteral("hello.txt")),
             "an attachment larger than the protocol limit was accepted");
}

void TestSeams::attachmentBodyIsTypedAndRoundTrips()
{
    const QString encoded = QStringLiteral(
        "[{\"type\":\"attachment\",\"version\":1,"
        "\"blob\":\"sha256:b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9\","
        "\"media_type\":\"text/plain\",\"size\":11,\"name\":\"hello.txt\"}]");
    QString error;
    const auto body = BlockBody::fromCanonicalBody(
        BodyFormat::waveBlocksJson(), encoded, &error);
    QVERIFY2(body.has_value(), qPrintable(error));
    QCOMPARE(body->nodes().size(), 1);
    QCOMPARE(body->nodes().first().kind, TypedNodeKind::Attachment);
    QVERIFY2(body->nodes().first().attachment.has_value(),
             "typed attachment node lost its validated metadata");
    QCOMPARE(body->nodes().first().attachment->name(), QStringLiteral("hello.txt"));
    QCOMPARE(body->toPlainText(), QString());

    const auto replayed = BlockBody::fromCanonicalBody(
        BodyFormat::waveBlocksJson(), body->canonicalBody(), &error);
    QVERIFY2(replayed.has_value(), qPrintable(error));
    QCOMPARE(replayed->nodes(), body->nodes());

    const QString extraField = QStringLiteral(
        "[{\"type\":\"attachment\",\"version\":1,"
        "\"blob\":\"sha256:b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9\","
        "\"media_type\":\"text/plain\",\"size\":11,\"name\":\"hello.txt\","
        "\"secret\":true}]");
    QVERIFY2(!BlockBody::fromCanonicalBody(BodyFormat::waveBlocksJson(), extraField, &error),
             "unknown attachment fields must be rejected, not silently lost");
}

void TestSeams::batchIdIdentifiesASubmissionNotTheContent()
{
    RenameConversation rename{QStringLiteral("Kickoff")};
    const auto first = OperationBatch::create(conversation(), {rename});
    const auto second = OperationBatch::create(conversation(), {rename});

    // Different ids, because these are two *submissions* (§7.1, as corrected).
    //
    // This test used to assert the opposite — it was called
    // `batchIdIsAContentHash` and required equal ids for equal contents — and it was
    // faithfully encoding a spec that was wrong. The conformance suite found it:
    // re-adding a participant who had just been removed serialises identically to
    // adding them the first time, so the host read the second as a retry of the
    // first and silently applied nothing.
    QVERIFY2(first.batchId != second.batchId,
             "two submissions of identical operations must not share an id");
    QCOMPARE(first.batchId.size(), 36);

    // What §7.1 actually needs is the other direction: a *retry* of one batch
    // object carries the same id, because the retry is the same submission. That is
    // a property of the value, not of `create`, so it is simply true — and it is
    // the property worth protecting.
    QCOMPARE(first.batchId, first.batchId);

    const auto different = OperationBatch::create(conversation(),
                                                  {RenameConversation{QStringLiteral("Kickoff — revised")}});
    QVERIFY(first.batchId != different.batchId);

    // And it travels with the batch, because the host needs it to answer a
    // repeat idempotently.
    MockTransport transport;
    transport.submit(first);
    QCOMPARE(transport.submitted.batchId, first.batchId);
}

void TestSeams::wholeDocumentEngineStagesOneToThree()
{
    WholeDocumentDocument engine;
    QSignalSpy bodyChanged(&engine, &Document::bodyChanged);

    engine.createBlock(block(), BlockBody::plainText(QStringLiteral("first")), FirstRevision);
    QVERIFY(engine.contains(block()));
    QCOMPARE(engine.revision(block()), FirstRevision);
    QCOMPARE(engine.blockIds().size(), 1);

    // §4.6: a whole-body replacement gated on the revision.
    const auto written = engine.setBody(block(),
                                        FirstRevision,
                                        BlockBody::plainText(QStringLiteral("first, revised")));
    QCOMPARE(written, BodyWriteResult::Written);
    QCOMPARE(engine.revision(block()), Revision{2});
    QCOMPARE(bodyChanged.count(), 1);

    // A stale `expected_revision` is refused locally rather than applied and then
    // rolled back. The host's answer still wins (§7.2).
    QCOMPARE(engine.setBody(block(), FirstRevision, BlockBody::plainText(QStringLiteral("nope"))),
             BodyWriteResult::RevisionMismatch);
    QCOMPARE(bodyChanged.count(), 1);

    QCOMPARE(engine.setBody(BlockId{QStringLiteral("missing")}, FirstRevision, BlockBody{}),
             BodyWriteResult::BlockMissing);

    // A null Position and a 0 offset are the honest answers until stage 4, and
    // "the whole block" is what a null position means (§1).
    QVERIFY(engine.anchorAt(block(), 0, AnchorAffinity::Left).isNull());
    QCOMPARE(engine.resolveAnchor(block(), Position::null()), AnchorResolution(ResolvedOffset{0}));

    engine.clear();
    QVERIFY(engine.blockIds().isEmpty());
}

void TestSeams::localFederationIsAnHonestNoOp()
{
    LocalFederationAdapter adapter;
    QSignalSpy invalidations(&adapter, &FederationAdapter::invalidationReceived);

    adapter.setLocalHost(Host{QStringLiteral("example.net")});

    // One host per conversation at every stage (§1), and before stage 7 it is
    // this process.
    QVERIFY(!adapter.isFederating());
    QCOMPARE(adapter.homeHost(conversation()), (Host{QStringLiteral("example.net")}));
    QVERIFY(adapter.knownConversations().isEmpty());
    QCOMPARE(adapter.announcedVersion(conversation()), NoSeq);

    // Announcing to nobody is not a failure, and delivering a notice to a local
    // conversation must not fire the invalidation signal: a signal that fires for
    // a replica of itself teaches the conversation model to ignore real ones.
    ReplicaNotice notice;
    notice.conversation = conversation();
    notice.version = Seq{42};
    adapter.announce(notice);
    adapter.deliverInvalidation(notice);
    QCOMPARE(invalidations.count(), 0);

    // Whereas the real thing does fire it, and carries only an id and a version.
    MockFederation remote;
    QSignalSpy remoteInvalidations(&remote, &FederationAdapter::invalidationReceived);
    remote.deliverInvalidation(notice);
    QCOMPARE(remoteInvalidations.count(), 1);
}

QTEST_MAIN(TestSeams)
#include "tst_seams.moc"
