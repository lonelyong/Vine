# Review 40 — a texture's extent reached vkCreateImage without asking the device

Dated: 2026-11-29. Non-authoritative: this page records the review that produced the current design; the normative
statements are `Capabilities::Limits::max_texture_extent` in `Capabilities.hpp`, `vk-backend.md` §2.27 / `T25`,
`BackendAbi.hpp`'s `5u` entry, and `ContentImages`' `createTextureImage` / `setMaxTextureExtent`.

Scope: §2.27's own rule — "a device limit is read once, refused against" — against **every image the backend creates**.
Review 28 applied it to a render target's extent; this round asked the same question of a texture and found the rule's
second consumer missing.

## 1. The defect

| statement (before) | shipped behaviour |
|---|---|
| `vk-backend.md` §2.27: "every `VkPhysicalDeviceLimits` field this backend consumes is read in `Device::initialize`" | A texture's extent was **consumed without being read**: `ContentImages::createTextureImage` copied `Texture::width()` / `height()` straight into `VkImageCreateInfo::extent`. Above `maxImageDimension2D` — or `maxImageDimensionCube` when a six-layer texture sets the cube flag — `vkCreateImage` is a spec-invalid call (`VUID-VkImageCreateInfo-extent-00944` / `-00945`), and its refusal read "a material texture's image could not be created", which blames the memory. |
| `Capabilities::Limits` reports the ceiling of every shape a host declares | A host declaring a texture could not learn the extent ceiling at all; the only feedback was an unnamed upload failure at frame time. |
| T75's recorded gap: "the slot-flag half (a failed slot's bit stays clear, the shader uses the constant fallback) is unproven" | The flag DOES follow the resolved slot (`ContentDraw.cpp` reads `binding.present` into `texture_flags`, and `vine_material.glsl` short-circuits an absent slot by that bit) — correct, but no case drove it, because nothing portable could make an upload fail. A texture above the device's ceiling is exactly such a harness, with no allocator injection. |

Measured red-first (the new case on the pre-fix tree): the validation layer reported the invalid create
(`diagnosticCount(InitFailed) == 1`) and no `vk.content.material_texture_skipped` was produced. With the fix the case is
green and `InitFailed == 0`.

## 2. Witness

`VkContentDrawTest.ATextureAboveTheDevicesCeilingIsRefusedAndItsSlotFlagStaysClear` (`tests/test_vk/ContentDrawTest.cpp`):

1. the reported ceiling is read from `capabilities().limits.max_texture_extent` and asserted at least Vulkan's floor
   (4096), so the case holds on any device;
2. **control**: a 1x1 texture sets the base-colour slot's presence bit, and a probe fragment that draws the bit
   (`GREEN` = present, `RED` = absent) reads GREEN — a texture the device takes is never refused;
3. **refusal**: a `ceiling + 1 x 1` texture (one row, so the CPU-side image stays small and nothing is created) leaves
   the bit clear — the probe reads RED — and exactly one `vk.content.material_texture_skipped` names BOTH numbers;
4. `InitFailed == 0`: the spec-invalid create never reaches the driver.

`BackendTest` asserts `max_texture_extent >= 4096` beside the target ceiling's assertion.

## 3. Fix

- `Capabilities::Limits::max_texture_extent` — the SMALLER of `maxImageDimension2D` and `maxImageDimensionCube` (the
  backend creates either shape for a texture, so one number has to hold for both), read once in `Device::initialize`
  and forwarded to the image cache beside `max_anisotropy`. `VN_RENDER_BACKEND_ABI_VERSION` moves to `5u`, with the
  baseline line appended in the same batch (the gate refuses the field at `4u`).
- `ContentImages::createTextureImage` refuses above the ceiling before the create, with a sentence naming the
  texture's extent and the device's ceiling; `0` means "nothing was answered" and refuses nothing (review 32's rule).
- The refusal travels the content path's EXISTING vocabulary (`MaterialTextureSkipped` / `FullscreenImportSkipped`):
  no new diagnostic code, because the outcome already had one and the CAUSE is the sentence's — a new code would be a
  second name for "the upload failed" (`G1` / `G8`).

## 4. Mutations

Each arm was restored by REWRITING the source; `grep -rn MUTATION src/ tests/` ends at 0.

| arm | result |
|---|---|
| M1 the extent check removed (the red-first state) | **red** — `refused == 0` and `InitFailed == 1` (the layer's VUID) |
| M2 the sentence dropped both numbers | **red** — exactly the two message assertions |
| M3 every slot's presence bit forced set (`texture_flags \|= 1 << slot` regardless of `present`) | **red** — the refused frame's probe reads GREEN (the stand-in presented as a map), which is the failure shape the flag exists to prevent |
| M4 `>` → `>=` | **green** — depth: a texture exactly AT the ceiling cannot be built in this case (it would allocate the ceiling), so the boundary is not observable here; recorded as depth, not load-bearing |

## 5. Examined, not changed

- **The fullscreen path's slot count is the material count** (`FrameHead::DrawPlan::imports` sized by `kTextureSlots`;
  `recordFullscreen`'s array, loop bound and fit-check the same; `buildFullscreenSet`'s `descriptorCount` the same),
  while the full-screen set LAYOUT uses `kFullscreenSamplerBindings`. The two constants are equal today (5) and
  nothing keeps them equal: a material-slot change would silently write past the layout or lose the depth slot. This
  is a real "two names for one fact", left for its own batch because it changes the full-screen storage's type and
  its witnesses are review 36/37's pixel cases, not this round's.
- **`maxImageArrayLayers` / mip counts**: layers are <= 6 here (2D / cube) against a floor of 256, and mips are
  bounded by the extent (`<= log2(extent) + 1`), so both hold by construction once the extent is bounded.
- **Uniform / storage range floors**: unchanged from review 33 (compile-time values, `static_assert`s in
  `ContentAbi.hpp`).

## 6. Gates and probes run

- Red-first and mutation runs above (each rebuilt; restored tree rebuilt and green).
- Build 0 errors / 0 warnings; `test_vk` **276/276** (48 suites), `test_graphics` **715/715** (86 suites),
  `test_appfw` **69/69** (7 suites); ctest `backend_abi` / `vk_bindings` / `vk_layout_literals` / `vk_exposure` /
  `vk_buffer_creation` 5/5.
- `check_backend_abi.py` — 0 findings, revision `5u`, 759 declarations in 57 contract headers.
- Doc gates 0/0/0/0 (285 notes / 60 design docs); static gates 0 (api-style 0 new / 1 baseline, public docs
  916 / 0 new / 0 stale in 101 files, export 0, include hygiene 0/1175, diagnostics 0 suspicious in 21 files,
  geometry layering 0/83, translations 0 in 3 catalogs).

## 7. Next candidate

`T80` (the group + per-attachment spellings need an `ADR-2026-11-24` amendment if the peers' single-storage shape is
wanted), `T81` (needs the start-up measurement its trigger names), and the trigger-gated items (`T67`, `T69`, `T74`,
`T78`, `T79`).

## References

- Code: `src/viz/graphics/sdk/vine/graphics/Capabilities.hpp`, `BackendAbi.hpp`; `Device.cpp` (`initialize`'s limit
  reads, `caches.setMaxTextureExtent`); `ContentImages.{hpp,cpp}` (`createTextureImage`, `setMaxTextureExtent`);
  `ContentCaches.{hpp,cpp}`; `ContentDraw.cpp` (`texture_flags` from `binding.present`); `vine_material.glsl`.
- Tests: `tests/test_vk/ContentDrawTest.cpp`, `tests/test_vk/BackendTest.cpp`; gate `scripts/check_backend_abi.py`.
- Design: `vk-backend.md` §2.27 / `T25`; `graphics-rendering.md` §9.3; reviews 28 (the target ceiling) and 33 (the
  buffer ceiling) are the same rule's earlier applications.
