// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Event.h"
#include "wave/Operation.h"
#include "wave/Position.h"
#include "wave/Types.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

/// **CE-1, the canonical event encoding.** This is the cross-implementation
/// obligation, so it is written out here rather than left to whatever this
/// implementation happens to do. Two implementations of Wave 0.1 that agree on
/// this file's rules produce byte-identical `event_id`s and byte-identical
/// history hashes, and therefore dedupe each other's batches (§7.1) and verify
/// each other's history (§9.1). Two that do not agree will diverge silently,
/// which §1.2a calls out as the failure this encoding exists to prevent.
///
/// ## What the canonical bytes are
///
/// One UTF-8 JSON object, no BOM, containing **exactly** these eight members:
///
/// ```text
/// actor, conversation_id, occurred_at, origin_host, payload, recorded_at, seq, type
/// ```
///
/// `event_id`, `prev_hash` and `history_hash` are **not** in it. All three are
/// derived from these bytes, so including any of them would mean a value
/// containing its own hash. The rule that generates the list is one sentence:
/// **the canonical bytes are every column of `event` except the three derived
/// ones.** That rule is checkable against the schema by eye, which a list of
/// special cases is not.
///
/// ## The rules, in full
///
/// 1. **Member order is ascending UTF-16 code-unit order** of the member name
///    (RFC 8785 §3.2.3). For this member set that is the order listed above.
/// 2. **No whitespace** outside string literals: no spaces after `:` or `,`, no
///    indentation, no trailing newline.
/// 3. **Strings** follow RFC 8785 §3.2.2.2: `"` → `\"`, `\` → `\\`, U+0008 →
///    `\b`, U+0009 → `\t`, U+000A → `\n`, U+000C → `\f`, U+000D → `\r`, any other
///    code point below U+0020 → `\u00xx` with **lowercase** hex digits, and every
///    other code point emitted as **raw UTF-8, unescaped**. In particular `/` is
///    never escaped and no non-ASCII character ever becomes a `\uXXXX` escape —
///    those two rules are where most hand-rolled canonical JSON diverges.
/// 4. **Numbers are 64-bit signed integers**, written as decimal with no sign for
///    non-negatives, no leading zeros (a lone `0` for zero), no exponent, no
///    fraction, no `-0`. RFC 8785 defers number formatting to ECMAScript, which
///    switches to exponent notation at 10^21; this encoding forbids that
///    outright, which is why the integer restriction is part of the rule rather
///    than an accident. **No event field is ever a non-integer** — a payload
///    needing one is a payload this protocol cannot represent (§4.5.3).
/// 5. **Booleans** are `true`/`false`. An absent optional field is `null`, never
///    omitted, so that a decoder can tell "absent" from "not in the schema" and
///    reject the latter (§4.0: unknown fields are rejected, not ignored).
/// 6. **Payloads** are themselves canonical JSON with exactly the fields §4 lists
///    for their type, in the same ascending order. One field per payload is a
///    structural one-of — a position intent is `{before}`, `{after}` or `{end}`,
///    never all three — and for those exactly one member is present.
///
///    **A field whose value is a JSON number is never read as a string, a
///    boolean or a null.** `{"title":42}`, `{"deleted":"true"}` and
///    `{"parent_thread_id":7}` are all rejected, because a decoder that coerces
///    them is a decoder that has silently turned one implementation's value into
///    another's. Same rule in the other direction for integers: a value with a
///    fraction or an exponent is not an integer and is rejected.
///
/// 6a. **`position` may be `null`, and a null `position` means the end of the
///    target thread** — the same thing `{"end":true}` means. §4.5 requires the
///    field to be present and does not say what a null one means, so this
///    implementation fixes it: a plain "say something" submission is an append,
///    and making it spell `{"end":true}` would be a rule no operation in §4
///    states. `null` and `{"end":true}` encode differently and decode to the
///    same placement, and both re-encode to themselves, so a log written by
///    either spelling round-trips.
/// 7. **`origin_host` is the `@host` part of `conversation_id`,** verbatim.
///    §1.1 fixes the host at creation and §1 says there is exactly one
///    authoritative host per conversation at every stage, so at stage 7 it names
///    the same host. Deriving it rather than storing a second copy means a
///    conversation can never be re-hosted by writing to a column.
/// 8. **`event_id`** is the lowercase hex of the **first 16 bytes** of
///    `SHA256(canonical bytes)` — 128 bits, 32 hex characters (§1.1).
/// 9. **The chain** is `H(0)` = 21 zero bytes, `H(n)` =
///    `SHA256(H(n-1) ‖ canonical bytes of event n)`, truncated to the **first 21
///    bytes** (§9.1). `prev_hash` is `H(n-1)` and is NULL only at `seq == 1`.
///
/// ## What this buys
///
/// Because the bytes are canonical, `event_id` is a *content* hash (§1.1) and a
/// resend is recognisable as a resend; because the chain covers the same bytes,
/// a tampered payload, actor, timestamp, type or origin breaks verification at
/// exactly the right `seq`; and because no resolved order key is ever among the
/// eight members, the log records intent and only intent (§1.2a) — the property
/// replay determinism rests on.
namespace Wave
{
namespace Canonical
{

/// The eight canonical bytes of `event`, per the rules above.
///
/// `event.id`, `event.historyHash` and `event.prevHash` are ignored on input:
/// they are derived *from* the result, and feeding them back in would let an
/// event claim a hash it does not have.
QByteArray eventBytes(const Event &event);

/// The canonical payload bytes of one operation, per §4's schema for its type.
QByteArray payloadBytes(const Operation &operation);

/// §4.5.3's block attributes as canonical JSON, and back. The projection's
/// `block.attrs` column stores exactly these bytes, so a rebuild reproduces them
/// byte-for-byte instead of re-serialising a QMap in whatever order it feels like.
QByteArray attrsJson(const BlockAttrs &attrs);
std::optional<BlockAttrs> attrsFromJson(const QByteArray &json);

/// The §4 wire name of an operation type, and its inverse. The names in §4's
/// table, verbatim — not derived from the enum, because a derived name is a name
/// no spec ever agreed to.
QString operationTypeId(OperationType type);
bool operationTypeFromId(const QString &id, OperationType *out);

/// Decodes canonical payload bytes under a known type. Empty optional on **any**
/// violation — an unknown member, a missing required member, an unregistered
/// `body_format`, an unrecognised `attrs.kind`, a position intent with two
/// members — because §4.0 requires unknown fields to be rejected rather than
/// ignored and a decoder that ignores one is how two implementations diverge.
std::optional<Operation> decodePayload(OperationType type, const QByteArray &json);

/// §1.1: `sha256(eventBytes)[:16]`, lowercase hex.
EventId eventId(const Event &event);

/// §9.1: `SHA256(prev ‖ canonical bytes)[0..21]`.
HistoryHash chainHash(const HistoryHash &previous, const QByteArray &canonicalEventBytes);

/// §9.1: `H(0)`, 21 zero bytes.
HistoryHash genesisHash();

/// §1.1 and §4.5.1: `"t:" + first 16 hex of sha256(anchor_block_id)`.
///
/// Derived, never assigned, and never parsed by anything: two replies to the
/// same block share a thread, and that is the whole meaning of the value. The
/// derivation is over the **UTF-8 bytes of the block id as written**, so two
/// implementations agree without agreeing on a UUID parser first.
ThreadId threadIdForAnchor(const BlockId &anchor);

/// `"t:" + first 16 hex of sha256(canonical bytes)`, truncated to 32 hex chars.
///
/// §7.1 calls a `batch_id` a *content hash of the sorted operation set*, so the
/// operations are sorted by their `(type name, canonical payload bytes)` before
/// hashing. Two consequences, both intended: a batch retried after being
/// reassembled in a different order is recognised as the same batch, and two
/// batches that differ only in the order of the same set of operations are the
/// same batch — which is what "set" means in the sentence, and which is safe
/// because §7.1's commit is atomic, so order within a batch cannot produce a
/// different committed history. It does mean order-*sensitive* operations inside
/// one batch need care: `block.insert {after: X}` where `X` is created earlier in
/// the same batch relies on §7.1's per-operation validation seeing its
/// predecessor, which `HostValidator` arranges.
///
/// This is deliberately **not** `OperationBatch::batchId`, which hashes a
/// QDataStream rendering. That one is process-local and provisional; a batch id
/// that reaches the log has to be recomputable by a second implementation.
QString batchId(const ConversationId &conversation, const QList<Operation> &operations);

// ---------------------------------------------------------------------------
// The JSON primitives the rules above are written in terms of. Exposed because
// a second implementation is expected to check its output against these, and a
// primitive that can only be reached indirectly cannot be checked.
// ---------------------------------------------------------------------------

/// Rule 3. Emits the surrounding quotes as well as the escaped body.
QByteArray jsonString(const QString &value);

/// Rule 4.
QByteArray jsonInteger(qint64 value);

/// Assembles a canonical JSON object from members already in ascending member
/// order. Asserts the order rather than sorting it, so a mistake is a crash in a
/// debug build and not a divergent hash in production: the schema of each
/// payload is small enough to read, and a silently reordered member list is
/// exactly the class of bug CE-1 exists to prevent.
QByteArray jsonObject(const QList<QPair<QByteArray, QByteArray>> &orderedMembers);

// ---------------------------------------------------------------------------
// Identifier well-formedness (§1.1, §7.1 "malformed identifier" is a rejection)
// ---------------------------------------------------------------------------

/// `<32 lowercase hex>@<host>` with a non-empty host.
bool isWellFormed(const ConversationId &id);

/// Canonical hyphenated UUIDv4: 8-4-4-4-12 lowercase hex, version nibble `4`,
/// variant nibble one of `8 9 a b`.
bool isWellFormed(const BlockId &id);

/// `<username>@<host>`, both parts non-empty, exactly one `@`.
bool isWellFormed(const Actor &actor);

/// A provider domain. The spec never defines this grammar; see the note on
/// `HostValidator`.
bool isWellFormed(const Host &host);

} // namespace Canonical
} // namespace Wave