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

bool checkOldBodyReplayAndAcceptedReplacement()
{
    // Model two accepted whole-body Wave events by one host-produced operation
    // per event. Both fresh projections receive those same bytes. This tests
    // replay determinism for the library operation stream, not Wave's SQLite
    // event conversion, which T-406/T-407 still need to specify.
    auto producer = makeEngine(1);
    auto firstReplica = makeEngine(2);
    auto secondReplica = makeEngine(3);
    if (!expect(producer && firstReplica && secondReplica, "all engines must be constructible")) return false;

    auto insert = producer->try_insert(0, "legacy body");
    if (!expect(insert.ok(), "initial legacy body operation must be produced")) return false;
    auto firstWire = Crdt::encode_operation(insert.value());
    if (!expect(firstWire.ok(), "initial operation must encode through the installed public codec")) return false;
    auto firstDecoded = Crdt::decode_operation(firstWire.value());
    if (!expect(firstDecoded.ok(), "initial operation must decode through the installed public codec")) return false;

    for (auto *replica : {firstReplica.get(), secondReplica.get()}) {
        const auto outcome = replica->apply_remote(firstDecoded.value());
        if (!expect(outcome.kind() == ApplyOutcomeKind::applied,
                    "both replicas must apply the same accepted initial operation")) return false;
    }

    auto replacement = producer->try_replace(0, producer->length(), "replacement body");
    if (!expect(replacement.ok(), "host must be able to produce one coarse replacement transition")) return false;
    auto replacementWire = Crdt::encode_operation(replacement.value());
    if (!expect(replacementWire.ok(), "replacement transition must encode")) return false;
    auto replacementDecoded = Crdt::decode_operation(replacementWire.value());
    if (!expect(replacementDecoded.ok(), "replacement transition must decode")) return false;

    for (auto *replica : {firstReplica.get(), secondReplica.get()}) {
        const auto outcome = replica->apply_remote(replacementDecoded.value());
        if (!expect(outcome.kind() == ApplyOutcomeKind::applied,
                    "both replicas must apply the same accepted replacement transition")) return false;
    }

    return expect(firstReplica->text() == "replacement body" &&
                  secondReplica->text() == "replacement body" &&
                  firstReplica->text() == secondReplica->text(),
                  "fresh replicas must reconstruct the same visible body after old body plus replacement");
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
    if (!checkOldBodyReplayAndAcceptedReplacement()) return 1;
    if (!checkStrictAttachmentIsNotAVoidMarker()) return 1;
    if (!checkUnicodeCoordinatesAndOriginalTokenReplay()) return 1;
    if (!checkOperationCodecIsCandidateBoundEvidenceOnly()) return 1;
    std::cout << "Wave consumer probes passed against the installed collabtext candidate.\n";
    return 0;
}
