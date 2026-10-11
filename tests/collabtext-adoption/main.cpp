// SPDX-License-Identifier: GPL-3.0-or-later
// Wave-owned consumer probe. Build against a relocated installed package:
// cmake -S tests/collabtext-adoption -B /tmp/wave-ct-probe \
//   -DCMAKE_PREFIX_PATH=/path/to/relocated-prefix
// cmake --build /tmp/wave-ct-probe -j 10 && ctest --test-dir /tmp/wave-ct-probe --output-on-failure

#include <collabtext/Anchor.h>
#include <collabtext/CrdtEngine.h>
#include <collabtext/Projection.h>
#include <collabtext/Serialization.h>

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace CollabText;

class ProbeAllocator final : public Crdt::IdentityAllocator
{
public:
    explicit ProbeAllocator(std::uint8_t actorByte)
    {
        std::array<std::uint8_t, ActorId::kBytes> bytes{};
        bytes.front() = actorByte;
        m_actor = ActorId::from_bytes(bytes);
    }

    Result<std::uint64_t> reserve_run(std::uint64_t count) override
    {
        if (count == 0 || count > UINT64_MAX - m_next) {
            return Error(ErrorCode::counter_exhausted, "probe counter exhausted");
        }
        const auto first = m_next;
        m_next += count;
        return first;
    }

    void observe(std::uint64_t counter) override
    {
        if (counter >= m_next && counter != UINT64_MAX) {
            m_next = counter + 1;
        }
    }

    std::uint64_t peek() const noexcept override { return m_next; }
    const ActorId &actor() const noexcept override { return m_actor; }

private:
    ActorId m_actor;
    std::uint64_t m_next = 1;
};

const PositionScope scope{
    "wave-t305-conversation", "wave-t305-block", Primitive::text, 1};

std::unique_ptr<CrdtEngine> makeEngine(std::uint8_t actorByte)
{
    auto allocator = std::make_shared<ProbeAllocator>(actorByte);
    auto result = CrdtEngine::create(allocator, scope);
    if (!result.ok()) {
        std::cerr << "engine creation failed: " << result.error().message() << '\n';
        return {};
    }
    return std::move(result.value());
}

std::unique_ptr<CrdtEngine> makeEngineForScope(std::uint8_t actorByte,
                                               const PositionScope &streamScope)
{
    auto allocator = std::make_shared<ProbeAllocator>(actorByte);
    auto result = CrdtEngine::create(allocator, streamScope);
    if (!result.ok()) {
        std::cerr << "protocol engine creation failed: " << result.error().message() << '\n';
        return {};
    }
    return std::move(result.value());
}

bool expect(bool condition, std::string_view diagnosis)
{
    if (!condition) {
        std::cerr << "FAIL: " << diagnosis << '\n';
        return false;
    }
    return true;
}

bool checkDeterministicLegacyEventTranslation()
{
    // Fixed actors stand in for the versioned per-stream projection identity.
    // Each translator replays the complete prefix with one allocator from 1.
    auto firstCreateProjector = makeEngine(1);
    auto secondCreateProjector = makeEngine(1);
    if (!expect(firstCreateProjector && secondCreateProjector,
                "independent create-event projectors must be constructible")) return false;

    auto firstInsert = firstCreateProjector->try_insert(0, "legacy body");
    auto secondInsert = secondCreateProjector->try_insert(0, "legacy body");
    if (!expect(firstInsert.ok() && secondInsert.ok(),
                "both projectors must translate the initial legacy body")) return false;
    auto firstInsertBytes = Crdt::encode_operation(firstInsert.value());
    auto secondInsertBytes = Crdt::encode_operation(secondInsert.value());
    if (!expect(firstInsertBytes.ok() && secondInsertBytes.ok() &&
                firstInsertBytes.value() == secondInsertBytes.value(),
                "same event-derived identity and body must yield identical initial operation bytes")) return false;

    auto firstConsumer = makeEngine(3);
    auto secondConsumer = makeEngine(4);
    if (!expect(firstConsumer && secondConsumer,
                "fresh consumers must be constructible")) return false;

    for (auto *engine : {firstConsumer.get(), secondConsumer.get()}) {
        const auto outcome = engine->apply_remote(firstInsert.value());
        if (!expect(outcome.kind() == ApplyOutcomeKind::applied,
                    "each fresh engine must replay the exact create-event operation")) return false;
    }

    auto firstReplacement = firstCreateProjector->try_replace(
        0, firstCreateProjector->length(), "replacement body");
    auto secondReplacement = secondCreateProjector->try_replace(
        0, secondCreateProjector->length(), "replacement body");
    if (!expect(firstReplacement.ok() && secondReplacement.ok(),
                "both projectors must translate the same whole-body replacement")) return false;
    auto firstReplacementBytes = Crdt::encode_operation(firstReplacement.value());
    auto secondReplacementBytes = Crdt::encode_operation(secondReplacement.value());
    if (!expect(firstReplacementBytes.ok() && secondReplacementBytes.ok() &&
                firstReplacementBytes.value() == secondReplacementBytes.value(),
                "same replay prefix, replacement event identity and body must yield identical operation bytes")) return false;

    for (auto *engine : {firstConsumer.get(), secondConsumer.get()}) {
        const auto outcome = engine->apply_remote(firstReplacement.value());
        if (!expect(outcome.kind() == ApplyOutcomeKind::applied,
                    "fresh consumers must apply the deterministic replacement operation")) return false;
    }

    return expect(firstConsumer->text() == "replacement body" &&
                  secondConsumer->text() == "replacement body" &&
                  firstConsumer->text() == secondConsumer->text(),
                  "independent full-prefix translation must reconstruct identical visible bodies");
}

bool checkStrictAttachmentIsNotAVoidMarker()
{
    auto engine = makeEngine(4);
    if (!expect(bool(engine), "marker probe engine must be constructible")) return false;

    auto initial = engine->try_insert(0, "anchor");
    if (!expect(initial.ok(), "marker probe text must be inserted")) return false;
    auto attachment = engine->attachment_at(3, Affinity::right, ReferentSide::preceding);
    if (!expect(attachment.ok(), "a strict position can attach to the existing preceding character")) return false;

    auto remove = engine->try_remove(2, 1);
    if (!expect(remove.ok(), "the selected ordinary character must be removable")) return false;
    const auto resolved = engine->resolve(attachment.value());
    return expect(!resolved.ok() && resolved.error().code() == ErrorCode::detached,
                  "deleting the selected character detaches its strict token; it is not an independently surviving void node");
}

bool checkTypedMarkerSurvivesTextReplacementAndDetachesByIdentity()
{
    auto producer = makeEngine(8);
    auto peer = makeEngine(9);
    if (!expect(producer && peer, "typed-marker engines must be constructible")) return false;

    constexpr std::string_view body = "a\xF0\x9F\x98\x80" "b"; // a😀b
    auto seed = producer->try_insert(0, std::string(body));
    if (!expect(seed.ok(), "Unicode marker fixture text must be inserted")) return false;
    if (!expect(peer->apply_remote(seed.value()).kind() == ApplyOutcomeKind::applied,
                "peer must replay the exact Unicode seed operation")) return false;

    // UTF-8 byte offset five is between 😀 and b; edits still use UTF-16 offsets.
    auto inserted = producer->try_insert_marker(5);
    if (!expect(inserted.ok(), "typed void marker must insert at a scalar boundary")) return false;
    auto encodedToken = encode_position(PositionToken{inserted.value().marker});
    auto markerToken = encodedToken.ok()
        ? decode_position_as<TextMarker>(encodedToken.value())
        : Result<TextMarker>(encodedToken.error());
    if (!expect(markerToken.ok(), "typed marker token must survive its binary codec")) return false;
    constexpr std::string_view markerPositionHex =
        "43545054000205000016776176652d743330352d636f6e766572736174696f6e000f776176652d743330352d626c6f636b00000000000000010800000000000000000000000000000000000000000000050001080000000000000000000000000000000000000000000006";
    if (!expect(QByteArray::fromStdString(encodedToken.value()).toHex().toStdString() == markerPositionHex,
                "Wave's literal CTPT/2 archive fixture must remain byte-stable")) return false;
    auto markerOperation = Crdt::encode_operation(inserted.value().operation);
    constexpr std::string_view markerOperationFixture =
        "CTBO0003:{\"t\":\"e\",\"ts\":[\"08000000000000000000000000000000\",\"0000000000000006\"],\"v\":{\"08000000000000000000000000000000\":\"0000000000000004\"},\"a\":[\"0000000000000005\",\"0000000000000002\"],\"marker\":\"0000000000000001\",\"did\":[\"08000000000000000000000000000000\",\"0000000000000006\"],\"r\":[],\"nt\":[],\"if\":[{\"o\":[\"08000000000000000000000000000000\",\"0000000000000005\"],\"k\":{\"p\":[\"08000000000000000000000000000000\",\"0000000000000003\"],\"s\":\"0000000000000000\",\"r\":[\"08000000000000000000000000000000\",\"0000000000000003\"]},\"c\":\"\",\"n\":\"0000000000000001\",\"m\":\"0000000000000001\"}],\"dr\":[]}";
    if (!expect(markerOperation.ok() && markerOperation.value() == markerOperationFixture,
                "Wave's literal CTBO/0003 marker fixture must remain byte-stable")) return false;
    auto decodedMarkerOperation = markerOperation.ok()
        ? Crdt::decode_operation(std::string(markerOperationFixture))
        : Result<Crdt::Operation>(markerOperation.error());
    if (!expect(decodedMarkerOperation.ok(), "typed marker operation must round-trip CTBO")) return false;
    if (!expect(peer->apply_remote(decodedMarkerOperation.value()).kind() == ApplyOutcomeKind::applied,
                "peer must apply the replayable typed marker operation")) return false;

    // Whole-body text removal must preserve the zero-width identity in both replicas.
    auto producerText = producer->try_remove(0, producer->length());
    if (!expect(producerText.ok(), "adjacent text ranges must be removable")) return false;
    if (!expect(peer->apply_remote(producerText.value()).kind() == ApplyOutcomeKind::applied,
                "peer must replay the same whole-body text removal")) return false;
    const auto producerPosition = producer->resolve(markerToken.value());
    const auto peerPosition = peer->resolve(markerToken.value());
    if (!expect(producerPosition.ok() && peerPosition.ok() &&
                producerPosition.value().byte_offset == 0 && peerPosition.value().byte_offset == 0,
                "whole-body text removal must leave the marker resolved at its zero-width boundary")) return false;

    auto removed = producer->try_remove_marker(inserted.value().marker);
    if (!expect(removed.ok(), "marker identity must be explicitly removable")) return false;
    if (!expect(peer->apply_remote(removed.value()).kind() == ApplyOutcomeKind::applied,
                "peer must replay explicit marker removal")) return false;
    const auto detachedProducer = producer->resolve(markerToken.value());
    const auto detachedPeer = peer->resolve(markerToken.value());
    if (!expect(!detachedProducer.ok() && detachedProducer.error().code() == ErrorCode::detached &&
                !detachedPeer.ok() && detachedPeer.error().code() == ErrorCode::detached,
                "removing the marker identity must detach the original token on both replicas")) return false;

    // The candidate contract promises compensation restores the same identity.
    auto restoration = producer->try_undo();
    if (!expect(restoration.ok() && restoration.value().has_value(),
                "undoing marker removal must produce its ordinary compensating operation")) return false;
    if (!expect(peer->apply_remote(*restoration.value()).kind() == ApplyOutcomeKind::applied,
                "peer must apply marker-restoration compensation")) return false;
    const auto restoredProducer = producer->resolve(markerToken.value());
    const auto restoredPeer = peer->resolve(markerToken.value());
    return expect(restoredProducer.ok() && restoredPeer.ok(),
                  "compensating marker removal must restore the original identity on both replicas");
}

bool checkUnicodeCoordinatesAndOriginalTokenReplay()
{
    auto producer = makeEngine(6);
    auto reopened = makeEngine(7);
    if (!expect(producer && reopened, "Unicode and token-replay engines must be constructible")) return false;

    constexpr std::string_view body = "A\xF0\x9F\x98\x80\xC3\xA9"; // A😀é
    auto insert = producer->try_insert(0, std::string(body));
    if (!expect(insert.ok(), "valid non-BMP Unicode body must be inserted")) return false;
    auto wire = Crdt::encode_operation(insert.value());
    if (!expect(wire.ok(), "Unicode seed operation must encode")) return false;
    auto decoded = Crdt::decode_operation(wire.value());
    if (!expect(decoded.ok(), "Unicode seed operation must decode")) return false;
    if (!expect(reopened->apply_remote(decoded.value()).kind() == ApplyOutcomeKind::applied,
                "fresh engine must replay the Unicode seed operation")) return false;

    // Core edits use UTF-16 units; scoped position APIs use UTF-8 byte offsets.
    if (!expect(producer->length() == 4 && reopened->length() == 4,
                "A😀é must have UTF-16 length four")) return false;
    auto token = producer->boundary_at(5, Affinity::right);
    if (!expect(token.ok(), "UTF-8 offset five is the scalar boundary after the emoji")) return false;
    auto encoded = encode_position(PositionToken{token.value()});
    if (!expect(encoded.ok(), "scoped position token must encode")) return false;
    auto reopenedToken = decode_position_as<TextBoundary>(encoded.value());
    if (!expect(reopenedToken.ok(), "the original scoped token must decode after reopen")) return false;
    auto resolved = reopened->resolve(reopenedToken.value());
    return expect(resolved.ok() && resolved.value().byte_offset == 5,
                  "the original token must resolve to the same UTF-8 scalar boundary after replay");
}

bool checkOperationCodecIsCandidateBoundEvidenceOnly()
{
    auto engine = makeEngine(5);
    if (!expect(bool(engine), "codec probe engine must be constructible")) return false;
    auto operation = engine->try_insert(0, "codec probe");
    if (!expect(operation.ok(), "codec probe operation must be produced")) return false;

    auto bytes = Crdt::encode_operation(operation.value());
    if (!expect(bytes.ok(), "candidate operation must encode")) return false;
    auto decoded = Crdt::decode_operation(bytes.value());
    if (!expect(decoded.ok(), "candidate operation must decode")) return false;
    auto reencoded = Crdt::encode_operation(decoded.value());
    return expect(reencoded.ok() && reencoded.value() == bytes.value(),
                  "candidate codec must round-trip exact bytes; this does not establish a future supported reader");
}

bool checkIndependentProtocolV2Replay()
{
    QFile historyFile(QStringLiteral(WAVE_PROTOCOL_V1_HISTORY_FIXTURE));
    if (!expect(historyFile.open(QIODevice::ReadOnly), "legacy history fixture must open")) return false;
    const auto historyJson = QJsonDocument::fromJson(historyFile.readAll());
    if (!expect(historyJson.isArray() && historyJson.array().size() == 2,
                "legacy history fixture must contain conversation creation and block insertion")) return false;
    QByteArray previousHistory(21, '\0');
    QList<QJsonObject> legacyEvents;
    for (const QJsonValue &value : historyJson.array()) {
        if (!expect(value.isObject(), "every legacy history member must be an event object")) return false;
        const QJsonObject legacyEvent = value.toObject();
        QJsonObject canonicalLegacyEvent = legacyEvent;
        canonicalLegacyEvent.remove(QStringLiteral("event_id"));
        canonicalLegacyEvent.remove(QStringLiteral("prev_hash"));
        canonicalLegacyEvent.remove(QStringLiteral("history_hash"));
        const QByteArray legacyCanonical =
            QJsonDocument(canonicalLegacyEvent).toJson(QJsonDocument::Compact);
        const QByteArray legacyId = QCryptographicHash::hash(legacyCanonical,
                                                             QCryptographicHash::Sha256)
                                        .left(16).toHex();
        if (!expect(legacyId == legacyEvent.value(QStringLiteral("event_id")).toString().toLatin1(),
                    "independent consumer must preserve the old event id")) return false;
        const QJsonValue previousValue = legacyEvent.value(QStringLiteral("prev_hash"));
        if (legacyEvent.value(QStringLiteral("seq")).toInt() == 1) {
            if (!expect(previousValue.isNull(), "first legacy event must have a null previous hash")) return false;
        } else if (!expect(QByteArray::fromHex(previousValue.toString().toLatin1()) == previousHistory,
                           "legacy event must continue its previous history hash")) return false;
        previousHistory = QCryptographicHash::hash(previousHistory + legacyCanonical,
                                                   QCryptographicHash::Sha256).left(21);
        if (!expect(previousHistory.toHex() ==
                    legacyEvent.value(QStringLiteral("history_hash")).toString().toLatin1(),
                    "independent consumer must verify each legacy history hash")) return false;
        legacyEvents.append(legacyEvent);
    }

    QFile file(QStringLiteral(WAVE_PROTOCOL_V2_EVENT_FIXTURE));
    if (!expect(file.open(QIODevice::ReadOnly), "protocol v2 event fixture must open")) return false;
    const auto parsed = QJsonDocument::fromJson(file.readAll());
    if (!expect(parsed.isObject(), "protocol v2 event fixture must be one JSON object")) return false;
    const QJsonObject event = parsed.object();
    if (!expect(event.keys() == QStringList{QStringLiteral("actor"), QStringLiteral("conversation_id"),
                                            QStringLiteral("event_id"), QStringLiteral("history_hash"),
                                            QStringLiteral("occurred_at"), QStringLiteral("origin_host"),
                                            QStringLiteral("payload"), QStringLiteral("prev_hash"),
                                            QStringLiteral("recorded_at"), QStringLiteral("seq"),
                                            QStringLiteral("type")} &&
                event.value(QStringLiteral("type")).toString() == QStringLiteral("block.apply_delta") &&
                event.value(QStringLiteral("seq")).toInt() == 3 &&
                event.value(QStringLiteral("conversation_id")).toString().endsWith(
                    QLatin1Char('@') + event.value(QStringLiteral("origin_host")).toString()),
                "fixture must be a third-sequence block.apply_delta event")) return false;

    const QJsonObject payload = event.value(QStringLiteral("payload")).toObject();
    if (!expect(payload.keys() == QStringList{QStringLiteral("block_id"), QStringLiteral("delta"),
                                             QStringLiteral("document_epoch"), QStringLiteral("reply")} &&
                payload.value(QStringLiteral("document_epoch")).toInt() == 1 &&
                payload.value(QStringLiteral("reply")).isNull() &&
                payload.value(QStringLiteral("block_id")).toString()
                    == QStringLiteral("4b1c0000-0000-4000-8000-000000000001"),
                "delta event payload must match the strict v2 null-reply schema")) return false;
    if (!expect(QJsonDocument(payload).toJson(QJsonDocument::Compact).size() <= 2 * 1024 * 1024,
                "canonical delta payload must remain within the protocol size limit")) return false;

    QJsonObject canonicalEvent = event;
    canonicalEvent.remove(QStringLiteral("event_id"));
    canonicalEvent.remove(QStringLiteral("prev_hash"));
    canonicalEvent.remove(QStringLiteral("history_hash"));
    const QByteArray canonicalBytes = QJsonDocument(canonicalEvent).toJson(QJsonDocument::Compact);
    const QByteArray eventId = QCryptographicHash::hash(canonicalBytes, QCryptographicHash::Sha256)
                                   .left(16).toHex();
    if (!expect(eventId == event.value(QStringLiteral("event_id")).toString().toLatin1(),
                "independent consumer must verify the canonical event id")) return false;
    const QByteArray previous = QByteArray::fromHex(
        event.value(QStringLiteral("prev_hash")).toString().toLatin1());
    if (!expect(previous == previousHistory,
                "delta event must continue the verified legacy event history")) return false;
    const QByteArray history = QCryptographicHash::hash(previous + canonicalBytes,
                                                        QCryptographicHash::Sha256).left(21).toHex();
    if (!expect(history == event.value(QStringLiteral("history_hash")).toString().toLatin1(),
                "independent consumer must verify the chained history hash")) return false;

    const QString wrapped = payload.value(QStringLiteral("delta")).toString();
    if (!expect(wrapped.startsWith(QStringLiteral("wdlt1:")),
                "delta wrapper must use the negotiated Wave adapter version")) return false;
    const QByteArray suffix = wrapped.mid(6).toLatin1();
    const QByteArray operationBytes = QByteArray::fromBase64(suffix, QByteArray::Base64UrlEncoding);
    if (!expect(!operationBytes.isEmpty() &&
                operationBytes.startsWith("CTBO0002:") &&
                operationBytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)
                    == suffix && operationBytes.size() <= 1024 * 1024,
                "delta must be canonical unpadded base64url within the protocol bound")) return false;
    const std::string operationFrame(operationBytes.constData(),
                                     static_cast<std::size_t>(operationBytes.size()));
    const auto operation = Crdt::decode_operation(operationFrame);
    if (!expect(operation.ok(), "installed public consumer must decode the opaque CTBO update")) return false;

    // The accepted fixture's host registration binds this device actor to the
    // authenticated Wave principal. Production persistence and collision checks
    // remain a separate Wave-owned gate.
    const auto registeredProducer = ActorId::parse("05000000000000000000000000000000");
    if (!expect(registeredProducer.ok() &&
                Crdt::op_identity(operation.value()).actor == registeredProducer.value() &&
                event.value(QStringLiteral("actor")).toString() == QStringLiteral("alice@example.net"),
                "fixture update must use the actor registered to its authenticated event principal")) return false;

    const QJsonObject legacyInsert = legacyEvents.at(1);
    const QJsonObject legacyInsertPayload = legacyInsert.value(QStringLiteral("payload")).toObject();
    const PositionScope streamScope{
        event.value(QStringLiteral("conversation_id")).toString().toStdString(),
        payload.value(QStringLiteral("block_id")).toString().toStdString(),
        Primitive::text,
        static_cast<uint32_t>(payload.value(QStringLiteral("document_epoch")).toInt())};
    if (!expect(legacyInsert.value(QStringLiteral("type")).toString() == QStringLiteral("block.insert") &&
                legacyInsertPayload.value(QStringLiteral("body")).toString() == QStringLiteral("café") &&
                legacyInsertPayload.value(QStringLiteral("block_id")).toString()
                    == payload.value(QStringLiteral("block_id")).toString(),
                "delta event must address the body created by the legacy block.insert")) return false;
    auto firstAllocator = ProjectionAllocator::create(streamScope, "wave/legacy-body", 1);
    auto secondAllocator = ProjectionAllocator::create(streamScope, "wave/legacy-body", 1);
    if (!expect(firstAllocator.ok() && secondAllocator.ok(),
                "two legacy replay allocators must be constructible")) return false;
    auto first = CrdtEngine::create(firstAllocator.value(), streamScope);
    auto second = CrdtEngine::create(secondAllocator.value(), streamScope);
    if (!expect(first.ok() && second.ok(), "two independently scoped v2 consumers must be constructible")) return false;
    auto firstLegacyInsert = first.value()->try_insert(0, legacyInsertPayload.value(QStringLiteral("body")).toString().toStdString());
    auto secondLegacyInsert = second.value()->try_insert(0, legacyInsertPayload.value(QStringLiteral("body")).toString().toStdString());
    if (!expect(firstLegacyInsert.ok() && secondLegacyInsert.ok(),
                "both consumers must translate the old block.insert event")) return false;
    const auto firstLegacyBytes = Crdt::encode_operation(firstLegacyInsert.value());
    const auto secondLegacyBytes = Crdt::encode_operation(secondLegacyInsert.value());
    if (!expect(firstLegacyBytes.ok() && secondLegacyBytes.ok() &&
                firstLegacyBytes.value() == secondLegacyBytes.value(),
                "stable full-prefix translators must produce byte-identical legacy operations")) return false;
    const auto firstOutcome = first.value()->apply_remote(operation.value());
    const auto secondOutcome = second.value()->apply_remote(operation.value());
    return expect(firstOutcome.kind() == ApplyOutcomeKind::applied &&
                  secondOutcome.kind() == ApplyOutcomeKind::applied &&
                  first.value()->text() == "café codec probe" &&
                  second.value()->text() == first.value()->text(),
                  "both independent consumers must replay the accepted event update to the same document");
}

bool checkAtomicFirstReplyFixture()
{
    QFile historyFile(QStringLiteral(WAVE_PROTOCOL_V1_HISTORY_FIXTURE));
    if (!expect(historyFile.open(QIODevice::ReadOnly), "reply fixture's v1 prefix must open")) return false;
    const auto history = QJsonDocument::fromJson(historyFile.readAll()).array();
    const QJsonObject legacyInsert = history.at(1).toObject();
    const QJsonObject legacyPayload = legacyInsert.value(QStringLiteral("payload")).toObject();

    QFile deltaFile(QStringLiteral(WAVE_PROTOCOL_V2_EVENT_FIXTURE));
    if (!expect(deltaFile.open(QIODevice::ReadOnly), "reply fixture's regular delta prefix must open")) return false;
    const QJsonObject deltaEvent = QJsonDocument::fromJson(deltaFile.readAll()).object();
    const QJsonObject deltaPayload = deltaEvent.value(QStringLiteral("payload")).toObject();
    const QByteArray deltaBytes = QByteArray::fromBase64(
        deltaPayload.value(QStringLiteral("delta")).toString().mid(6).toLatin1(), QByteArray::Base64UrlEncoding);
    auto deltaOperation = Crdt::decode_operation(
        std::string(deltaBytes.constData(), static_cast<std::size_t>(deltaBytes.size())));
    if (!expect(deltaOperation.ok(), "reply fixture's regular delta must decode")) return false;

    QFile replyFile(QStringLiteral(WAVE_PROTOCOL_V2_REPLY_FIXTURE));
    if (!expect(replyFile.open(QIODevice::ReadOnly), "first-reply event fixture must open")) return false;
    const auto parsed = QJsonDocument::fromJson(replyFile.readAll());
    if (!expect(parsed.isObject(), "first-reply fixture must be an event object")) return false;
    const QJsonObject event = parsed.object();
    const QJsonObject payload = event.value(QStringLiteral("payload")).toObject();
    const QJsonObject reply = payload.value(QStringLiteral("reply")).toObject();
    if (!expect(event.value(QStringLiteral("seq")).toInt() == 4 &&
                event.value(QStringLiteral("type")).toString() == QStringLiteral("block.apply_delta") &&
                payload.keys() == QStringList{QStringLiteral("block_id"), QStringLiteral("delta"),
                                              QStringLiteral("document_epoch"), QStringLiteral("reply")} &&
                reply.keys() == QStringList{QStringLiteral("action"), QStringLiteral("anchor_position"),
                                            QStringLiteral("attrs"), QStringLiteral("block_id"),
                                            QStringLiteral("body"), QStringLiteral("body_format")} &&
                reply.value(QStringLiteral("action")).toString() == QStringLiteral("create") &&
                reply.value(QStringLiteral("body_format")).toString() == QStringLiteral("text/plain") &&
                reply.value(QStringLiteral("attrs")).toObject()
                    == QJsonObject{{QStringLiteral("kind"), QStringLiteral("paragraph")}},
                "one canonical event must carry both marker update and strict reply creation data")) return false;

    QJsonObject canonicalEvent = event;
    canonicalEvent.remove(QStringLiteral("event_id"));
    canonicalEvent.remove(QStringLiteral("prev_hash"));
    canonicalEvent.remove(QStringLiteral("history_hash"));
    const QByteArray canonicalBytes = QJsonDocument(canonicalEvent).toJson(QJsonDocument::Compact);
    const QByteArray eventId = QCryptographicHash::hash(canonicalBytes, QCryptographicHash::Sha256)
                                   .left(16).toHex();
    if (!expect(eventId == event.value(QStringLiteral("event_id")).toString().toLatin1(),
                "first-reply fixture must preserve its canonical event id")) return false;
    const QByteArray previous = QByteArray::fromHex(event.value(QStringLiteral("prev_hash")).toString().toLatin1());
    if (!expect(previous.toHex() == deltaEvent.value(QStringLiteral("history_hash")).toString().toLatin1(),
                "first-reply event must follow the regular delta event")) return false;
    const QByteArray historyHash = QCryptographicHash::hash(previous + canonicalBytes,
                                                            QCryptographicHash::Sha256).left(21).toHex();
    if (!expect(historyHash == event.value(QStringLiteral("history_hash")).toString().toLatin1(),
                "first-reply fixture must continue the canonical event history")) return false;

    const QByteArray operationBytes = QByteArray::fromBase64(
        payload.value(QStringLiteral("delta")).toString().mid(6).toLatin1(), QByteArray::Base64UrlEncoding);
    if (!expect(payload.value(QStringLiteral("delta")).toString().startsWith(QStringLiteral("wdlt1:")) &&
                operationBytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)
                    == payload.value(QStringLiteral("delta")).toString().mid(6).toLatin1() &&
                operationBytes.startsWith("CTBO0003:"),
                "first-reply update must use the marker-capable operation format")) return false;
    auto markerOperation = Crdt::decode_operation(
        std::string(operationBytes.constData(), static_cast<std::size_t>(operationBytes.size())));
    if (!expect(markerOperation.ok(), "first-reply marker update must decode through the public API")) return false;

    const QString position = reply.value(QStringLiteral("anchor_position")).toString();
    if (!expect(position.startsWith(QStringLiteral("wpos2:")), "first reply must carry a typed marker position")) return false;
    const QByteArray tokenBytes = QByteArray::fromBase64(
        position.mid(6).toLatin1(), QByteArray::Base64UrlEncoding);
    if (!expect(tokenBytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)
                    == position.mid(6).toLatin1(),
                "first-reply position must use canonical unpadded base64url")) return false;
    const auto token = decode_position_as<TextMarker>(std::string(tokenBytes.constData(),
                                                                  static_cast<std::size_t>(tokenBytes.size())));
    if (!expect(token.ok(), "reply position must decode as a typed text marker")) return false;

    const PositionScope streamScope{
        event.value(QStringLiteral("conversation_id")).toString().toStdString(),
        payload.value(QStringLiteral("block_id")).toString().toStdString(), Primitive::text, 1};
    auto allocatorA = ProjectionAllocator::create(streamScope, "wave/legacy-body", 1);
    auto allocatorB = ProjectionAllocator::create(streamScope, "wave/legacy-body", 1);
    if (!expect(allocatorA.ok() && allocatorB.ok(), "reply replicas must use identical legacy stream scopes")) return false;
    auto replayA = CrdtEngine::create(allocatorA.value(), streamScope);
    auto replayB = CrdtEngine::create(allocatorB.value(), streamScope);
    if (!expect(replayA.ok() && replayB.ok(), "reply replicas must be constructible")) return false;
    for (auto *engine : {replayA.value().get(), replayB.value().get()}) {
        auto oldInsert = engine->try_insert(0, legacyPayload.value(QStringLiteral("body")).toString().toStdString());
        if (!expect(oldInsert.ok(), "reply replicas must project the old block.insert event")) return false;
        if (!expect(engine->apply_remote(deltaOperation.value()).kind() == ApplyOutcomeKind::applied,
                    "reply replicas must replay the accepted ordinary delta first")) return false;
        const auto before = engine->resolve(token.value());
        if (!expect(!before.ok() && before.error().code() == ErrorCode::awaiting_state,
                    "the first-reply address must await the event that creates its marker")) return false;
        if (!expect(engine->apply_remote(markerOperation.value()).kind() == ApplyOutcomeKind::applied,
                    "one first-reply event must install its marker update")) return false;
        const auto after = engine->resolve(token.value());
        if (!expect(after.ok() && after.value().byte_offset == 17,
                    "the event's stored token must resolve to its newly inserted marker")) return false;
    }
    return expect(replayA.value()->text() == "café codec probe" &&
                  replayB.value()->text() == replayA.value()->text(),
                  "both replicas must preserve the anchor body while adding the reply marker");
}

bool checkRetainedCtbo0002Archive()
{
    // Literal archive bytes retained from the upstream consumer contract.
    constexpr std::string_view inserted =
        R"archive(CTBO0002:{"t":"e","ts":["00000000000000000000000000000001","0000000000000002"],"v":{},"a":["0000000000000001","0000000000000002"],"did":["00000000000000000000000000000001","0000000000000002"],"r":[["0000000000000000","0000000000000000"]],"nt":["a"],"if":[{"o":["00000000000000000000000000000001","0000000000000001"],"k":{"p":[],"s":"0000000000000001","r":[]},"c":"a","n":"0000000000000001"}],"dr":[]})archive";
    constexpr std::string_view compensated =
        R"archive(CTBO0002:{"t":"u","ts":["00000000000000000000000000000001","0000000000000003"],"v":{"00000000000000000000000000000001":"0000000000000002"},"a":["0000000000000003","0000000000000001"],"c":[[["00000000000000000000000000000001","0000000000000001"],"0000000000000001"]]})archive";

    auto engine = makeEngine(10);
    if (!expect(bool(engine), "archive-reader engine must be constructible")) return false;
    auto operation = Crdt::decode_operation(inserted);
    if (!expect(operation.ok(), "literal CTBO/0002 insertion must decode")) return false;
    auto reencoded = Crdt::encode_operation(operation.value());
    if (!expect(reencoded.ok() && reencoded.value() == inserted,
                "retained CTBO/0002 insertion bytes must remain canonical")) return false;
    if (!expect(engine->apply_remote(operation.value()).kind() == ApplyOutcomeKind::applied &&
                engine->text() == "a", "literal CTBO/0002 must apply with its original text")) return false;
    auto attachment = engine->attachment_at(0, Affinity::left, ReferentSide::following);
    if (!expect(attachment.ok(), "archive reader must retain the inserted character identity")) return false;
    auto undo = Crdt::decode_operation(compensated);
    if (!expect(undo.ok(), "literal CTBO/0002 compensation must decode")) return false;
    if (!expect(engine->apply_remote(undo.value()).kind() == ApplyOutcomeKind::applied &&
                engine->text().empty(), "literal CTBO/0002 compensation must preserve its meaning")) return false;
    const auto detached = engine->resolve(attachment.value());
    if (!expect(!detached.ok() && detached.error().code() == ErrorCode::detached,
                "archive compensation must retain the original attachment semantics")) return false;

    std::string future(inserted);
    future.replace(4, 4, "000f");
    auto unsupported = Crdt::decode_operation(future);
    return expect(!unsupported.ok() && unsupported.error().code() == ErrorCode::unsupported_version,
                  "unknown operation version must fail with a typed refusal");
}

} // namespace

int main()
{
    if (!checkDeterministicLegacyEventTranslation()) return 1;
    if (!checkStrictAttachmentIsNotAVoidMarker()) return 1;
    if (!checkTypedMarkerSurvivesTextReplacementAndDetachesByIdentity()) return 1;
    if (!checkUnicodeCoordinatesAndOriginalTokenReplay()) return 1;
    if (!checkOperationCodecIsCandidateBoundEvidenceOnly()) return 1;
    if (!checkRetainedCtbo0002Archive()) return 1;
    if (!checkIndependentProtocolV2Replay()) return 1;
    if (!checkAtomicFirstReplyFixture()) return 1;
    std::cout << "Wave consumer probes passed against the installed collabtext candidate.\n";
    return 0;
}
