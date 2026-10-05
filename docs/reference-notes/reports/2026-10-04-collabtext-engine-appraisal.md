# Report — collabtext as the wave CRDT engine

**Date:** 2026-10-04 · **Author:** research pass for T-304 (early engine
evaluation) · **Subject tree:** `~/dev/collabtext` at `046d375` (`master`)

This is an external consumer's assessment, written for the `wave` project. It is
not authoritative about collabtext's intentions — only its own
`docs/` and code are. Where this report and collabtext's docs disagree, the
docs win.

**Read this alongside** `docs/adr/0004-crdt-engine-gated-not-chosen.md`, which
records what we decided as a result.

---

## 1. Headline

**The block model fits collabtext well. The engine underneath it is not ready
for us today, and the specific blocker is anchors** — which happens to be the
single feature our whole reply model depends on.

We are not switching to Yjs. We are proposing a named set of asks against
collabtext's already-planned roadmap. See
`../../handoff/2026-10-04-collabtext-devs-our-asks.md`.

## 2. What actually landed

`collabtext/CLAUDE.md` is **stale** — it describes the `OpStream` extraction as
in progress. It landed. Evidence:

- `include/collabtext/OpStream.h` exists;
- `StreamSync` implements it (`include/collabtext/StreamSync.h:26`);
- `docs/CRDT_TRANSPORT_SPEC.md` is written;
- seven opstream tests are registered at `libs/collabtext/CMakeLists.txt:120-126`.

Live work is the `docs/roadmap/2026-10-reliability/` track, not the OpStream
track.

## 3. Public API surface, as actually declared

All public headers are in `libs/collabtext/include/collabtext/`. Note that
`src/` is **also** on the public include path (`libs/collabtext/CMakeLists.txt:77`),
which is how the internal CRDT headers are reachable — and, importantly, why the
existing "public surface" tests do not prove the public headers are
self-sufficient.

### `CrdtEngine` — `include/collabtext/CrdtEngine.h`

The only wrapper over `Buffer`. A thin pImpl.

```cpp
namespace CollabText {
explicit CrdtEngine(uint16_t replica_id = 0);
void insert(int position, const std::string &text);   // UTF-16 code-unit offsets
void remove(int position, int length);
std::string text() const;
int length() const;
bool undo();  bool redo();
using ChangeCallback = std::function<void()>;
void setOnChange(ChangeCallback cb);
using LocalOpCallback = std::function<void(const Crdt::Operation &)>;
void setOnLocalOp(LocalOpCallback cb);
bool applyRemoteOp(const Crdt::Operation &op);
}
```

**No anchor API. No `edits_since`. No `collect_garbage`/`compact`. No
`version()`. No multi-range edit.**

### `Buffer` — `src/crdt/Buffer.h`, namespace `CollabText::Crdt`

```cpp
Operation apply_local_edit(const std::vector<std::pair<uint32_t,uint32_t>> &ranges,
                           const std::vector<std::string> &new_text);
void apply_ops(const std::vector<Operation> &ops);
std::vector<TextEdit> edits_since(const Global &since) const;
std::optional<Operation> undo();  std::optional<Operation> redo();
size_t undo_depth() const;  bool coalesce_last_undo();
std::string text() const;  uint32_t visible_length() const;
const Global &version() const;  uint16_t replica_id() const;
Anchor anchor_at(uint32_t byte_offset, Bias bias = Bias::Left) const;
uint32_t resolve_anchor(const Anchor&) const;
int compare_anchors(const Anchor&, const Anchor&) const;
size_t collect_garbage();  size_t compact(const Global &watermark);
size_t fragment_count() const;  size_t tombstone_count() const;
std::vector<Fragment> fragments() const;   // "For testing"
```

### `IdList` — `src/crdt/IdList.h`

**No public wrapper exists anywhere.**

```cpp
IdListOperation insert_after(const Anchor &after, uint64_t id);   // asserts if anchor missing
IdListOperation remove_at(const Anchor &target);
void apply_ops(const std::vector<IdListOperation>&);
bool apply_remote_op(const IdListOperation&);
std::optional<IdListOperation> undo(); redo(); bool coalesce_last_undo();
std::vector<uint64_t> ids() const;  uint32_t size() const;
Anchor anchor_of(uint64_t id, Bias = Left) const;      // Anchor::max() if not found
Anchor anchor_at_index(uint32_t index, Bias = Left) const;
uint32_t resolve_anchor(const Anchor&) const;
int compare_anchors(const Anchor&, const Anchor&) const;
size_t collect_garbage();  size_t compact(const Global &watermark);
void set_on_change(std::function<void()>);  void set_on_local_op(...);
void local_clear() noexcept;
```

### `OpStream` — `include/collabtext/OpStream.h`

Four methods. This is the transport seam, and it is a good one.

```cpp
namespace CollabText {
virtual void push(const std::string& stream_name, const std::string& payload) = 0;
virtual void set_on_inbound(std::function<void(const std::string& stream_name,
                            uint16_t producer_replica_id, const std::string& payload)>) = 0;
virtual uint64_t lowest_peer_acked_lamport() const = 0;
virtual void set_on_ack_update(std::function<void(uint64_t new_fence)>) = 0;
}
```

### Serialisation contract

`include/collabtext/Operations.h` + `IdListOperations.h` + `Serialization.h`.
Stable: `op_lamport`, `idlist_op_lamport`, `Lamport::counter()`,
`Lamport::replica_id`, and six encode/decode free functions.

Everything else is **evolution-reserved**, *including `Anchor`, `Locator` and
`Global` field layout* (`Operations.h:27-35`). There are no public constructors
for ops.

### Not usable

- **`CollabDocument`** (`include/collabtext/CollabDocument.h`) is a stub.
  `updateReady(const QByteArray&)` is declared but never emitted; `syncEngineToQt()`
  is private and only called from undo/redo; remote ops never reach the
  `QTextDocument`.
- **`Signing.h`** is a total stub: `generate_keypair()` returns `nullopt`,
  `sign_profile()` returns `""`, `verify_profile()` returns `true` — it trusts
  everything. Attribution support is `IdentityStore` (local config) +
  `IdentityProjector` (file LWW), nothing more.

## 4. Block model viability

Our model is an `IdList` of block ids plus one `Buffer` per block. The engine's
own spec anticipates this composition:

> "**Why opaque ids?** The `uint64` value is entirely application-owned. […] A
> block editor might store document-node IDs" — `CRDT_IDLIST_SPEC.md:34-38`
>
> "**Nested CRDTs** — IdList is not a container of Buffers. Composition
> (`IdList` of block IDs + one `Buffer` per block) is the application's
> responsibility." — `CRDT_IDLIST_SPEC.md:578-580`

| Requirement | Support | Evidence |
|---|---|---|
| Ordered block sequence as a first-class CRDT list | **Native** | `IdList::insert_after/remove_at/ids/anchor_at_index`; fractional `Locator` ordering with `(locator, origin)` tiebreak. No native *move* — express as remove+insert |
| Stable client-generatable block id | **Native but constrained** | `uint64_t id` is application-owned. But `IdListRemoveOp` targets `target_origin` (a Lamport), not your id, so deletion needs an `anchor_of(id)` round-trip first. `anchor_of` returns `Anchor::max()` on a miss, which then trips `assert(found && "insert_after: anchor not found")` at `IdList.cpp:40` — **compiled out under `NDEBUG`, i.e. undefined behaviour in release** |
| Independently editable block bodies | **Native** | N × `CrdtEngine`, one op stream each (`"buffer:block:<id>"`) |
| **Inline formatting spans** | **Absent. Zero support.** | `Fragment` is `{origin, locator, byte_length, length, deletions, visible, std::string text}` — `src/crdt/Fragment.h:114-124`. No attribute or markup layer anywhere in `src/crdt/` |
| Anchor surviving edits elsewhere | **Primitive exists; semantics broken** | §5 |
| Within-block positioning | **Broken** | §5 |
| Reversible deletion | **Native** | Tombstones + `UndoMap` parity; `collect_garbage()`/`compact()` |
| Per-user attribution | **Derivable, not native** | `EditOperation::timestamp.replica_id` gives last-editor; contributors = fold over our own event log. But `Identity` has no `replica_id` field (`include/collabtext/Identity.h:17-25`) and there is no durable replica_id→identity map |

Also: **`replica_id` is `uint16_t` everywhere.** Hard ceiling of 65536 sessions.

## 5. Anchors — the load-bearing finding

### The primitive is exactly right

`src/crdt/Anchor.h:21-40`:

```cpp
struct Anchor {
    uint16_t replica_id = 0;   ///< Replica that created the character
    uint32_t char_value = 0;   ///< Lamport sequence value of the character
    Bias bias = Bias::Left;    ///< Left or Right bias
};
```

> "An Anchor identifies a position by the Lamport timestamp of a specific
> character. Unlike byte offsets, Anchors do not change when text is inserted or
> deleted elsewhere in the document." — `Anchor.h:13-15`

This is a Lamport-based relative position — structurally the same idea as Yjs
`RelativePosition`, and it is trivially serialisable. `app/collabedit/ChatMessage.cpp:180-186`
already round-trips one as `{"r":<rid>,"v":<char_value>,"b":"left"|"right"}`, and
`Comment.cpp:164-184` has `parse_anchor_object()`.

**This is precisely the property we need and Wave lacked.** Wave anchored by
integer offset plus version and needed a server round-trip to re-anchor;
collabtext's Anchor resolves locally and offline. The *design* beats what we are
replacing.

### Three blockers

**(a) Not on the public surface.** `CrdtEngine` exposes no `anchor_at` /
`resolve_anchor`. Reaching them means `#include <crdt/Buffer.h>` and using
`Buffer` directly, abandoning the pImpl wrapper — and `Operations.h:31-32`
explicitly reserves `Anchor`'s layout as evolution-reserved, i.e. **not stable
across `schema_version` bumps**. Storing Anchors in an external canonical event
log means binding to a type its own header says will change.

**(b) `Bias` is stored and then ignored.** `Buffer::resolve_anchor`
(`Buffer.cpp:367-393`) matches `char_value` and returns `accumulated + byte_off`.
The `bias` field is never read. `Buffer::anchor_at` (`Buffer.cpp:347-365`) writes
it; nothing consumes it.

Reproduce: text `"ab"`, anchor at offset 1 with `Bias::Left` and again with
`Bias::Right`, insert `"X"` at 1 → in `"aXb"` **both resolve to 2**. Documented
behaviour is left→1, right→2. Root cause of the escape: all 19 tests in
`tests/tst_anchor.cpp` use `Bias::Left`, so `Bias::Right` has zero coverage.
Recorded as finding **F7** in `docs/2026-10-03-library-evaluation.md:215-226`.

**(c) Unresolved anchors silently jump to end-of-document.** `resolve_anchor`
initialises `result = visible_length()` and returns it if no fragment matches
(`Buffer.cpp:371, 392`); `IdList::resolve_anchor` does the same with `size()`
(`IdList.cpp:283, 295`). Once GC removes the referenced tombstone, an anchor
**silently relocates to the end**. No error, no signal. For Wave's inline replies
that is silent data corruption.

### Performance

`anchor_at`/`resolve_anchor` are O(n) full tree walks (`Buffer.cpp:352`,
`IdList.cpp:252`) despite `SumTree` supporting O(log n) seeks — `VisibleIndex`,
`LocatorDim`, `FragmentOrderDim` all exist in `src/crdt/Fragment.h:44-100` and
`IdList.h:44-50`, and the anchor paths do not use them. Also
`anchor_at(offset == length)` returns `Anchor::max()`.

## 6. Undo — already the right shape

`Buffer::undo()` (`Buffer.cpp:1471-1502`) emits an `UndoOperation{timestamp,
version, counts}` carrying the new absolute parity per affected edit id.
`UndoMap::is_undone` is `undo_count(id) % 2 == 1` (`UndoMap.cpp:35-37`).
Remotes apply via `apply_remote_undo` (`Buffer.cpp:1349-1368`). The undo stack is
pushed only by `apply_local_edit`, so **you undo only your own edits but everyone
sees the effect** — selective undo.

Our rule is that user undo must be append-only — a compensating event, never a
log rewind. **That is already the engine's model.** The undo op *is* the
compensating event. `IdList` mirrors it.

`coalesce_last_undo()` is purely local, produces no op, and is the Ctrl-Z
grouping hook.

## 7. Wire format

Hand-rolled single-line JSON, no library (`src/crdt/Serialization.cpp:1`:
"fixed schema, no general-purpose library needed").

```
{"t":"e","ts":[rid,val],"v":[...],"did":[rid,val],"r":[[s,e],...],"nt":["...",...],
 "if":[{"o":..,"l":[..],"c":"..","n":..}],"dr":[[rid,start,count]],"sr":[...]}
```

IdList ops: `"t":"il-i"` / `"il-r"` / `"il-u"`.

**There is no `schema_version` on the op wire.** `schema_version` appears only in
`SidecarManifest.h:10`, `StreamSync.cpp:313` (acks) and
`app/collabedit/Document.cpp:227` — it gates the sidecar manifest, not the op
payload. So `Serialization.h`'s claim that `decode_*` returns `nullopt` "on
schema mismatch" **is not implemented for ops**; there is no version field to
mismatch on. The only forward-compat mechanism is that the parser skips unknown
keys and returns `nullopt` on an unknown `"t"` tag.

`decode_operation` is also **not a validator** (F10,
`docs/2026-10-03-library-evaluation.md:249-260`): it accepts `{"t":"e"}` with no
required fields, accepts trailing garbage, does not combine surrogate pairs in
`\u` escapes, and does not validate fragment length against content.

## 8. Build integration

Target: `add_library(collabtext STATIC ...)` with alias
`CollabText::CollabText` (`libs/collabtext/CMakeLists.txt:25,73`).

**Consumption is `add_subdirectory` only.** No `install()`, no `export()`, no
config package, no `find_package`. No `COLLABTEXT_SOURCE_DIR` convention.

For a sibling checkout the workable incantation is:

```cmake
add_subdirectory(../collabtext/libs/collabtext ${CMAKE_BINARY_DIR}/collabtext)
target_link_libraries(wavecore PRIVATE CollabText::CollabText)
```

Point at `libs/collabtext`, **not** the repo root — the root `CMakeLists.txt:12-14`
does `add_subdirectory(libs/collabtext)` *and* `add_subdirectory(app)`, dragging
in the deferred Qt widget apps.

Five frictions, all confirmed:

1. `libs/collabtext/CMakeLists.txt:1-2` calls `cmake_minimum_required()` and
   `project()` again inside our subdirectory.
2. `find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Test)` (line 6) and
   `target_link_libraries(... PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)`
   (line 80) — our client inherits a hard dependency on Qt Widgets **and Qt Test**,
   and QtTest gets linked into our release binary.
3. `src/` is a **PUBLIC** include directory (line 77).
4. zstd is mandatory at configure time (lines 8-23).
5. Windows is unvalidated — `gmtime_r()` is POSIX; the mandatory benchmark uses
   `unistd.h` and `/proc`.

Verified building clean standalone with GCC 16.2.1, Qt 6.11.2, system zstd,
Release → `Built target collabtext`. **Qt 6.11 compatibility confirmed.**

## 9. The `roadmap/reliability-v2` branch

> **Corrected 2026-10-04, after the maintainers replied.** The table below
> overstates what the branch delivers. Their words: *"V03 contains unsafe GC by
> making it inert; P03 adds the correct coverage intersection; P04/P05 provide
> strict-reader and semantic-validation **foundations**. These tasks do not yet
> amount to a complete codec, save, or reclamation guarantee."* So "complete" below
> means "this specific defect is addressed", not "this area is finished". They also
> added `IdList::try_anchor_of` with a typed miss and made the assertion path
> checked under P05 — the UB I flagged in §4 is fixed on the branch. Read the
> statuses as narrow, not as green.

An initial read suggested findings F1–F7 were unfixed. **That was incomplete.**
`roadmap/reliability-v2` is **34 commits ahead of `master`, 0 behind**, based
exactly on `046d375` — our HEAD. Cross-checking
`docs/roadmap/2026-10-reliability/TASKS.json` on that branch:

| Finding | Task on branch | Status |
|---|---|---|
| F1 redo destroyed by GC | V03 "Disable unsafe physical reclamation until a certificate exists" | **complete** |
| F2 undo/GC divergence | V03 | **complete** |
| F3 broken `Global::meet()` watermark | V03 (reclamation deferred to G-series) | **complete** |
| F8 concurrent-paste interleave | P03 "Separate coverage intersection from summary aggregation" | **complete** |
| F10 weak validation | P04 strict JSON/UTF, P05 semantic validation before mutation | **complete** |
| F4/F5/F6 durability | V07 crash harnesses **added**, but the L-series that fixes them | **not_started** |
| F7 anchors | S04 "Define and implement stable boundary anchors" | **not_started** |
| F7 anchor validity through GC | S05 "Specify retained anchors and historical delta validity" | **not_started** |
| packaging / header boundary | A01, A02 | **not_started** |
| Qt adapter | A03 | **not_started** |

Still entirely unstarted: **L01–L08** (durable filesystem primitives, recoverable
segment writes, gap-aware reads, full-replay recovery, persisted undo policy —
i.e. close-and-reopen, which is table stakes for a conversation log),
**S04/S05** (anchors), **A01–A08** (packaging, public headers, Qt adapter),
**G01–G08** (reclamation certificates). `P06a` (identity migration) is in
progress; P06b, P07, P08 not started.

**So: the codec and GC-safety findings are addressed in unreleased work.
The anchor findings and the durability and packaging findings are not addressed
anywhere yet.** And `master`, which is what a consumer gets today, has all of
them.

## 10. Honest assessment

**The fit is real.** The primitives are the right two and the composition is
exactly what the engine's own spec tells a consumer to build. `IdList` gives
fractional-index block ordering with tombstones; one `Buffer` per block gives
independent bodies; undo is already a distributed append-only compensating op,
which is precisely our invariant; structure stays separate from content by
construction rather than by discipline. `OpStream`'s four-method boundary lets us
swap transports underneath. For an event-log-centric model this is a better fit
than Yjs.

**The gaps, in priority order:**

1. **Anchors are the load-bearing feature and they are broken.** Bias is ignored,
   GC silently relocates unresolved anchors to end-of-document, `CrdtEngine`
   exposes none of it, and `Anchor` is contractually unstable. We cannot put an
   `Anchor` in a canonical event log today. S04/S05 are the right tasks and are
   unstarted.
2. **No formatting layer.** Not a gap to bridge — a missing feature. Wave blocks
   are paragraphs with bold/italic/links; `Fragment` is a plain `std::string`.
   Yjs's `YText.format()` is solved there; here it is a from-scratch delta-markup
   layer over a character CRDT, with all the interleaving hazards that invites.
3. **Durability is not started.** F5 — persisted read cursors outlive the state
   they cover — is fatal for a conversation log, and collabtext's own Milestone-1
   gate ("a document can be edited offline, saved, closed, reopened,
   crashed/restarted") is not yet true.
4. **Packaging is Milestone-3 work.** No install/export, forced QtTest/Widgets,
   public `src/`.
5. **F8 will bite our UX even when fixed.** Concurrent pastes interleaving
   character-by-character is convergent and wrong for prose; in a wave, where
   people paste paragraphs into a shared document, that is the common case.
6. **`CollabDocument` and `Signing` are stubs.** Do not build on either.

**Recommendation: do not choose Yjs — choose collabtext provisionally and gate
it.** Yjs solves formatting and anchor semantics today but brings FFI, a
JS/Rust toolchain, and a second event-log-shaped model to bridge; it does not
fix our actual hard problems. collabtext is the right architecture.

Concretely, stage 4 should not be "swap in collabtext". It should be:

- **Write the `Document` interface against our spec, not against `Buffer`.**
  Expose `anchor_at`/`resolve_anchor` returning *our* opaque position type, and
  adapt `Crdt::Anchor` to it behind that seam. Then F7 is a bug in an adapter we
  own, not data corruption in our event log.
- **Run the evaluator's probes as the stage-4 gate.**
  `docs/reports/2026-10-03-evaluation-artifacts/probes.cpp` is a ready-made
  harness and F1/F2/F4/F5/F6/F7/F10 all reproduce deterministically in tiny
  histories.
- **Never call `collect_garbage()` or `compact()`.** F1/F2/F3 mean there is no
  safe reclamation policy today, and `lowest_peer_acked_lamport()` is not one
  (`evaluation.md:95-105`: acks recorded after decode not after durable commit,
  keyed by producer not by stream, IdList payloads unaccounted).
- **Treat `Anchor`, `Locator` and `Global` as unstable.** They are declared
  evolution-reserved. Anything we persists must be our own encoding, versioned
  by us.
- **Budget for the formatting layer.** Largest single piece of stage-4 work, and
  the reason to keep the `Document` seam honest.

## 11. Uncertainty we are flagging rather than papering over

This report was written against `master` `046d375`. A branch exists that
addresses part of it (§9). Before treating any of §9 as final, re-check
`git log roadmap/reliability-v2 --oneline` and the branch's `TASKS.json` — the
branch is not merged, may move, and per its own task list has 60+ tasks
outstanding.