# T74 implementation plan: uploaded bytes are shared by their identity

> **Status**: proposal - not adopted, no code changed. Replaces nothing; it is the plan backlog `T74` asks for.
> **Last verified**: 2026-12-03 (the defect and every file named here were read at this revision).
> **Scope**: the vk backend's uploaded stream memory (`ContentCaches`), the internal `FrameHead` binding it feeds,
> and the design/backlog pages that state the rule. It does not change the SDK, the `RenderBackend` seam or the ABI.
> **Sources**: `src/plugins/gfx_backend_vk/src/internal/ContentCaches.cpp` (`fillStreams`, `ensureGeometry`,
> `detachStaleStreams`, `ensureInstanceStream`, `releaseStreams`, `sweepUnheldStreams`, `releaseLater`),
> `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/ContentCaches.hpp` (`VertexStream`, `IndexStream`,
> `InstanceStream`, `GeometryEntry`), `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/FrameHead.hpp`
> (`DrawPlan`), `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp` (the binds), `src/base/core/sdk/vine/Buffer.hpp`
> (`BufferSlice`), `src/viz/graphics/src/FpsOverlay.cpp`, `tests/test_vk/ResidencyTest.cpp`.
> **Backlog**: `../backlog/graphics.md` (`T74`; also `T67`, `T69`, `N11`).

## 1. Overview

### 1.1 Problem and Background

`T74`: a geometry's `bumpRevision()` (a new shape) makes the backend upload **every** channel again, although only one
`Buffer` changed. Measured chain:

1. `Geometry::description()` caches one immutable `GeometryDescription` **per revision**
   (`src/viz/graphics/src/Geometry.cpp:426`), so a shape edit is a new object with a new address.
2. `ContentCaches` keys its geometry table by that address (`ContentCaches.cpp:202`) and a `GeometryEntry` **owns its
   own copy of every channel and of every primitive's indices** (`VertexStream` / `IndexStream`).
3. A new key therefore means a fresh entry whose `fillStreams` uploads all channels and all index spans again - even
   the ones whose `Buffer` object and revision are unchanged.
4. `detachStaleStreams` handles the *other* invalidation (a `Buffer::setRevision` byte edit) but only **inside one
   entry**: there is no memory that "these bytes at this revision are already uploaded" across entries.

The design already names the missing rule: `graphics-content-lifecycle.md` 2.5 / F9 and `vk-backend.md` F9 say the
**`StreamKey` sharing** ("one upload per buffer, shared by the geometries that read it") is not implemented in this
backend. Three spellings of "uploaded bytes" live in one file today: per-channel vertex streams, per-primitive index
streams, and a separately keyed `InstanceStream` table - the last of which is already keyed exactly like a stream
(buffer + revision) and therefore already *is* the intended shape.

Cost: `FpsOverlay::writePattern` (the in-tree host) replaces the positions buffer and bumps the revision every time the
integer FPS changes. From `FpsOverlay.cpp`'s `kSegmentCount = 21`, `kVerticesPerBar = 24`, `kIndicesPerBar = 36`: the
positions buffer is 21x24x12 = 6048 B, the normals are 6048 B, the indices 21x36x4 = 3024 B - one rate change uploads
all 15120 B, where only the 6048 B positions changed. On lavapipe that is a memcpy; on a discrete GPU (once `T67` moves
streams to device-local staging) it is per-change PCIe bandwidth, and every extra byte also extends the frame head's one
hold of the device-wide cache lock (`T17`).

### 1.2 Goals

1. **One upload per `Buffer` revision**, shared by every reader of it, so a shape edit uploads only the buffers whose
   identity actually changed (the FPS readout: 1 upload of 6048 B instead of 3 uploads of 15120 B).
2. **One concept, one table, one upload path**: vertex channels, index spans and instance transforms all read uploaded
   bytes; the table that owns them must be one, and the path that creates them must be one (`G1` / `G6`).
3. Keep every rule the backend already promises: an entry holds its key (`N11`), residency ends by holdings at the
   frame boundary, an announced release is forgotten now and its objects park on the watermark, and nothing a frame
   resolved is destroyed under it.
4. Leave one seam for `T67`: the function that decides *where* the bytes live (host-visible today, device-local with a
   staging copy later) must be one call the table's creation goes through.

### 1.3 Non-goals

- No SDK change, no seam change, no `VN_RENDER_BACKEND_ABI_VERSION` bump: `FrameHead` and `ContentCaches` are
  plugin-internal (`src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/`).
- No change to `Buffer`'s single-writer contract (ADR-2026-11-26): bytes are read where they are, once, at build time.
- No cross-device or cross-session sharing; the table is one `ContentCaches`, which is one device.
- No descriptor-set or pipeline caching change (`T69`), and no residency-policy change (pinned-by-content, ADR-2026-11-10).

### 1.4 Conclusion

Move the ownership of uploaded bytes from "the geometry entry" to "the `Buffer` revision they came from": one
`StreamEntry` per `(source, revision)`, held by every reader, swept by holdings. The geometry entry keeps only what the
*reader* decides - location, components, bind offset, index span - and the instance table disappears into the same
table. A shape edit then uploads exactly the buffers whose identity changed, and a future per-view read cannot create a
second upload path because there is only one table left to add it to.

## 2. Design Points

### 2.1 The unit of residency is the uploaded bytes of one `Buffer` revision (`G1`, `G4`)

- **What it is**: `StreamKey = { const void* source; std::uint64_t revision; }` - the identity `graphics-content-lifecycle.md`
  2.5 already states ("one upload per buffer, shared by the geometries that read it"). One `StreamEntry` per key owns
  one `VkBuffer` + `MemorySlice` + byte count, and the whole buffer's bytes.
- **Why not the slice**: a slice is a *reader's* view of the bytes (a channel's `offset`/`components`, a primitive's
  `first`/`count`). Keying the upload by the slice would keep one upload per channel - the arena case ("one big buffer,
  one segment per geometry") would still upload the same bytes N times, and two slices of one revision would need two
  bind spellings. The design's sentence says per buffer; the slice belongs to the reader.
- **Why `(source, revision)` is a sound identity**: the entry holds its `Buffer` (`N11`, ADR-2026-11-09), so the address
  cannot be recycled while the entry exists, and `revision` is read from the same object the bytes came from. A byte
  edit announces a new revision (`Buffer::setRevision`), so it is a new key by construction.
- **Boundary**: the table owns `VkBuffer`/memory and the source hold; it knows nothing about locations, formats, index
  spans or draws.

### 2.2 The binding belongs to the reader (`G4`, `G12`)

- **What it is**: `GeometryEntry` keeps one `ChannelBinding { std::uint32_t location; std::uint32_t components;
  std::shared_ptr<const StreamEntry> bytes; std::uint64_t first_scalar; }` per non-empty channel and one
  `IndexBinding { std::shared_ptr<const StreamEntry> bytes; std::uint32_t first_index; std::uint32_t count; }` per
  primitive. The `VkBuffer` handle lives only in `StreamEntry`.
- **Why**: "where the bytes are" and "how this draw reads them" change independently; today both live in the entry's
  stream slot, which is why a shape edit moves the bytes with the reader. Separating them is what makes sharing
  expressible, and the names (`ChannelBinding`, `IndexBinding`) say which side of the line they are on.
- **Boundary**: the plan (`FrameHead::DrawPlan`) still carries values only (handle, offset, stride, counts), so the
  recording path still takes no lock and asks the table nothing.

### 2.3 One table, one upload path; the instance table folds in (`G1`, `G6`, `G8`)

- **What it is**: `streams` (`unordered_map<StreamKey, shared_ptr<StreamEntry>, StreamKeyHash>`) replaces
  `VertexStream`, `IndexStream`, `InstanceStream`, `instance_streams`, `ensureInstanceStream`,
  `withdrawInstanceStream`, `detachStaleStreams` and `liveStreams`. One `ensureStream(key, bytes)` creates an entry
  when the key is absent and answers the share when it is present; one `withdrawStream(entry)` ends it.
- **Why the instance stream folds in**: its key is already `(buffer address, revision)`, its bytes are already the whole
  buffer, and its reader already states `first_instance`/`instance_count`. It is "one more reader of uploaded bytes",
  not a second mechanism; keeping it would leave the module with two answers to "who owns an uploaded `VkBuffer`" - the
  exact defect `Z13` removed for instances and `T74` reports for vertex/index.
- **Why not a new extension point (`G8`)**: this removes three tables and three upload bodies; every consumer exists
  today (vertex binding, index binding, instance binding).
- **Boundary**: `InstanceStream::failed` (a remembered refusal) moves to `StreamEntry::failed` with its revision, so the
  rule "a broken upload costs one report, a new revision retries" stays one rule for all three readers.

### 2.4 Lifetime is holdings, not a reader count (`G10`, `N11`)

- **What it is**: the table holds a `shared_ptr<StreamEntry>`; every `GeometryEntry` that resolves it holds one too; a
  frame holds the `GeometryEntry` it resolved (existing `FrameBuilds::borrow`), so the bytes stay alive transitively
  for exactly the frames that name them. The frame-end sweep erases a stream whose table share is the last one
  (`use_count() == 1`), then parks the destruction on the completion watermark with `releaseLater` - the same probe and
  the same park as `geometries`, `programs` and `textures`.
- **Why not a reader count or a frame-grace window (the vsg registry)**: the retired `SharedStreams` measured that the
  count never reached zero in production (a draw acquires once per frame, so it became a cumulative tally) and replaced
  it with "the last frame that named it". In this backend residency is already holdings-based at the frame boundary
  (ADR-2026-11-10), so the holdings probe is the rule that exists, not a second time window.
- **What an announced release means**: `releaseContent(Buffer)` is a host statement ("not resident now"), not a
  lifetime fact. It erases the table entry for that source *and* replaces every geometry entry that shares it with a
  copy whose binding is a hole - exactly the shape `releaseStreams` produces today, which is why the residency numbers
  still drop immediately and the next frame uploads once. The old `VkBuffer` dies when the last reader (frame or parked
  entry) drops its share.
- **Boundary**: a `Buffer` may outlive its stream (the host keeps the object, released the residency) and a stream may
  not outlive its `Buffer` (the entry's hold). Both directions are stated by the share, not by a convention.

### 2.5 One admission per geometry; no second claims table (`G8`, `G10`)

- **What it is**: streams are built *inside* a geometry build, and a geometry key is already admitted by
  `ResidencyClaims` (one builder per description, copies for a competitor). The stream table needs no admission of its
  own: `ensureStream` looks up first and only creates when the key is absent.
- **The residual race**: two drivers may build two *different* geometry descriptions that read one `Buffer` at the same
  revision in the same frame; both find the key absent and both upload, and the second insertion replaces the first
  (`insert_or_assign`). The bytes are identical by construction (same key), the loser is parked, and the next frame pays
  nothing. This is bounded by "one duplicate per key, only on the first simultaneous use", and a counter witness can
  state it (`stream_builds` is 2 on that one frame and 0 afterwards).
- **Why not a value-keyed `ResidencyClaims`**: it would need a second hash-keyed claims table for a loss of one
  identical upload, and `ResidencyClaims` is deliberately "who may build a *content* key" (a geometry). If a future
  measurement shows the duplicate mattering, the change is local to `ensureStream`.
- **Insertion timing**: at build time, because the bytes are whole when the copy into the `VkBuffer` returns. A geometry
  build that fails on a later channel keeps the streams it already uploaded; the next attempt aliases them and retries
  only the failure. That is a strict improvement over today (a failed build discards every stream), and it cannot
  expose a partial value: equal keys mean equal bytes.

### 2.6 What the reader's plan gains (`G4`)

`DrawPlan` keeps values, and gains exactly the two facts the reader now owns:

| Today | After | Why |
|---|---|---|
| `std::vector<VkBuffer> vertex_streams` | `std::vector<VertexBinding>` (`VkBuffer` + `VkDeviceSize offset`) | a channel is a slice of a shared upload; the offset is the reader's |
| `VkBuffer index_buffer` + `index_count` | same + `std::uint32_t first_index` | an index span of a shared upload starts where the primitive says |
| `VkBuffer instance_buffer` | unchanged (whole buffer; `first_instance` is already a draw argument) | the instance case was already the intended shape |

`ContentDraw::record` already keeps `bind_offsets_` and passes it to `vkCmdBindVertexBuffers` (it is zero today), so the
per-channel offset costs no new allocation; `vkCmdDrawIndexed` gains `first_index` where it passes 0 today. None of this
crosses the seam.

### 2.7 The `T67` seam (`G8`, `G10`)

One function decides where bytes live:

```
StreamEntry* createStreamBytes(const StreamKey& key, std::span<const std::bytes> bytes, VkBufferUsageFlags usage)
```

It is the only caller of `createHostBuffer` / `upload` for streams. `T67` (device-local streams behind a staging copy)
changes this function's body and the usage flags; the table, the key and the ownership rules do not move. The two items
may land in either order; the plan assumes `T74` first, because its witnesses (`stream_uploads`, `stream_bytes`) are
observable on lavapipe, while `T67`'s need a device whose memory types differ. If both triggers fire together, they are
one batch with two commits.

## 3. Work Batches

Each batch is one revertable commit; the witness it adds is named. No batch changes an SDK header, so `test_graphics`
must stay green and unchanged.

### 3.1 B1 - the stream table replaces the per-entry copies

**Files**: `ContentCaches.hpp` / `ContentCaches.cpp`, `FrameHead.hpp`, `ContentDraw.cpp`; new
`backend_vk/internal/StreamKey.hpp` (identity value, hash, `keyOf(channel)` / `keyOf(indices)`); new test file
`tests/test_vk/StreamKeyTest.cpp` (no device) plus cases in `tests/test_vk/ResidencyTest.cpp`.

**What changes**:

1. `StreamKey` + `StreamKeyHash` (pure value; equality compares source and revision only).
2. `StreamEntry` (VkBuffer, MemorySlice, bytes, the typed source hold as
   `std::variant<intrusive_ptr<const vn::Buffer<float>>, intrusive_ptr<const vn::Buffer<std::uint32_t>>>`, `revision`,
   `failed`), and the `streams` table.
3. `GeometryEntry`: `streams` / `indices` become `ChannelBinding` / `IndexBinding` holding `shared_ptr<const StreamEntry>`.
4. `fillStreams` becomes `resolveStreams`: for every binding, `keyOf(...)` -> `ensureStream` (alias or create), and the
   entry keeps the share; `vertex_count` and the primitive spans are computed from the channel slice as today.
5. `detachStaleStreams` is deleted: a byte edit is a new key, and the old entry is unheld (swept).
6. `releaseStreams` keeps its walk over geometry entries (a host announcement is not a lifetime fact) but compares the
   shared entry's key and installs a hole binding; it also erases the table entries for that source.
7. `planCommand` fills `vertex_streams` as `(handle, offset)` and `first_index` from the binding.
8. `progressLocked` counts distinct `streams` entries instead of entry slots (the honest number, and the point).
9. `endFrame` sweeps `streams` after `geometries`.

**Acceptance**: §4 T1-T5 and T7. The existing residency cases keep their meaning except the counts the sharing changes,
which are stated in the commit.

### 3.2 B2 - fold the instance stream in

**Files**: `ContentCaches.hpp` / `.cpp`, `ContentDraw.cpp`.

**What changes**: `InstanceStream`, `instance_streams`, `ensureInstanceStream`, `withdrawInstanceStream`, the instance
arm of `releaseStreams` and the second table's sweep are deleted; an instanced command resolves its transforms through
`resolveStreams` like any other binding (the plan's `instance_buffer` becomes the stream's handle, offset 0). The
remembered refusal and the parked replacement keep working through `StreamEntry`.

**Acceptance**: the existing instance cases (`VkBuiltinProgramTest.AnInstanceStreamHoldsItsBufferAndEndsWhenNobodyElseDoes`,
`ARecycledAddressDoesNotInheritThePreviousInstanceBytes`, the instancing tests) pass unchanged in meaning; the two-table
counters are gone.

### 3.3 B3 - the documents tell the new truth

**Files**: `../design/vk-backend.md` (F9 becomes "uploaded streams are shared by `(source, revision)`"; `N11`'s
"what the sweep does NOT cover" loses the stream sentence; the §2.5 entry table), `../design/graphics-content-lifecycle.md`
(2.5 the `StreamKey` sentence becomes the shipped rule, 2.9/F9 lose "known gap"), `../memory/graphics.md` (the measured
before/after: one rate change 6048 B instead of 15120 B, produced by the test's `stream_bytes`), and
`../backlog/graphics.md` (delete `T74`; `T67`'s row keeps its own trigger and points at the surviving
`createStreamBytes` seam).

### 3.4 B4 (`T67`, separate trigger)

Not part of this plan's scope beyond §2.7; it changes `createStreamBytes` and nothing around it.

## 4. Acceptance

| # | Criterion | Case |
|---|---|---|
| T1 | A positions-only shape edit uploads **1** stream, not every channel, and the unchanged index stream is shared by both shapes | `VkResidencyTest.ASupersededShapeLeavesTheResidencyItReplaced` (`stream_uploads` 2 -> 1; live 4 -> 3 while both shapes are named - old positions, shared index, new positions - and 2 once the old shape leaves) |
| T2 | Two geometries reading one `Buffer` at one revision share one upload; the second frame uploads 0 and `stream_bytes_live` counts the bytes once | new `VkResidencyTest.TwoGeometriesReadingOneBufferShareOneUpload` |
| T3 | Two channels slicing one arena buffer share one upload and bind at their own offsets; the picture is each geometry's own vertices | new `VkResidencyTest.AnArenaSlicesOneUpload` (reads back pixels) |
| T4 | `Buffer::setRevision` on a shared buffer uploads once and both readers see the new bytes | existing `VkResidenceWireTest.AVertexBufferThatAnnouncesANewRevisionIsUploadedAgain` + the shared half in T2 |
| T5 | `releaseContent(Buffer)` drops the residency now, re-uploads once on the next frame, and leaves the geometry's other buffers alone | new `VkResidencyTest.ReleasingOneBufferLeavesItsNeighboursResident` |
| T6 | The identity rules are testable without a GPU: same key iff same source and revision; an empty channel has no key; `BufferSlice` offsets do not enter the key | new `tests/test_vk/StreamKeyTest.cpp` |
| T7 | The in-tree host pays only the changed channel: one FPS rate change uploads 6048 B | `FpsOverlay` case or a `ContentCaches` counter case: `stream_bytes` for the change equals one positions buffer |
| T8 | A steady frame uploads nothing and consults no table entry it did not already hold | existing steady-frame cases; `FrameReport::uploads->stream_uploads == 0` after warm-up |

The batch is only complete when `./build/bin/test_vk` is green, `./build/bin/test_graphics` is green and unchanged,
the ten doc/code gates are green, and the ASan run over `VkResidencyTest.*` is clean (the park/ownership path is where
a mistake would surface).

## 5. Constraints, Requirements and Invariants

- **C1** The bytes of a key are immutable for the key's life: only `createStreamBytes` writes them, once.
- **C2** A stream entry holds its source (`N11`); no address-keyed entry may outlive the object it names.
- **C3** A frame resolved the geometry entry, so it holds every stream that entry names; nothing the frame may record is
  destroyed before the frame's completion watermark.
- **R1** `stream_uploads` counts uploads performed, so a steady frame reports 0.
- **R2** `streams_live` / `stream_bytes_live` count distinct resident streams, not readers.
- **N1** Equal keys mean equal bytes: a duplicate build can only waste a copy, never change a picture.
- **N2** A `GeometryDescription` holds its channels' `Buffer`s, so a live shape keeps its bytes addressable even without
  a geometry entry.

## 6. Caveats and Traps

### 6.1 A stream freed by a geometry withdrawal leaves the table one frame later

- How it fails: a test asserting "the table is empty right after the withdrawal" is red, because the parked geometry
  entry still holds the stream share until the watermark runs, and the table's own share is only dropped by the next
  sweep. `streams_live` / `stream_bytes_live` count that entry for one more frame end.
- How to detect it: `streams` still holds one entry after `withdrawGeometry`, gone after the next `endFrame`; the
  counters show one frame of residue, never growth.
- How to prevent it: state the park in the case's comment; the floor is what matters, not the number on the withdrawal
  frame (the same one-frame rule the four existing tables already follow).

### 6.2 The announced release is a walk, the sweep is not

- How it fails: reusing the sweep's `use_count == 1` rule for `releaseContent(Buffer)` would keep the bytes resident
  while any geometry still names them, so the residency number would not drop and the next frame would not re-upload.
- How to detect it: `VkResidencyTest` T5 stays red; `stream_bytes_live` does not fall on the release frame.
- How to prevent it: two triggers, two bodies (as today): announcement = erase the key and punch holes in readers;
  sweep = erase the key when its table share is the last one.

### 6.3 Per-buffer uploads read more bytes than a slice did

- How it fails: an arena with one used slice uploads the whole arena where a slice upload was smaller. The total is the
  same when every slice is read, which is the arena's purpose; a partially used arena is the pathological case.
- How to detect it: `stream_bytes` on the first build of an arena geometry.
- How to prevent it: no special case; if a real host ships mostly-unused arenas, a slice-keyed variant can be added to
  the same table (the key type is the only thing that changes), but `G8` says not before that host exists.

### 6.4 Vertex bind offsets must be legal for the attribute's element size

- How it fails: binding a slice by byte offset is rejected by validation if the driver requires an alignment the slice
  violates; the failed case names the VUID, not the picture.
- How to detect it: T3's arena case under the validation layer.
- How to prevent it: keep the offset in bytes but derive it as `first_scalar * sizeof(float)` (element-aligned by
  construction), and add the case before landing B1; if a driver refuses, the fallback is an upload per slice for that
  channel (a key that includes the slice), not a silent wrong read.

## 7. Rejected Options

| # | Option | Why not | Constraint |
|---|---|---|---|
| D1 | Keep per-entry uploads and only skip the *unchanged* channels (a revision comparison per channel) | Fixes the symptom (fewer bytes) but leaves the duplicate byte ranges: two geometries reading one buffer still upload twice, and a `Buffer` read by two shapes is still two answers | `G1` |
| D2 | Key by the slice (the retired vsg `StreamKey`'s vertex half) | One upload per channel and two bind spellings; gives up the arena case, which is the reason the SDK states slices at all | `G1`, `G8` |
| D3 | Keep the `InstanceStream` table beside the new one | Two tables for one concept; the instance key is already `(buffer, revision)` | `G1`, `G6` |
| D4 | A `SharedStreams`-style registry with a reader count / frame grace window | Measured dead in vsg (the count never fired); this backend's rule is holdings at the frame boundary (ADR-2026-11-10) | `G10` |
| D5 | A second `ResidencyClaims` table keyed by a value | Needs a hash-keyed claims table to prevent one duplicate identical upload on a simultaneous first use | `G8` |
| D6 | A type-erased `intrusive_ptr<const void>` hold | `RefCounted<Derived>` is CRTP with no common base; the honest spelling is a `variant` of the two typed holds | `G4` |
| D7 | Keep `VkBuffer` copies in `GeometryEntry` and share only the key | Reintroduces the lifetime question the share answers: the release could not find the bytes and the park could not prove them unused | `G10` |

## 8. Rollout and Rollback

- B1 and B2 are separate commits; B2 depends on B1, B3 follows whichever lands, and no batch touches the SDK. A revert of
  B1 restores the old entry types verbatim (the commit is a rename plus a table, not a wire change).
- The counts that legitimately move are named in each commit: `streams_live` / `stream_bytes_live` become distinct
  bytes (lower), and `ASupersededShapeLeavesTheResidencyItReplaced`'s `stream_uploads` becomes 1. No other case changes a
  number.
- The design pages change in B3 only, so a plan that is abandoned after B1 leaves a truthful design page and a red
  `T74` row; nothing in the docs would claim a rule the code does not implement.

## 9. References

### 9.1 Code

- `src/plugins/gfx_backend_vk/src/internal/ContentCaches.cpp` - `fillStreams`, `ensureGeometry`, `detachStaleStreams`,
  `ensureInstanceStream`, `withdrawInstanceStream`, `sweepUnheldStreams`, `releaseStreams`, `progressLocked`.
- `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/ContentCaches.hpp` - `VertexStream`, `IndexStream`,
  `InstanceStream`, `GeometryEntry`.
- `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/FrameHead.hpp` - `DrawPlan`.
- `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp` - the binds and `vkCmdDrawIndexed`.
- `src/base/core/sdk/vine/Buffer.hpp` - `BufferSlice`.
- `src/viz/graphics/sdk/vine/graphics/Geometry.hpp` - `AttributeChannel`, `GeometryChannel`, `GeometryDescription`.
- `tests/test_vk/ResidencyTest.cpp`, `tests/test_vk/ResidenceWireTest.cpp`.

### 9.2 Documents

- `../design/vk-backend.md` - F9, N11, §2.5, §2.25.
- `../design/graphics-content-lifecycle.md` - 2.5, 2.6, 2.9, F9.
- `../backlog/graphics.md` - `T74`, `T67`, `T17`, `T69`.
- `../decisions/ADR-2026-11-09-address-keys-hold-the-object.md`, `../decisions/ADR-2026-11-10-gpu-residency-pinned-by-content.md`,
  `../decisions/ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end.md`,
  `../decisions/ADR-2026-11-23-retiring-the-reference-backend.md`.
- `../research/graphics-2026-11-28-review-21.md` §2.5 / §4 (`Z28`).
- `../memory/graphics.md` - the numbers and commands that produced them.
