// SPDX-License-Identifier: GPL-3.0-or-later
//
// T-202 part 1 — the wire codec.
//
// The property worth testing here is not "JSON round-trips". It is that the wire carries
// **the canonical bytes verbatim and checks them on arrival**, because that is what stops two
// implementations of Wave 0.1 from disagreeing silently. So the tests below include a
// deliberately corrupted event, a plausible-but-wrong `event_id`, and a reason id this build
// does not know.

#include "wave/Canonical.h"
#include "wave/Event.h"
#include "wave/Operation.h"
#include "wave/wire/Frames.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QtTest>

using namespace Wave;

class TestWire : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void everyFrameTypeRoundTrips_data();
    void everyFrameTypeRoundTrips();
    void anUnknownTypeIsNotAGuess();
    void aMalformedMemberIsRefusedRatherThanSkipped();
    void anEventWhoseIdDoesNotMatchItsBytesIsRefused();
    void anEventWithOneAlteredByteIsRefused();
    void aPayloadSurvivesTheWireByteForByte_data();
    void aPayloadSurvivesTheWireByteForByte();
    void aRefusalCarriesNothingAtAll();
    void everyRejectionReasonSurvivesTheWire_data();
    void everyRejectionReasonSurvivesTheWire();
    void anUnknownRejectionReasonIsRefused();
    void aFrameFromTheWrongDirectionIsIdentifiable();
    void aSubmitCarriesItsContentHashAndTheServerCanRecomputeIt();
    void anAnchoredCreatePayloadSurvivesWireByteForByte();
    void legacyHandshakeShapeRemainsReadable();
    void protocolOffersAreValidated();
    void applyDeltaUsesCanonicalOpaqueWireBytes();
};

// ---------------------------------------------------------------------------
// Fixtures
// ---------------------------------------------------------------------------

namespace
{

ConversationId conversation()
{
    return ConversationId{QStringLiteral("%1@waves.local")
                              .arg(QStringLiteral("a").rightJustified(32, QLatin1Char('0')))};
}

Operation sampleOperation()
{
    InsertBlock insert;
    insert.block = BlockId{QStringLiteral("c").rightJustified(32, QLatin1Char('0'))};
    insert.parentThread = ThreadId{QStringLiteral("root")};
    insert.anchorBlock = BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))};
    insert.positionIntent = std::nullopt;
    insert.body = QStringLiteral("A paragraph with \"quotes\", a backslash \\ and a newline\nin it.");
    insert.bodyFormat = BodyFormat::textPlain();
    return Operation{insert};
}

/// A committed-looking event, complete with the derived members a real one has.
Event sampleEvent(Seq seq)
{
    Event event;
    event.conversation = conversation();
    event.seq = seq;
    event.actor = Actor{QStringLiteral("clinton@waves.local")};
    event.occurredAt = 1750000000;
    event.recordedAt = 1750000001;
    event.operation = sampleOperation();
    event.id = Canonical::eventId(event);
    event.prevHash = HistoryHash{QByteArray(21, '\0')};
    event.historyHash = HistoryHash{QByteArray(21, '\x11')};
    return event;
}

QByteArray encoded(const Wire::Frame &frame)
{
    const auto bytes = Wire::encode(frame);
    return bytes.has_value() ? *bytes : QByteArray();
}

} // namespace

// ---------------------------------------------------------------------------

void TestWire::everyFrameTypeRoundTrips_data()
{
    QTest::addColumn<Wire::FrameType>("type");
    QTest::newRow("hello") << Wire::FrameType::Hello;
    QTest::newRow("auth") << Wire::FrameType::Auth;
    QTest::newRow("submit") << Wire::FrameType::Submit;
    QTest::newRow("request") << Wire::FrameType::Request;
    QTest::newRow("subscribe") << Wire::FrameType::Subscribe;
    QTest::newRow("unsubscribe") << Wire::FrameType::Unsubscribe;
    QTest::newRow("welcome") << Wire::FrameType::Welcome;
    QTest::newRow("unsupported-version") << Wire::FrameType::UnsupportedVersion;
    QTest::newRow("refused") << Wire::FrameType::Refused;
    QTest::newRow("resolved") << Wire::FrameType::Resolved;
    QTest::newRow("events") << Wire::FrameType::Events;
    QTest::newRow("mismatch") << Wire::FrameType::HistoryMismatch;
    QTest::newRow("membership") << Wire::FrameType::Membership;
    QTest::newRow("publish-draft") << Wire::FrameType::PublishDraft;
    QTest::newRow("withdraw-draft") << Wire::FrameType::WithdrawDraft;
    QTest::newRow("attachment-upload") << Wire::FrameType::UploadAttachment;
    QTest::newRow("attachment-download-request") << Wire::FrameType::DownloadAttachment;
    QTest::newRow("search") << Wire::FrameType::Search;
    QTest::newRow("robot-hello") << Wire::FrameType::RobotHello;
    QTest::newRow("draft") << Wire::FrameType::Draft;
    QTest::newRow("draft-withdrawn") << Wire::FrameType::DraftWithdrawn;
    QTest::newRow("attachment-upload-ready") << Wire::FrameType::AttachmentUploadReady;
    QTest::newRow("attachment-uploaded") << Wire::FrameType::AttachmentUploaded;
    QTest::newRow("attachment-download") << Wire::FrameType::AttachmentDownload;
    QTest::newRow("search-results") << Wire::FrameType::SearchResults;
}

void TestWire::everyFrameTypeRoundTrips()
{
    QFETCH(Wire::FrameType, type);

    Wire::Frame frame = Wire::RefusalFrame{};
    switch (type) {
    case Wire::FrameType::Hello:
        frame = Wire::Hello{Actor{QStringLiteral("clinton@waves.local")},
                            QStringLiteral("a password with a space"),
                            Wire::Hello::Offer{true, {1, 2}, {QStringLiteral("wdlt1")}}};
        break;
    case Wire::FrameType::Auth:
        frame = Wire::Auth{QByteArray::fromHex("00ff107f"),
                           Wire::Hello::Offer{true, {1, 2}, {QStringLiteral("wdlt1")}}};
        break;
    case Wire::FrameType::RobotHello:
        frame = Wire::RobotHello{
            QStringLiteral("00000000-0000-4000-8000-000000000003"),
            QString(64, QLatin1Char('a')),
            Wire::Hello::Offer{true, {2}, {QStringLiteral("wdlt1"), QStringLiteral("wpos2")}}};
        break;
    case Wire::FrameType::Submit: {
        OperationBatch batch = OperationBatch::create(conversation(), {sampleOperation()});
        frame = Wire::Submit{batch.conversation, batch.batchId, batch.operations,
                             Canonical::batchContentHash(batch.conversation, batch.operations)};
        break;
    }
    case Wire::FrameType::Request: {
        Wire::Request request;
        request.conversation = conversation();
        request.afterSeq = Seq{7};
        request.history = HistoryExpectation::verifyAgainst(HistoryHash{QByteArray(21, '\x7')});
        frame = request;
        break;
    }
    case Wire::FrameType::Subscribe: {
        Wire::Subscribe subscribe;
        subscribe.conversation = conversation();
        subscribe.afterSeq = Seq{4};
        subscribe.history = HistoryExpectation::verifyAgainst(HistoryHash{QByteArray(21, '\x4')});
        frame = subscribe;
        break;
    }
    case Wire::FrameType::Unsubscribe:
        frame = Wire::Unsubscribe{conversation()};
        break;
    case Wire::FrameType::Welcome:
        frame = Wire::Welcome{Actor{QStringLiteral("clinton@waves.local")},
                              QByteArray::fromHex("aabbcc"), 1750003600, 1, std::nullopt};
        break;
    case Wire::FrameType::UnsupportedVersion:
        frame = Wire::UnsupportedVersionFrame{{1, 2}};
        break;
    case Wire::FrameType::Resolved:
        frame = Wire::Resolved{conversation(), QStringLiteral("batch-1"),
                                {OperationOutcome{Applied{Seq{4}}},
                                 OperationOutcome{Rejected{Rejected::Reason::StaleRevision,
                                                          QStringLiteral("detail")}},
                                 OperationOutcome{Refusal::instance()},
                                 OperationOutcome{Failed{QStringLiteral("io"), true}}}};
        break;
    case Wire::FrameType::Events:
        frame = Wire::Events{conversation(), Seq{1}, Seq{1}, HistoryHash{QByteArray(21, '\x3')},
                             {sampleEvent(Seq{1})}};
        break;
    case Wire::FrameType::HistoryMismatch:
        frame = Wire::HistoryMismatchFrame{conversation(), Seq{5}, HistoryHash{QByteArray(21, '\x1')},
                                           HistoryHash{QByteArray(21, '\x2')}};
        break;
    case Wire::FrameType::Membership:
        frame = Wire::Membership{{conversation(),
                                  ConversationId{QStringLiteral("b@waves.local")}}};
        break;
    case Wire::FrameType::PublishDraft: {
        DraftPreview preview;
        preview.conversation = conversation();
        preview.block = BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000d1")};
        preview.baseRevision = Revision{3};
        preview.text = QStringLiteral("half a sentence");
        preview.cursor = 6;
        frame = Wire::PublishDraft{preview};
        break;
    }
    case Wire::FrameType::WithdrawDraft:
        frame = Wire::WithdrawDraft{conversation(),
                                    BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000d1")}};
        break;
    case Wire::FrameType::UploadAttachment: {
        const auto reference = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("sample.bin"),
            QByteArray("wire bytes"));
        QVERIFY(reference.has_value());
        frame = Wire::UploadAttachment{conversation(), *reference};
        break;
    }
    case Wire::FrameType::DownloadAttachment:
        frame = Wire::DownloadAttachment{conversation(),
            QStringLiteral("sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")};
        break;
    case Wire::FrameType::Search:
        frame = Wire::SearchRequestFrame{
            QStringLiteral("00000000-0000-4000-8000-000000000001"),
            SearchRequest{QStringLiteral("needle"), SearchScope::Both, 5, {}}};
        break;
    case Wire::FrameType::Draft: {
        DraftPreview preview;
        preview.conversation = conversation();
        preview.block = BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000d1")};
        preview.baseRevision = Revision{3};
        preview.text = QStringLiteral("half a sentence");
        preview.cursor = 6;
        frame = Wire::Draft{Actor{QStringLiteral("clinton@waves.local")}, preview};
        break;
    }
    case Wire::FrameType::DraftWithdrawn:
        frame = Wire::DraftWithdrawn{Actor{QStringLiteral("clinton@waves.local")}, conversation(),
                                     BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000d1")}};
        break;
    case Wire::FrameType::AttachmentUploadReady:
        frame = Wire::AttachmentUploadReady{};
        break;
    case Wire::FrameType::AttachmentUploaded:
        frame = Wire::AttachmentUploaded{};
        break;
    case Wire::FrameType::AttachmentDownload: {
        const auto reference = AttachmentReference::fromBytes(
            QStringLiteral("application/octet-stream"), QStringLiteral("sample.bin"),
            QByteArray("wire bytes"));
        QVERIFY(reference.has_value());
        frame = Wire::AttachmentDownload{*reference};
        break;
    }
    case Wire::FrameType::SearchResults: {
        Wire::SearchResultsFrame response;
        response.requestId = QStringLiteral("00000000-0000-4000-8000-000000000001");
        response.page.results.append(SearchResult{
            conversation(), BlockId{QStringLiteral("00000000-0000-4000-8000-0000000000e1")},
            Seq{4}, SearchSource::History, SearchField::Body,
            QStringLiteral("some needle in this historical snippet")});
        response.page.nextCursor = QStringLiteral("00000000-0000-4000-8000-000000000002");
        frame = response;
        break;
    }
    case Wire::FrameType::Refused:
        break;
    }

    const QByteArray bytes = encoded(frame);
    if (type == Wire::FrameType::RobotHello) {
        QVERIFY2(bytes.contains("\"type\":\"robot_hello\""),
                 "the service credential must use its dedicated first-frame type");
        QVERIFY2(!bytes.contains("actor"),
                 "the service actor must come from the authenticated credential record");
    }
    QVERIFY2(!bytes.isEmpty(),
             qPrintable(QStringLiteral("frame type %1 did not encode").arg(Wire::frameTypeId(type))));

    const auto decoded = Wire::decode(bytes);
    QVERIFY2(decoded.has_value(),
             qPrintable(QStringLiteral("frame type %1 encoded but did not decode back")
                            .arg(Wire::frameTypeId(type))));
    QCOMPARE(Wire::frameTypeOf(*decoded), type);

    // And encoding the decoded frame must reproduce the same bytes. Without that, a frame is
    // not a value: a peer that re-serialises before re-hashing would compute a different id and
    // reject its own message.
    QCOMPARE(encoded(*decoded), bytes);
}

void TestWire::anUnknownTypeIsNotAGuess()
{
    // A frame from a future build, or a typo, or an attack. All three get the same answer: a
    // decode to nothing. There is no "unknown" variant and no skipping, because skipping is how
    // a peer ends up honouring an instruction nobody wrote.
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"reorder_history","seq":1})")).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"submit"})")).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"seq":1})")).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":42})")).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral("not json at all")).has_value());
    QVERIFY(!Wire::decode(QByteArray()).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral("[]")).has_value());

    QVERIFY(!Wire::frameTypeFromId(QStringLiteral("reorder_history")).has_value());
    QVERIFY(Wire::frameTypeFromId(QStringLiteral("submit")).has_value());
}

void TestWire::aMalformedMemberIsRefusedRatherThanSkipped()
{
    // Every one of these is a frame with a member of the wrong JSON kind. A decoder that
    // defaulted them would deliver an event from the wrong conversation or with somebody else's
    // sequence number, which is worse than dropping it.
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"events","conversation_id":1})")).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"events","seq":"7"})")).has_value());
    QVERIFY(!Wire::decode(
                 QByteArrayLiteral(R"({"type":"request","after_seq":1.5})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"request","verify":"yes"})")).has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"welcome","expires_at":null})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"subscribe","conversation_id":"a@waves.local"})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"membership","conversations":[1]})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"publish_draft","conversation_id":"a@waves.local","block_id":"b","revision":1,"text":"t","cursor":-1})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"draft","conversation_id":"a@waves.local","block_id":"b","revision":1,"text":"t","cursor":0})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"hello","user":"a@waves.local","password":"p","supported_protocols":[2,1],"document_adapters":[]})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"auth","token":"00","supported_protocols":[1],"document_adapters":["wdlt1","wdlt1"]})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"hello","user":"a@waves.local","password":"p","supported_protocols":[1]})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"welcome","actor":"a@waves.local","token":"00","expires_at":1,"protocol_version":1})"))
                 .has_value());
    // An events frame whose `events` is not an array, and one whose event is not an object.
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"events","events":"none"})"))
                 .has_value());
    QVERIFY(!Wire::decode(QByteArrayLiteral(R"({"type":"events","events":["one"]})"))
                 .has_value());
    // A resolved frame whose outcome carries a `kind` nobody defined.
    QVERIFY(!Wire::decode(QByteArrayLiteral(
                              R"({"type":"resolved","outcomes":[{"kind":"shrugged"}]})"))
                 .has_value());
}

void TestWire::legacyHandshakeShapeRemainsReadable()
{
    const QByteArray hello = QByteArrayLiteral(
        R"({"type":"hello","user":"a@waves.local","password":"p"})");
    const auto decodedHello = Wire::decode(hello);
    QVERIFY2(decodedHello.has_value(), "legacy hello frame must remain readable");
    const auto *typedHello = std::get_if<Wire::Hello>(&*decodedHello);
    QVERIFY2(typedHello != nullptr, "legacy hello must decode as Hello");
    QVERIFY2(!typedHello->offer.present, "legacy hello must mean protocol v1 without an offer");
    const auto encodedHello = Wire::encode(*decodedHello);
    QVERIFY2(encodedHello.has_value(), "legacy hello must remain encodable");
    QVERIFY2(!QJsonDocument::fromJson(*encodedHello).object().contains(
                 QStringLiteral("supported_protocols")),
             "legacy hello encoding must preserve its original shape");

    const QByteArray auth = QByteArrayLiteral(R"({"type":"auth","token":"00ff"})");
    const auto decodedAuth = Wire::decode(auth);
    QVERIFY2(decodedAuth.has_value(), "legacy auth frame must remain readable");
    const auto *typedAuth = std::get_if<Wire::Auth>(&*decodedAuth);
    QVERIFY2(typedAuth != nullptr, "legacy auth must decode as Auth");
    QVERIFY2(!typedAuth->offer.present, "legacy auth must mean protocol v1 without an offer");
    const auto encodedAuth = Wire::encode(*decodedAuth);
    QVERIFY2(encodedAuth.has_value(), "legacy auth must remain encodable");
    QVERIFY2(!QJsonDocument::fromJson(*encodedAuth).object().contains(
                 QStringLiteral("document_adapters")),
             "legacy auth encoding must preserve its original shape");

    const QByteArray welcome = QByteArrayLiteral(
        R"({"type":"welcome","actor":"a@waves.local","token":"00","expires_at":1})");
    const auto decodedWelcome = Wire::decode(welcome);
    QVERIFY2(decodedWelcome.has_value(), "legacy welcome frame must remain readable");
    const auto *typedWelcome = std::get_if<Wire::Welcome>(&*decodedWelcome);
    QVERIFY2(typedWelcome != nullptr, "legacy welcome must decode as Welcome");
    QVERIFY2(!typedWelcome->protocolVersion.has_value(),
             "legacy welcome must signal the implicit v1 session");
}

void TestWire::protocolOffersAreValidated()
{
    Wire::Hello offered{Actor{QStringLiteral("a@waves.local")}, QStringLiteral("p"),
                        Wire::Hello::Offer{true, {1, 2}, {QStringLiteral("wdlt1")}}};
    const auto encodedOffer = Wire::encode(Wire::Frame{offered});
    QVERIFY2(encodedOffer.has_value(), "well-formed ordered protocol offer must encode");
    const auto decodedOffer = Wire::decode(*encodedOffer);
    QVERIFY2(decodedOffer.has_value(), "well-formed protocol offer must decode");
    const auto *hello = std::get_if<Wire::Hello>(&*decodedOffer);
    QVERIFY2(hello != nullptr, "protocol offer must decode as Hello");
    QVERIFY2(hello->offer.present, "offered Hello must retain its offer marker");
    QCOMPARE(hello->offer.supportedProtocols, QList<int>({1, 2}));
    QCOMPARE(hello->offer.documentAdapters, QStringList({QStringLiteral("wdlt1")}));

    offered.offer.supportedProtocols = {2, 1};
    QVERIFY2(!Wire::encode(Wire::Frame{offered}).has_value(),
             "encoder must reject a nonascending protocol list");

    QVERIFY2(!Wire::encode(Wire::Frame{Wire::Welcome{
                 Actor{QStringLiteral("a@waves.local")}, {}, 1, 1,
                 QStringLiteral("wdlt1")}}).has_value(),
             "protocol v1 welcome must not claim a document adapter");
    QVERIFY2(!Wire::encode(Wire::Frame{Wire::Welcome{
                 Actor{QStringLiteral("a@waves.local")}, {}, 1, 2, std::nullopt}}).has_value(),
             "protocol v2 welcome must select its required document adapter");

    const auto unsupported = Wire::encode(Wire::Frame{Wire::UnsupportedVersionFrame{{1, 2}}});
    QVERIFY2(unsupported.has_value(), "server protocol list must encode");
    const auto decodedUnsupported = Wire::decode(*unsupported);
    QVERIFY2(decodedUnsupported.has_value(), "unsupported-version response must decode");
    const auto *response = std::get_if<Wire::UnsupportedVersionFrame>(&*decodedUnsupported);
    QVERIFY2(response != nullptr, "incompatibility response must have its own typed frame");
    QCOMPARE(response->supportedProtocols, QList<int>({1, 2}));
}

void TestWire::anEventWhoseIdDoesNotMatchItsBytesIsRefused()
{
    QJsonObject event;
    event.insert(QStringLiteral("event_id"), QStringLiteral("%1").arg(
                     QStringLiteral("f").repeated(32), Qt::AlignRight));
    event.insert(QStringLiteral("conversation_id"), conversation().value);
    event.insert(QStringLiteral("seq"), 1);
    event.insert(QStringLiteral("actor"), QStringLiteral("clinton@waves.local"));
    event.insert(QStringLiteral("occurred_at"), 1750000000);
    event.insert(QStringLiteral("recorded_at"), 1750000001);
    event.insert(QStringLiteral("type"), QStringLiteral("block.insert"));
    event.insert(QStringLiteral("payload"),
                 QString::fromUtf8(Canonical::payloadBytes(sampleOperation())));
    event.insert(QStringLiteral("prev_hash"), QString(64, QLatin1Char('0')));
    event.insert(QStringLiteral("history_hash"), QString(64, QLatin1Char('1')));

    QJsonObject frame;
    frame.insert(QStringLiteral("type"), QStringLiteral("events"));
    frame.insert(QStringLiteral("conversation_id"), conversation().value);
    frame.insert(QStringLiteral("from_seq"), 1);
    frame.insert(QStringLiteral("to_seq"), 1);
    frame.insert(QStringLiteral("history_hash"), QString(64, QLatin1Char('1')));
    frame.insert(QStringLiteral("events"), QJsonArray{event});

    QVERIFY2(!Wire::decode(QJsonDocument(frame).toJson(QJsonDocument::Compact)).has_value(),
             "an event whose event_id does not match its canonical bytes decoded successfully, so "
             "the id check on receipt is not happening");
}

void TestWire::anEventWithOneAlteredByteIsRefused()
{
    Event event = sampleEvent(Seq{1});
    QJsonObject frameObject;
    QJsonObject eventObject;
    eventObject.insert(QStringLiteral("event_id"), event.id.value);
    eventObject.insert(QStringLiteral("conversation_id"), event.conversation.value);
    eventObject.insert(QStringLiteral("seq"), 1);
    eventObject.insert(QStringLiteral("actor"), event.actor.address);
    eventObject.insert(QStringLiteral("occurred_at"), 1750000000);
    eventObject.insert(QStringLiteral("recorded_at"), 1750000001);
    eventObject.insert(QStringLiteral("type"), Canonical::operationTypeId(event.type()));
    eventObject.insert(QStringLiteral("payload"),
                       QString::fromUtf8(Canonical::payloadBytes(event.operation)));
    eventObject.insert(QStringLiteral("prev_hash"), QString::fromLatin1(event.prevHash.bytes().toHex()));
    eventObject.insert(QStringLiteral("history_hash"),
                       QString::fromLatin1(event.historyHash.bytes().toHex()));

    // Untampered: it decodes. Proving the negative below means something needs this.
    frameObject.insert(QStringLiteral("type"), QStringLiteral("events"));
    frameObject.insert(QStringLiteral("conversation_id"), conversation().value);
    frameObject.insert(QStringLiteral("from_seq"), 1);
    frameObject.insert(QStringLiteral("to_seq"), 1);
    frameObject.insert(QStringLiteral("history_hash"),
                       QString::fromLatin1(event.historyHash.bytes().toHex()));
    frameObject.insert(QStringLiteral("events"), QJsonArray{eventObject});
    QVERIFY(Wire::decode(QJsonDocument(frameObject).toJson(QJsonDocument::Compact)).has_value());

    // One character of one body changed, `event_id` left alone. This is the whole argument for
    // carrying the canonical bytes verbatim: the tampering is detected rather than delivered.
    const QString tamperedBody = QStringLiteral("A paragraph with \"quotes\", a backslash \\ and a newline\nin itZ");
    Operation altered = event.operation;
    std::get<InsertBlock>(altered).body = tamperedBody;

    eventObject.insert(QStringLiteral("payload"),
                       QString::fromUtf8(Canonical::payloadBytes(altered)));
    QJsonObject tamperedFrame = frameObject;
    tamperedFrame.insert(QStringLiteral("events"), QJsonArray{eventObject});

    QVERIFY2(!Wire::decode(QJsonDocument(tamperedFrame).toJson(QJsonDocument::Compact)).has_value(),
             "an event with an altered body decoded, so a peer can rewrite history in transit "
             "without the id check noticing");
}

void TestWire::aPayloadSurvivesTheWireByteForByte_data()
{
    QTest::addColumn<QString>("body");
    // The cases where hand-rolled JSON tends to diverge. Each is a documented rule in
    // `Canonical.h`, and each was a real bug in somebody's canonical encoder.
    QTest::newRow("plain") << QStringLiteral("ordinary text");
    QTest::newRow("quote") << QStringLiteral("he said \"hello\"");
    QTest::newRow("backslash") << QStringLiteral("a backslash \\ here");
    QTest::newRow("newline") << QStringLiteral("line one\nline two");
    QTest::newRow("tab") << QStringLiteral("a\tb");
    QTest::newRow("control") << QStringLiteral("bell \a and form \f");
    QTest::newRow("solidus") << QStringLiteral("a/b is never escaped");
    QTest::newRow("nonascii") << QStringLiteral("héllo — ünïcode 世界");
    QTest::newRow("emoji") << QStringLiteral("wave 🌊");
    QTest::newRow("empty") << QString();
}

void TestWire::aPayloadSurvivesTheWireByteForByte()
{
    QFETCH(QString, body);

    InsertBlock insert = std::get<InsertBlock>(sampleOperation());
    insert.body = body;
    const Operation operation{insert};
    const QByteArray canonical = Canonical::payloadBytes(operation);

    OperationBatch batch = OperationBatch::create(conversation(), {operation});
    const Wire::Frame frame = Wire::Submit{
        batch.conversation, batch.batchId, batch.operations,
        Canonical::batchContentHash(batch.conversation, batch.operations)};

    const auto decoded = Wire::decode(encoded(frame));
    QVERIFY2(decoded.has_value(), qPrintable(QStringLiteral("body %1 did not survive the wire")
                                                 .arg(body.toHtmlEscaped())));

    const auto *submit = std::get_if<Wire::Submit>(&*decoded);
    QVERIFY(submit != nullptr);
    QCOMPARE(submit->operations.size(), 1);

    // The bytes, not the text. Text equality could hide a difference in encoding.
    QCOMPARE(Canonical::payloadBytes(submit->operations.first()), canonical);
    QCOMPARE(Canonical::eventId(Event{[&] {
                 Event e;
                 e.conversation = conversation();
                 e.seq = Seq{1};
                 e.actor = Actor{QStringLiteral("clinton@waves.local")};
                 e.operation = submit->operations.first();
                 return e;
             }()}),
             [&] {
                 Event e;
                 e.conversation = conversation();
                 e.seq = Seq{1};
                 e.actor = Actor{QStringLiteral("clinton@waves.local")};
                 e.operation = operation;
                 return Canonical::eventId(e);
             }());
}

void TestWire::applyDeltaUsesCanonicalOpaqueWireBytes()
{
    const Operation operation{ApplyDelta{BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))},
                                         1,
                                         QByteArrayLiteral("wdlt1:AQ")}};
    const QByteArray canonical = Canonical::payloadBytes(operation);
    QCOMPARE(canonical,
             QByteArrayLiteral("{\"block_id\":\"0000000000000000000000000000000b\",\"delta\":\"wdlt1:AQ\",\"document_epoch\":1,\"format\":null,\"reply\":null}"));
    OperationBatch batch = OperationBatch::create(conversation(), {operation});
    const auto decoded = Wire::decode(encoded(Wire::Frame{Wire::Submit{
        batch.conversation, batch.batchId, batch.operations,
        Canonical::batchContentHash(batch.conversation, batch.operations)}}));
    QVERIFY2(decoded.has_value(), "a valid block.apply_delta submit must decode");
    const auto *submit = std::get_if<Wire::Submit>(&*decoded);
    QVERIFY2(submit && submit->operations.size() == 1, "delta submit must retain one operation");
    QCOMPARE(Canonical::payloadBytes(submit->operations.first()), canonical);
    QVERIFY2(!Canonical::decodePayload(OperationType::ApplyDelta,
                  QByteArrayLiteral("{\"block_id\":\"0000000000000000000000000000000b\",\"delta\":\"wdlt1:AQ=\",\"document_epoch\":1,\"reply\":null}")).has_value(),
             "padded noncanonical base64url must be rejected");

    ReplyMutation reply;
    reply.action = ReplyMutationAction::Create;
    reply.block = BlockId{QStringLiteral("10000000-0000-4000-8000-000000000001")};
    reply.anchorPosition = Position::fromToken(QByteArrayLiteral("wpos2:AA"));
    reply.body = QStringLiteral("inline reply");
    const Operation inlineReply{ApplyDelta{BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))},
                                           1, QByteArrayLiteral("wdlt1:AQ"), reply}};
    const QByteArray replyBytes = Canonical::payloadBytes(inlineReply);
    QVERIFY2(replyBytes.contains("\"reply\":{\"action\":\"create\""),
             "first inline reply must encode the atomic create form");
    const auto replyDecoded = Canonical::decodePayload(OperationType::ApplyDelta, replyBytes);
    QVERIFY2(replyDecoded.has_value(), "atomic inline reply payload must decode");
    QCOMPARE(Canonical::payloadBytes(*replyDecoded), replyBytes);

    FormatMutation format;
    format.spanId = QStringLiteral("8a4e7e75-9a08-4c89-b753-703fa0c9a54e");
    format.kind = InlineFormatKind::Bold;
    format.startBoundary = QByteArrayLiteral("wpos1:AQ");
    format.endBoundary = QByteArrayLiteral("wpos1:Ag");
    const Operation formatOnly{ApplyDelta{BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))},
                                          1, {}, std::nullopt, format}};
    const QByteArray formatBytes = Canonical::payloadBytes(formatOnly);
    QVERIFY2(formatBytes.contains("\"delta\":null") && formatBytes.contains("\"action\":\"create\""),
             "a formatting-only mutation must omit the text delta and retain its typed form");
    const auto formatDecoded = Canonical::decodePayload(OperationType::ApplyDelta, formatBytes);
    QVERIFY2(formatDecoded.has_value(), "canonical identity-bounded format mutation must decode");
    QCOMPARE(Canonical::payloadBytes(*formatDecoded), formatBytes);
    QVERIFY2(!Canonical::decodePayload(OperationType::ApplyDelta,
        QByteArrayLiteral("{\"block_id\":\"0000000000000000000000000000000b\",\"delta\":null,\"document_epoch\":1,\"format\":null,\"reply\":null}")).has_value(),
        "an empty apply_delta without a format mutation must be rejected");
    FormatMutation controlLink = format;
    controlLink.kind = InlineFormatKind::Link;
    controlLink.target = QStringLiteral("https://example.net/") + QChar(0x0085);
    const Operation invalidLink{ApplyDelta{BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))},
                                           1, {}, std::nullopt, controlLink}};
    QVERIFY2(!Canonical::decodePayload(OperationType::ApplyDelta, Canonical::payloadBytes(invalidLink)).has_value(),
             "URI controls from the full Unicode control category must be rejected");

    ReplaceBody converted{BlockId{QStringLiteral("b").rightJustified(32, QLatin1Char('0'))},
                           Revision{4}, QStringLiteral("converted"), BodyFormat::textPlain()};
    converted.documentUpdate = QByteArrayLiteral("wdlt1:AQ");
    const Operation replacement{converted};
    const QByteArray replacementBytes = Canonical::payloadBytes(replacement);
    OperationBatch replacementBatch = OperationBatch::create(conversation(), {replacement});
    const auto replacementDecoded = Wire::decode(encoded(Wire::Frame{Wire::Submit{
        replacementBatch.conversation, replacementBatch.batchId, replacementBatch.operations,
        Canonical::batchContentHash(replacementBatch.conversation, replacementBatch.operations)}}));
    QVERIFY2(replacementDecoded.has_value(), "event-only replacement metadata must remain wire-readable");
    const auto *replacementSubmit = std::get_if<Wire::Submit>(&*replacementDecoded);
    QVERIFY2(replacementSubmit && replacementSubmit->operations.size() == 1,
             "converted replacement must remain one operation");
    QCOMPARE(Canonical::payloadBytes(replacementSubmit->operations.first()), replacementBytes);
}

void TestWire::aRefusalCarriesNothingAtAll()
{
    const QByteArray bytes = encoded(Wire::RefusalFrame{});

    QJsonObject object = QJsonDocument::fromJson(bytes).object();
    // Exactly one member: `type`. §7.3's "byte-identical regardless of the reason" is only
    // enforceable if there is nowhere to put a reason, and this asserts there is nowhere.
    QCOMPARE(object.size(), 1);
    QVERIFY(object.contains(QStringLiteral("type")));

    // Every refusal is the same bytes.
    QCOMPARE(encoded(Wire::Frame{Wire::RefusalFrame{}}), bytes);
}

void TestWire::everyRejectionReasonSurvivesTheWire_data()
{
    QTest::addColumn<Rejected::Reason>("reason");
    QTest::newRow("conversation-exists") << Rejected::Reason::ConversationExists;
    QTest::newRow("block-already-exists") << Rejected::Reason::BlockAlreadyExists;
    QTest::newRow("block-missing") << Rejected::Reason::BlockMissing;
    QTest::newRow("block-deleted") << Rejected::Reason::BlockDeleted;
    QTest::newRow("thread-missing") << Rejected::Reason::ThreadMissing;
    QTest::newRow("named-block-missing") << Rejected::Reason::NamedBlockMissing;
    QTest::newRow("stale-revision") << Rejected::Reason::StaleRevision;
    QTest::newRow("malformed-identifier") << Rejected::Reason::MalformedIdentifier;
    QTest::newRow("malformed-payload") << Rejected::Reason::MalformedPayload;
    QTest::newRow("ambiguous-target") << Rejected::Reason::AmbiguousTarget;
    QTest::newRow("unregistered-format") << Rejected::Reason::UnregisteredFormat;
    QTest::newRow("duplicate-event") << Rejected::Reason::DuplicateEvent;
    QTest::newRow("batch-aborted") << Rejected::Reason::BatchAborted;
    QTest::newRow("not-a-member") << Rejected::Reason::NotAMember;
}

void TestWire::everyRejectionReasonSurvivesTheWire()
{
    QFETCH(Rejected::Reason, reason);

    const Wire::Frame frame = Wire::Resolved{conversation(), QStringLiteral("b"),
                                              {OperationOutcome{
                                                  Rejected{reason, QStringLiteral("why not")}}}};
    const auto decoded = Wire::decode(encoded(frame));
    QVERIFY(decoded.has_value());

    const auto *resolved = std::get_if<Wire::Resolved>(&*decoded);
    QVERIFY(resolved != nullptr);
    QCOMPARE(resolved->outcomes.size(), 1);

    const auto *rejected = std::get_if<Rejected>(&resolved->outcomes.first());
    QVERIFY2(rejected != nullptr, "a rejection came back as something other than a rejection");
    QCOMPARE(rejected->reason, reason);
    QCOMPARE(rejected->detail, QStringLiteral("why not"));
}

void TestWire::anUnknownRejectionReasonIsRefused()
{
    QVERIFY2(!Wire::decode(QByteArrayLiteral(R"({"type":"resolved","outcomes":[{"kind":"rejected",)"
                                          R"("reason":"invented-later","detail":"x"}]})"))
                  .has_value(),
             "a reason id this build does not know decoded into a rejection, so a future peer's "
             "new reason would be read as one of today's — and stale-revision makes the client "
             "roll a user's edit back");
    QVERIFY(!rejectionReasonFromId(QStringLiteral("invented-later")).has_value());
    QVERIFY(rejectionReasonFromId(QStringLiteral("not-a-member")).has_value());
}

void TestWire::aFrameFromTheWrongDirectionIsIdentifiable()
{
    // A server receiving a login frame, or a client receiving one, is talking to something
    // that is not this protocol. That is worth refusing rather than ignoring, because ignoring
    // a login frame is indistinguishable from a client that failed to log in.
    for (Wire::FrameType type : {Wire::FrameType::Hello, Wire::FrameType::Auth,
                                 Wire::FrameType::Submit, Wire::FrameType::Request,
                                 Wire::FrameType::Subscribe, Wire::FrameType::Unsubscribe,
                                 Wire::FrameType::PublishDraft, Wire::FrameType::WithdrawDraft}) {
        QVERIFY2(Wire::frameSentByClient(type), qPrintable(QStringLiteral("%1 should be client-sent")
                                                               .arg(Wire::frameTypeId(type))));
    }
    for (Wire::FrameType type : {Wire::FrameType::Welcome, Wire::FrameType::UnsupportedVersion,
                                 Wire::FrameType::Refused,
                                 Wire::FrameType::Resolved, Wire::FrameType::Events,
                                 Wire::FrameType::HistoryMismatch, Wire::FrameType::Membership,
                                 Wire::FrameType::Draft, Wire::FrameType::DraftWithdrawn}) {
        QVERIFY2(!Wire::frameSentByClient(type), qPrintable(QStringLiteral("%1 should be server-sent")
                                                                .arg(Wire::frameTypeId(type))));
    }
}

void TestWire::aSubmitCarriesItsContentHashAndTheServerCanRecomputeIt()
{
    OperationBatch batch = OperationBatch::create(conversation(), {sampleOperation()});
    const QString contentHash =
        Canonical::batchContentHash(batch.conversation, batch.operations);

    const Wire::Frame frame =
        Wire::Submit{batch.conversation, batch.batchId, batch.operations, contentHash};
    const auto decoded = Wire::decode(encoded(frame));
    QVERIFY(decoded.has_value());

    const auto *submit = std::get_if<Wire::Submit>(&*decoded);
    QVERIFY(submit != nullptr);

    // §7.1's dedupe only works across a process boundary if the hash is on the wire, and only
    // works at all if the server can recompute it. The server compares these two; if they
    // differed, a retry would be a new batch rather than the same one.
    QCOMPARE(submit->contentHash, contentHash);
    QCOMPARE(Canonical::batchContentHash(submit->conversation, submit->operations), contentHash);
}

void TestWire::anAnchoredCreatePayloadSurvivesWireByteForByte()
{
    const ConversationId child = conversation();
    const ConversationId parent{QString(32, QLatin1Char('d')) + QStringLiteral("@waves.local")};
    const BlockId anchorBlock{QStringLiteral("00000000-0000-4000-8000-0000000000c1")};
    const Operation create = CreateConversation{
        child, Host{QStringLiteral("waves.local")}, QStringLiteral("Private reply"),
        ConversationAnchor{parent, Anchor{anchorBlock, Position::null()}}};
    const QByteArray expected = QByteArrayLiteral(
        "{\"anchor\":{\"block_id\":\"00000000-0000-4000-8000-0000000000c1\","
        "\"conversation_id\":\"dddddddddddddddddddddddddddddddd@waves.local\","
        "\"position\":null},\"conversation_id\":\"0000000000000000000000000000000a@waves.local\","
        "\"host\":\"waves.local\",\"title\":\"Private reply\"}");
    QCOMPARE(Canonical::payloadBytes(create), expected);

    const OperationBatch batch = OperationBatch::create(child, {create});
    const Wire::Submit submit{child, batch.batchId, batch.operations,
                              Canonical::batchContentHash(child, batch.operations)};
    const auto decoded = Wire::decode(encoded(Wire::Frame{submit}));
    QVERIFY2(decoded.has_value(), "the anchored create submission did not decode");
    const auto *roundTrip = std::get_if<Wire::Submit>(&*decoded);
    QVERIFY2(roundTrip, "the anchored create frame decoded as a different frame type");
    QCOMPARE(roundTrip->contentHash, Canonical::batchContentHash(child, roundTrip->operations));
    QCOMPARE(roundTrip->operations.size(), 1);
    QCOMPARE(Canonical::payloadBytes(roundTrip->operations.first()), expected);
    const auto *payload = std::get_if<CreateConversation>(&roundTrip->operations.first());
    QVERIFY2(payload && payload->anchor.has_value(), "the child lost its parent anchor on the wire");
    QCOMPARE(payload->anchor->conversation, parent);
    QCOMPARE(payload->anchor->anchor, (Anchor{anchorBlock, Position::null()}));
}

QTEST_MAIN(TestWire)
#include "tst_wire.moc"
