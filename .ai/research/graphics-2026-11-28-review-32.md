# Graphics review 32 - what does the memory heap allow

Status: review 32, 2026-11-28. Non-authoritative; the normative statements it lands live in
`../design/vk-backend.md` §2.12 / §3.1.10 / §6.16, and the code is `MemoryAllocator` plus its wiring in `Device`.

Scope: `src/plugins/gfx_backend_vk/{include/vine/backend_vk/internal/MemoryAllocator.hpp, src/internal/MemoryAllocator.cpp}`,
the allocator open in `Device::initialize`, `Device::noteMemoryRefusal`, `tests/test_vk/MemoryTest.cpp`.

## 1. What was examined

| # | Where the fact lived | What was true | Verdict |
|---|---|---|---|
| W1 | `MemoryAllocator::createBlock` / `allocate` | The memory type's heap size was read only to cap the first block's base at an eighth of it. A request larger than the heap produced `vkAllocateMemory` with `allocationSize` above `memoryHeaps[heapIndex].size` - a **spec violation** (`VUID-vkAllocateMemory-pAllocateInfo-01713`), not merely a failure. | Fixed: the request is refused from the properties the pool already holds. |
| W2 | `Device::initialize` / `MemoryAllocator::open` | `VkPhysicalDeviceMaintenance3Properties::maxMemoryAllocationSize` was read by nobody. A resource above it is answered `VK_ERROR_OUT_OF_DEVICE_MEMORY` - "release something" - although no release can help, and the limit's required minimum is only 1 GiB, so it is a real cap on ordinary hardware. | Fixed: read where the pool opens, folded into one ceiling. |
| W3 | `MemoryAllocator::createBlock` | `wanted` was rounded up to 64 KiB after the base cap. A request just below the ceiling produced a block above it - the same VUID one line later. | Fixed: the block is clamped inside the ceiling. |
| W4 | `Device::noteMemoryRefusal` | Each refusal's lead clause was a literal inside its own switch arm; the build has no `-Wswitch`, so a value added to `MemoryRefusal` would have silently had no words (the switch would fall out and return). | Fixed: `memoryRefusalClause(MemoryRefusal)` is one function next to the enum, and a test walks the vocabulary. |
| W5 | `.ai/design/vk-backend.md` §2.13 | "65 codes in all" while the registry measures 73 `vk.*` codes. | Corrected in the same batch. |

## 2. Grounding

- The rule the defect broke is a valid-usage statement, not a recommendation: `VUID-vkAllocateMemory-pAllocateInfo-01713`
  - `pAllocateInfo->allocationSize` must be less than or equal to `memoryHeaps[memindex].size` (Vulkan refpage,
  `vkAllocateMemory`).
- The second ceiling is stated for exactly this case: `maxMemoryAllocationSize` is "the maximum size of a memory
  allocation that can be created, **even if there is more space available in the heap**" (Vulkan refpage,
  `VkPhysicalDeviceMaintenance3Properties`). The limits table's required minimum is **2^30** (1 GiB), and the
  `vkAllocateMemory` page repeats that a platform can fail such an allocation and "if such a failure occurs then the
  error `VK_ERROR_OUT_OF_DEVICE_MEMORY` must be returned" - the wrong repair for a resource that must shrink.
- The industry allocator queries the same value: VMA's sample prints `maxMemoryAllocationSize` from
  `VkPhysicalDeviceVulkan11Properties`, and its block creation is clamped by the limit because a block IS one
  `vkAllocateMemory`. The pool's block design makes the same clamp mandatory, which is why the change sits in
  `createBlock` as well as in the request check.
- Repo design: the two facts already belong to the pool (`G1` - one `ceilingOf` answers "how large may one allocation
  be"); a ceiling is not pressure (`G4` - the refusal value says which repair applies); the pool absorbs "does it fit
  the device" so five allocation sites do not each grow a check (`G7`).

## 3. What changed

- `MemoryRefusal::BeyondAllocationLimit`: the resource is larger than any single allocation this device creates; the
  resource must shrink and releasing content cannot help. `MemoryRefusalReport::limit_bytes` carries the ceiling the
  refusal applied (0 = none), and `memoryRefusalSentence` prints it.
- `MemoryAllocator::open` takes `max_allocation_bytes` (`maxMemoryAllocationSize`; 0 means it was not read - a ceiling
  nobody stated is not a ceiling of zero, the same reading the heap helper and the block-base cap already used).
  `Impl::ceilingOf(type)` is the one place the two answers meet: the smaller of the heap and the maximum, or whichever
  was stated.
- `allocate` refuses `requirements.size > ceiling` before the block scan (no existing block can hold it either, because
  every block was created inside the same ceiling); `createBlock` clamps `wanted` to the ceiling so the 64 KiB rounding
  cannot cross it.
- `Device::initialize` reads maintenance3 beside `vkGetPhysicalDeviceMemoryProperties` (Vulkan 1.1 core; the backend's
  floor is 1.3) and passes the value into `open`; `Device::noteMemoryRefusal` gains the arm
  `vk.memory.beyond_allocation_limit` (Warning / `UnsupportedRequest` - the content cannot exist on this device as
  stated), with its own `ReportOnce` episode re-armed by a successful allocation.
- `memoryRefusalClause(MemoryRefusal)` next to the enum: each cause's lead clause in one home, null for `Ok`. The
  device's switch now spells only the code, category and severity; the words are tested as a value.
- Tests (6 new, `VkMemoryAllocatorTest`): a resource above the heap is refused without a driver call (creator never
  reached, report carries request and ceiling); a resource above `maxMemoryAllocationSize` is refused with heap room; a
  request AT the ceiling still reaches the driver; a block rounded to 64 KiB stays inside the ceiling; an unstated
  ceiling refuses nothing; every refusal has its own clause and `Ok` has none.

## 4. What deliberately stays

- `maxMemoryAllocationCount` remains unread. The pool's block design keeps simultaneous allocations at a handful while
  the limit's floor is 4096, and the spec says exceeding it is undefined behaviour with only "may return
  `VK_ERROR_TOO_MANY_OBJECTS`" - a fact the pool cannot check without tracking allocations it does not own. `G8`: no
  consumer, no read.
- No `VK_EXT_memory_budget`. It reports heap usage and budget - advice for allocation POLICY, not a rule about one
  allocation - and the pool has no eviction ladder (§2.12 says why it must not grow one).
- The ceiling is per memory type, not a model of total heap occupancy: several types can share one heap, and each
  block's legality is about its own heap. What the pool holds is already answered by `MemoryStats`, and what the whole
  heap holds is the driver's and the operating system's business.
- The ceiling is an open-time fact, not a mutable setting: no `setMaxAllocation`, because blocks created under the old
  answer would not disappear with a new one.

## 5. Evidence

- Build: 0 errors, 0 warnings. `test_vk` **267 / 48**, `test_graphics` **714 / 86**, all passing (the allocator cases
  ran, none skipped: `--gtest_filter='VkMemoryAllocatorTest.*'` reports 11 tests).
- Mutations, each restored by rewriting the source (ninja rebuilt every time) and the restored tree re-run green:

| Mutation | Red set |
|---|---|
| M1 the ceiling guard disabled | `AResourceLargerThanItsHeapIsRefusedWithoutAskingTheDriver`, `AResourceLargerThanTheDevicesAllocationCeilingIsRefusedEvenWithHeapRoom` |
| M2 `>` -> `>=` in the guard | `ARequestAtTheCeilingIsNotRefusedByIt` |
| M3 the 64 KiB clamp disabled | `ABlockRoundedUpTo64KiBStaysInsideTheCeiling` (its message names the block past the heap) |
| M4 `ceilingOf` ignores `maxMemoryAllocationSize` | `AResourceLargerThanTheDevicesAllocationCeilingIsRefusedEvenWithHeapRoom` |
| M5 one cause without a clause | `EveryRefusalHasItsOwnClauseAndOkHasNone` |
| M6 0 read as a real ceiling | `AnUnstatedCeilingRefusesNothing` |

- `grep -rn MUTATION src/ tests/` -> 0 after the battery; `git diff --stat` shows the intended files only.

## 6. What stays open

The next NEW seam this round did not read: **what may a `VkBuffer` be**. `VkPhysicalDeviceMaintenance4Properties::maxBufferSize`
(core 1.3) and `VkPhysicalDeviceLimits::maxStorageBufferRange` / `maxUniformBufferRange` are device answers the backend
does not read; the stream and ring paths decide sizes host-side. The census comes first: which of those limits a
buffer's CREATION is bound by, and which only its DESCRIPTOR range, then a refusal where the size is decided - the same
shape as reviews 29-32.
