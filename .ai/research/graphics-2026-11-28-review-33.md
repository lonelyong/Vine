# Review 33 — what a buffer may be: one factory, and the device's single-buffer ceiling

Dated: 2026-11-28. Non-authoritative: this page records the review that produced the
current design; the normative text is `.ai/design/vk-backend.md` §2.12 / §2.27 / `F10`.

Scope: `gfx_backend_vk` — every `VkBuffer` this backend creates (content streams, texture staging,
the frame's uniform ring, a readback) and the device answers that gate their creation.

## 1. What the census found

| # | Finding | Kind |
|---|---|---|
| W1 | A buffer was created in **three spellings**: `detail::createHostBuffer` (ContentAbi.hpp), a **verbatim copy** in `ContentImages::Impl`, and an inline sequence in `ReadbackStaging::open`. The copy is how a rule gets added to one path and missed by another — the two size rules below would have reached two of the three. | framework (`G1` / `G6`) |
| W2 | **No creation site consulted `maxBufferSize`** (`VUID-VkBufferCreateInfo-size-06409`, core 1.3): a size above it makes `vkCreateBuffer` an INVALID call, and the failure a caller would otherwise see (a refused or clipped allocation) reads as driver pressure — the wrong repair. Spec floor is **2^30 (1 GiB)** — not the 4 GiB−1 that "0xFFFFFFFF on this machine" suggests. | spec |
| W3 | **No creation site enforced size > 0** (`VUID-VkBufferCreateInfo-size-00912`); `ContentCaches` and `ContentImages` guarded their own callers, `ReadbackStaging` had no guard at all. | spec |
| W4 | The descriptor ranges were unstated where they are constant: `maxUniformBufferRange`'s floor is 16384 and every uniform range is a compile-time block size; `maxStorageBufferRange` (floor 128 MiB) has **no consumer** (no storage descriptor exists in this backend). Neither was written down as the floor argument §2.27 already uses for the push range. | design (`G8` census) |
| W5 | The `vk.content.uniform_ring_full` note promised "the ring grows before the next frame" — a growth that may be refused (out of memory, and now the buffer ceiling). The sentence was a promise the mechanism cannot keep. | honesty |

Measured on this machine (lavapipe): `maxBufferSize = 0xFFFFFFFF`,
`maxMemoryAllocationSize = 2 GiB`, `maxUniformBufferRange = 65536`,
`maxStorageBufferRange = 128 MiB`, `bufferImageGranularity = 64`, one memory heap. The two size
ceilings are **independent** (the buffer ceiling is higher here; on a floor device both are 1 GiB).

## 2. Grounding (industry peers and the specification)

- `VUID-VkBufferCreateInfo-size-06409`: `size` must be ≤ `VkPhysicalDeviceMaintenance4Properties::maxBufferSize`.
  The limits chapter's required-minimum table: `maxBufferSize` — `2^30` — min; `maxMemoryAllocationSize` — `2^30` — min.
- **wgpu** (`wgpu-hal` `vulkan/adapter.rs`) reads `maintenance_3.max_memory_allocation_size` **and**
  `maintenance_4.max_buffer_size` into its limits; `wgpu-core` (`device/resource.rs`) refuses
  `desc.size > max_buffer_size` as `MaxBufferSize { requested, maximum }`, before creating.
  `wgpu-hal`'s `auxil/mod.rs` clamps binding sizes to `max_buffer_size` as well.
- **VMA** does not check the buffer ceiling — it is the caller's size that `vkCreateBuffer` validates;
  the check belongs to whichever layer decides a size, which here is the backend's factory.
- `VUID-VkBufferCreateInfo-size-00912`: `size` must be greater than 0.

## 3. What changed

1. **One factory** — `detail::createHostBuffer` / `destroyBuffer` moved to `include/.../internal/HostBuffer.hpp`
   (they are about buffers, not about the content ABI; `ReadbackStaging` includes them without the content
   vocabulary, `C10`). `ContentImages`'s copy is deleted (a delegating member), `ReadbackStaging::open` and
   `ReadbackStaging::release` call the factory and its destroyer.
2. **The single-buffer ceiling lives in the pool** — `MemoryAllocator::open` takes `max_buffer_bytes`
   (0 = not read); `acceptsBufferSize(bytes, usage, refusal*)` refuses `BeyondBufferLimit` (with
   `limit_bytes`) or `InvalidRequest` (zero) through the existing failure sink. `Device::initialize`
   reads maintenance3 **and** maintenance4 in one `vkGetPhysicalDeviceProperties2` call.
   The factory asks before `vkCreateBuffer`; no unit signature grew a ceiling parameter.
3. **A fourth refusal cause with its own clause, code and episode** — `BeyondBufferLimit` →
   `vk.memory.beyond_buffer_limit` (Warning / UnsupportedRequest), sentence built by the same
   `memoryRefusalSentence`, which now names a buffer where the refusal is about one ("could not be
   created", "the largest buffer this device can create is …"). The vocabulary walk covers nine causes.
4. **The readback's vocabulary** — `StagingRefusal::Unsupported` now also covers a picture that cannot
   fit one buffer (`NoType`, `BeyondAllocationLimit`, `BeyondBufferLimit`, `InvalidRequest`); a failed
   driver call stays `Failed`. `Device` maps it to `ReadbackStatus::Unsupported`.
5. **The compile-time half of the descriptor ranges** — one `static_assert` in `ContentAbi.hpp`
   (four block sizes ≤ 16384), beside the push-range and sampler-count floors.
6. **The ring-full note** no longer promises growth.
7. **A machine rule** — `scripts/check_vk_buffer_creation.py` (ctest `vk_buffer_creation`): in CODE
   (comments stripped) a `VkBufferCreateInfo` / `vkCreateBuffer` may appear only in `HostBuffer.hpp`;
   a scan that finds no file, or a factory with no mention, is itself a finding.

Witnesses (`test_vk` 267 → **272**, 48 suites):
`ABufferAboveTheDeviceBufferCeilingNeverReachesVkCreateBuffer` (over-ceiling refused with a null buffer,
no allocation; the size AT the ceiling is created), `AZeroByteBufferIsRefusedAsACallerDefect` (no
allocation, one `InvalidRequest` report), `AnUnstatedBufferCeilingRefusesNothing` (0 is "not stated"),
`TheBufferCeilingRefusalReachesTheSinkWithItsNumbers` (requested + ceiling), and
`VkMemoryFailureTest.AReadbackAboveTheBufferCeilingIsUnsupportedNotFailed`.

## 4. What deliberately stays

- **T67 (device-local streams) is not started**: its trigger — a measurement on a device whose memory
  types differ — is **not hit** on this machine (one heap, one type that is both device-local and
  host-visible). What this round changes for it is the shape: the memory policy is now one function's
  decision (`createHostBuffer`), not three call sites'.
- **No runtime read of `maxUniformBufferRange`**: the ranges are compile-time and under the floor;
  a runtime compare would compare a constant against a guarantee (`G8`).
- **`maxStorageBufferRange` stays unread**: no storage-buffer descriptor exists; the day one does, its
  floor is 128 MiB and the same `static_assert` pattern applies.
- **No `VkBuffer` wrapper type**: the factory + destroyer pair is the ownership vocabulary; a type would
  add a layer the four consumers do not ask for (`G8`).
- **The ring's growth failure is not a new event**: when growth is refused, the pool's own refusal is
  the report, the demand keeps standing, and the draws keep their `vk.content.uniform_ring_full` note.
  A separate "growth refused" episode would restate a fact the pool already reports.

## 5. Mutations (each restored by REWRITING the source; ninja rebuilt every arm)

| Arm | Change | Red set |
|---|---|---|
| M1 | factory skips `acceptsBufferSize` | the over-ceiling case and the zero-size case (the 2 MiB+1 buffer really is created and bound) |
| M2 | `bytes > ceiling` → `bytes >= ceiling` | the at-ceiling half of the over-ceiling case |
| M3 | zero-size rule dropped | the zero-size case |
| M4 | `open` stores 0 instead of `max_buffer_bytes` | all three ceiling witnesses (over-ceiling, sink numbers, readback mapping) |
| M5 | readback maps `BeyondBufferLimit` to `Failed` | the readback case |
| M6 | the new clause returns null | the vocabulary walk ("a refusal cause has no clause (value 5)") |
| G1 | a probe `VkBufferCreateInfo` in `ReadbackStaging.cpp`'s code | `vk_buffer_creation` 1 finding, exit 1 |

The gate's first version also counted the VUIDs and function names written in comments (10 findings on
a clean tree): the rule is about call sites, so the scanner strips comments first — and that is exactly
why the "a second creation site" rule needs a probe like G1 rather than a green run.

Restored tree: 0 `MUTATION` markers, `test_vk` 272/272, `test_graphics` 714/714, build 0 warnings.

## 6. Next

No unread size ceiling with a consumer remains in this backend: the uniform ranges are floored,
the storage range has no consumer, the push range and sampler counts are floored, and both
single-resource ceilings are read and refused against. The next seam is chosen by a **trigger**, not a
census: `T67`'s (a device whose memory types differ, or `T35`'s reading claimed on real hardware) or the
load-sensitive pass-timing witnesses (`T74`–`T79`) once a third red or a failing run's numbers exist.
