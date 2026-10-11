// SPDX-License-Identifier: GPL-3.0-or-later
// Wave-owned consumer probe. Build against a relocated installed package:
// cmake -S tests/collabtext-adoption -B /tmp/wave-ct-probe \
//   -DCMAKE_PREFIX_PATH=/path/to/relocated-prefix
// cmake --build /tmp/wave-ct-probe -j 10 && ctest --test-dir /tmp/wave-ct-probe --output-on-failure

#include <collabtext/Anchor.h>
#include <collabtext/CrdtEngine.h>
#include <collabtext/Serialization.h>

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
    // For this synthetic trace, actor ids 1 and 2 stand in for domain-separated
    // ids derived from two distinct Wave event ids. Each projector independently
    // translates the same body event with the same event-derived allocator.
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

    // A fresh translator for the replacement event replays the canonical prefix,
    // then uses that event's distinct deterministic producer identity. This is
    // the proposed Wave projection method, not a claim that Wave's production
    // EventStore already invokes it.
    auto firstReplaceProjector = makeEngine(2);
    auto secondReplaceProjector = makeEngine(2);
    auto firstConsumer = makeEngine(3);
    auto secondConsumer = makeEngine(4);
    if (!expect(firstReplaceProjector && secondReplaceProjector && firstConsumer && secondConsumer,
                "replacement projectors and fresh consumers must be constructible")) return false;

    for (auto *engine : {firstReplaceProjector.get(), secondReplaceProjector.get(),
                         firstConsumer.get(), secondConsumer.get()}) {
        const auto outcome = engine->apply_remote(firstInsert.value());
        if (!expect(outcome.kind() == ApplyOutcomeKind::applied,
                    "each fresh engine must replay the exact create-event operation")) return false;
    }

    auto firstReplacement = firstReplaceProjector->try_replace(
        0, firstReplaceProjector->length(), "replacement body");
    auto secondReplacement = secondReplaceProjector->try_replace(
        0, secondReplaceProjector->length(), "replacement body");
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
                  "independent legacy-event translation must reconstruct identical visible bodies");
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

} // namespace

int main()
{
    if (!checkDeterministicLegacyEventTranslation()) return 1;
    if (!checkStrictAttachmentIsNotAVoidMarker()) return 1;
    if (!checkUnicodeCoordinatesAndOriginalTokenReplay()) return 1;
    if (!checkOperationCodecIsCandidateBoundEvidenceOnly()) return 1;
    std::cout << "Wave consumer probes passed against the installed collabtext candidate.\n";
    return 0;
}
