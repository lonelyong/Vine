# Review 54 — the vk backend: performance, bugs, and 3D graphics standards compliance

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/vk-backend.md` and the header each finding cites.

Status (2026-12-23): all seven findings are fixed in this batch. No public SDK API or ABI changed. Six P2, one P3.

Scope: `src/plugins/gfx_backend_vk/**` and the tests that pin it (`tests/test_vk/**`) on the tree after review 53
(46 internal headers, 37 sources / ~28.4k lines; `test_vk` 324 cases / 49 suites). This pass checks the three grounds a
correctness-only pass can miss: what the recording path costs per steady frame, what happens when two concurrent drivers
share an upload or a target, and whether every state the backend emits is legal on the device features it actually
enabled (checked against `/usr/share/vulkan/registry/validusage.json` and `vk.xml`).

## 1. Method

1. Walked the per-frame steady-state recording path (`FrameDriver` -> `ContentPlanner` -> `ContentDraw`/`ContentImages`),
   flagging per-pass heap traffic, repeated dynamic state and repeated buffer binds, and redundant descriptor copies.
2. Traced every shared upload/publication table across the multi-driver path (`ContentImages` batches, stand-ins,
   `TargetTable` records) for what is visible before its copy has been submitted and completed.
3. Audited every Vulkan feature-gating edge in the state and image paths against the registry's
   `VUID-...` feature requirements: optional address modes, non-solid polygon modes and device format features.
4. Traced target build invalidation (`RenderTarget::setDepthPromotion` -> `TargetDesc::sampled_depth` -> `planTarget`).
5. Re-ran the full `test_vk` suite under the validation layer and the module's static gates.

## 2. What holds (measured)

- **The exposure boundary and ABI still hold**: only `support/Handles.hpp` exposes Vulkan types outside `internal/`,
  the shell names only the `RenderBackend` seam, and `backend_abi` / `check_vk_exposure` stay green.
- **The dynamic-state shadow still holds**: `ContentDraw`'s state snapshot already suppresses repeated raster/pipeline/
  rectangle commands (`state_commands` unchanged by this pass); the buffer-binding shadow is the same rule extended to
  vertex/index binds.
- **The upload/publication model still holds**: texture revisions and geometry streams publish only on
  `batchCompleted`; the stand-in fix brings the last shared constant into that same rule rather than adding a new one.
- **The target plan decision table still holds**: `Rebuild` / `ResizeInPlace` / `Repair` / `None` semantics are
  unchanged apart from `sampled_depth` joining the shape comparison that selects `Rebuild`.
- **Validation stays clean**: all device cases pass with `VK_LAYER_KHRONOS_validation` enabled.

## 3. Findings

### 3.1 F1 (P2, bug / state invalidation) — `setDepthPromotion` after a build never rebuilt the target *(fixed)*

**Evidence.** `planTarget` compared `current_desc.shape == wanted.shape` and the extent, but `TargetDesc::sampled_depth`
- the flag that decides whether a multisampled target owns a resolve image and whether a full-screen source binds its
depth picture at all - was compared only by `TargetDesc::operator==`, not by the plan decision. `TargetTable::ensureLocked`
therefore answered `TargetAction::None` when a host flipped `RenderTarget::setDepthPromotion(false)` between frames with
the same extent and formats. The record kept its old descriptor and images, and `VkDeferredTest`'s full-screen source
continued to sample the depth image after the host had declared it unread.

**Why.** `TargetDesc` states that a build is invalidated by the whole descriptor, and `G4` requires a host declaration to
be honoured on the next frame. A promotion change alters the attachment set's owned images (resolve picture / no
resolve picture) and the bound full-screen source, so treating it as "nothing changed" leaves the GPU objects and the
frame head disagreeing with the host's own `RenderTarget`.

**Fix.** `planTarget(const TargetDesc&, bool, const TargetDesc&)` now compares `sampled_depth` beside `shape` and answers
`Rebuild` when either differs (extent and formats equal); the old `TargetInstance` overload forwards. `TargetTable::ensureLocked`
calls the descriptor overload directly with the record's `images.desc` / `images.built()`, so the reusable scratch never
loses the old comparison.

**Tests.** `CoreTargetPlanTest.ADepthPromotionChangeRebuildsTheTarget` (pure table: both directions plus the 0x0 decision
order) and `VkDeferredTest.ADepthPromotionChangeAfterTheBuildRebuildsThePicture` (device: promoted red depth sample ->
unread white stand-in -> re-promoted red sample, no `InitFailed`).

### 3.2 F2 (P2, concurrency bug) — stand-in images were published before their copy was submitted *(fixed)*

**Evidence.** `ContentImages::ensureStandIn` created and recorded the 1x1 stand-in copy into the current driver's command
buffer, then stored the entry in the shared `Impl::stand_ins` table immediately. A second concurrent driver calling
`ensureStandIns` saw the published entry and bound its view without recording a copy of its own - while the first
driver's copy was still only recorded, possibly not even submitted, so the second frame could sample UNDEFINED contents
and transition an image another command buffer was still using.

**Why.** Publication-on-record was the exception to the rule every texture revision and geometry stream already follows
(`ContentImages::batchCompleted`): a GPU object another command buffer may name must not become visible until the batch
that filled it has completed. The image was described as a shared constant, but "constant" means immutable once
published, not published before its fill is proven (`G4` / `G12`).

**Fix.** Each batch owns pending stand-ins (`ContentImages::Impl::Batch::stand_ins[2]`). `ensureStandIn` returns the
driver's own pending entry when it already recorded one, and otherwise creates a fresh entry + copy owned by that batch,
never looking at another driver's pending entry; the published `Impl::stand_ins` table is consulted first and is filled
only in `batchCompleted` (the first completed copy becomes the shared constant; a competing copy is retired like a
replaced texture). `batchAbandoned` parks only that batch's pending stand-ins and clears them. `destroy`, `progress` and
`hasPendingUploads` account for them. `ContentPlanner::resolveTextures` now uses the `StandInViews` returned for this
batch for `head.stand_in_view` / `head.stand_in_cube_view` (falling back to the published view only when no commands are
being recorded), so a frame binds only a copy its own command buffer precedes.

**Test.** `VkStandInTest.ADriverGetsItsOwnPendingStandInUntilTheFirstCopyCompletes`: two concurrent batches get distinct
owners/views for both 2D and cube stand-ins; re-asking in the same batch returns the same pending entry; completing batch
A publishes it so a later batch sees A's owner/view without recording; abandoning batch B leaves the published constant
untouched. `tests/test_vk/StandInTest.cpp` is added to `tests/test_vk/CMakeLists.txt`.

### 3.3 F3 (P2, Vulkan compliance) — `MIRROR_CLAMP_TO_EDGE` was emitted without its optional feature *(fixed)*

**Evidence.** `Sampler::AddressMode::MirrorClampToEdge` maps to `VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE`, which
requires the `samplerMirrorClampToEdge` feature (`VUID-VkSamplerCreateInfo-addressModeU-01079`). Device bring-up never
queried the Vulkan 1.2 feature and never enabled it, so any host sampler using that address mode created a spec-invalid
sampler (or failed validation) even on devices that offered the feature.

**Why.** Optional device features are part of the backend's contract with the host: it must either enable what it offers
or refuse the state through the existing named `vk.content.sampler_skipped` path, not create an invalid `VkSampler`.

**Fix.** `DeviceLifecycle`'s `probeCandidate` now queries `VkPhysicalDeviceVulkan12Features::samplerMirrorClampToEdge`
into `Candidate::has_mirror_clamp_to_edge`; `createDevice` chains a `VkPhysicalDeviceVulkan12Features` into the feature
chain with the bit set only when offered; `openContentCaches` forwards it via `ContentImages::setSamplerMirrorClampToEdge`.
`ContentImages::samplerFor` refuses any sampler whose `address_u`/`v`/`w` is `MirrorClampToEdge` when the feature is not
enabled (returning null + `why`, so the slot reads with the default sampler and reports the existing skipped-sampler
diagnostic).

**Test.** `VkContentDrawTest.AMirrorClampSamplerIsServedOnlyWhenTheFeatureIsEnabled`: queries the physical device's
`samplerMirrorClampToEdge`, draws a textured quad with a mirror-clamp sampler, asserts no `InitFailed`, zero
`ContentSkipped` and the textured pixel where supported, or one `ContentSkipped` and the default LINEAR sample where not.

### 3.4 F4 (P2, Vulkan compliance) — non-solid polygon modes were emitted without `fillModeNonSolid` *(fixed)*

**Evidence.** `ContentDraw::recordCallState` called `vkCmdSetPolygonModeEXT` with
`VK_POLYGON_MODE_LINE`/`_POINT` whenever the pass state asked for `PolygonMode::Line`/`Point`, regardless of whether the
device enabled `fillModeNonSolid`. That is invalid dynamic state (`VUID-vkCmdSetPolygonModeEXT-fillModeNonSolid-07424`);
the capabilities already withheld `Feature::Wireframe` without the feature, but the recorder did not consult it.

**Why.** State mapping must stay inside the device's enabled features (`G4` / compliance): a draw the capability report
already says is unsupported must not emit a command the validation layer rejects.

**Fix.** `StateMapping::polygonMode(PolygonMode, bool fill_mode_non_solid)` clamps `Line` / `Point` to `VK_POLYGON_MODE_FILL`
when the feature is off. `ContentCaches` carries `setFillModeNonSolid` / `fillModeNonSolid`, set in `openContentCaches`
from `caps.features.supports(Feature::Wireframe)`, and `ContentDraw::recordCallState` uses the gated overload.

**Test.** `VkStateMappingTest.PolygonModesAndTopologiesMapOneToOne` gains the feature-gated rows: both non-solid modes
clamp to `FILL` with `false` and map one-to-one with `true`.

### 3.5 F5 (P2, Vulkan compliance) — texture images ignored device format features *(fixed)*

**Evidence.** `ContentImages::createImageEntry` created every texture/stand-in image with
`VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT` without asking `vkGetPhysicalDeviceFormatProperties`.
The upload copy requires `TRANSFER_DST` (`VUID-vkCmdCopyBufferToImage-dstImage-01997`) and the view requires
`SAMPLED_IMAGE` (`VUID-VkImageViewCreateInfo-usage-02274`); a format missing either bit produced a spec-invalid image and
failed later as a generic upload error (or validation error) instead of a named format refusal.

**Why.** Device format features are per-device facts like sample counts or sampler counts; a texture path that assumes
its format is sampleable and transferable violates the feature model the rest of the backend enforces.

**Fix.** `textureFormatFeatures()` / `supportsTextureFormat(optimal_tiling_features)` state the required bits once;
`ContentImages::Impl` carries the borrowed `VkPhysicalDevice` (passed through `ContentImages::create` and
`ContentCaches::create`); `createImageEntry` queries the format properties and refuses unsupported formats before
`vkCreateImage` through the existing upload-failure path.

**Tests.** `VkBackendTest.ATextureFormatIsUploadableOnlyWhenTheDeviceBacksSamplingAndTransfer` pins the exact required
mask and the refusal of each missing bit and 0.

### 3.6 F6 (P2, performance) — per-pass and per-claim compatibility copies on the recording path *(fixed)*

**Evidence.** `PassTarget::forTarget` / `forWindow` copied `RenderPassCompatibility` (including its two format vectors)
on every claimed pass; `TargetTable::ensureLocked` built a fresh `TargetDesc` with `push_back` format vectors on every
call; and the caller copied `TargetInstance::desc` per call. On a steady frame with several passes that was multiple
small heap allocations per pass for values owned by the target record or the window.

**Why.** The recording path runs per frame and should allocate only for genuinely new content (`G10` / N1); the record
and the window already own stable compatibility values whose lifetime covers the claimed pass.

**Fix.** `TargetObjects::compatibility()` returns `const RenderPassCompatibility&`. `PassTarget` stores a borrowed
`const RenderPassCompatibility*` pointing at the record's `desc.shape` (the handle already keeps the record alive) or at
`WindowTarget`'s cached compatibility; `WindowTarget` refreshes that cache on swapchain format changes
(`refreshCompatibility`). `TargetTable` reuses `wanted_scratch_` under `map_mutex_` (clearing vectors in place so
capacity persists) and calls `planTarget(images.desc, images.built(), wanted)` directly instead of copying the record's
descriptor.

**Test.** `VkContentTargetTest.APassTargetBorrowsTheRecordsCompatibilityInsteadOfCopyingIt` asserts the handle's
compatibility address equals `&record->desc.shape`.

### 3.7 F7 (P3, performance) — repeated vertex/index buffer binds were reissued per draw *(fixed)*

**Evidence.** Every content draw reissued `vkCmdBindVertexBuffers` and `vkCmdBindIndexBuffer` even when consecutive draws
read the same uploads and the pipeline/descriptor state was unchanged. A command buffer keeps those bindings across
draws and pipeline binds, so the second bind was redundant state traffic.

**Why.** The same rule N9 already applies to dynamic state applies to buffer bindings: a state command is issued only
when the state changes. The byte size of two commands is small, but it sits on the per-command recording path and the
existing `RecordingNumbers` witness makes the claim checkable.

**Fix.** `ContentDraw` shadows the bound vertex-buffer list/offsets and index buffer; it issues binds only when they
change, and `beginFrame` resets `recorded_` and clears the stored bind lists in place. `ContentDraw::bufferBinds()` and
`RecordingNumbers::buffer_binds` (`DeviceReports.hpp`, filled in `FrameDriver::recordingNumbers`) expose the count.

**Test.** `VkContentDrawTest.ARepeatedBufferBindingIsNotIssuedTwice` measures one-draw and two-draw frames; the second
draw adds no buffer bind (`two_draws == one_draw`).

## 4. Checked and kept

- **`WindowTarget::compatibility`'s value now cached, not rebuilt per call** is safe because every swapchain creation
  path calls `refreshCompatibility()` after assigning `format` (including the constructor's default), so a format
  change rebuilds it once and `PassTarget`'s borrowed pointer stays valid for the device's lifetime.
- **Target records remain pinned for the claimed pass** (`PassTarget` shares ownership of the `TargetObjects`), which is
  what makes the borrowed `desc.shape` reference safe across a mid-frame host release.
- **Stand-in shared state is still one entry per kind** in the published table; only the unpublished copies are per
  batch. Retiring a competing completed copy reuses the existing park/release path, not a second destruction route.
- **`samplerMirrorClampToEdge` is queried and enabled only when offered**: devices without it still initialize, and the
  refusal stays reachable through the existing skipped-sampler diagnostic code (no new frozen code).
- **`StateMapping::polygonMode(mode)` (one-argument)** is kept as the pure one-to-one mapping for non-recording callers
  and tests; the recorder uses the legal-mode overload, so no signature break for internal test callers.
- **`ContentImages::create` now takes the physical device** as an internal parameter (the shell/exposure boundary is
  unchanged); no public SDK header was touched.
- **Frozen diagnostic codes, ABI and `Handles.hpp`** are unchanged; all 18 static gates stay green.

## 5. Verified

- `vn_plugin_gfx_backend_vk` + `test_vk` build clean (0 errors, 0 warnings from the plugin).
- `test_vk`: **331 cases / 50 suites** (330 passed, 1 environment skip - `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels`,
  the allocator address-recycling skip on this machine). New/updated cases: `CoreTargetPlanTest.ADepthPromotionChangeRebuildsTheTarget`,
  `VkDeferredTest.ADepthPromotionChangeAfterTheBuildRebuildsThePicture`,
  `VkStandInTest.ADriverGetsItsOwnPendingStandInUntilTheFirstCopyCompletes`,
  `VkContentDrawTest.AMirrorClampSamplerIsServedOnlyWhenTheFeatureIsEnabled`,
  `VkStateMappingTest.PolygonModesAndTopologiesMapOneToOne` (extended),
  `VkBackendTest.ATextureFormatIsUploadableOnlyWhenTheDeviceBacksSamplingAndTransfer`,
  `VkContentTargetTest.APassTargetBorrowsTheRecordsCompatibilityInsteadOfCopyingIt`,
  `VkContentDrawTest.ARepeatedBufferBindingIsNotIssuedTwice`.
- 18 static gates green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`,
  `check_include_hygiene`, `check_comment_blocks`, `check_api_style`, `check_export_annotations`,
  `check_diagnostic_formats`, `check_vk_exposure`, `check_vk_bindings`, `check_vk_buffer_creation`,
  `check_vk_dynamic_states`, `check_vk_layout_literals`, `check_vk_limits`, `check_backend_abi`,
  `check_header_symbols`, `check_public_docs`.

## 6. References

- Code: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/{TargetPlan,TargetTable,ContentImages,ContentPlanner,ContentCaches,ContentDraw,PassTarget,WindowTarget,TargetObjects,StateMapping,DeviceReports}.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/{TargetPlan,TargetTable,ContentImages,ContentPlanner,ContentCaches,ContentDraw,DeviceLifecycle,PassTarget,WindowTarget,FrameDriver}.cpp`.
- Tests: `tests/test_vk/{BackendMechanismTest,DeferredTest,StandInTest,ContentDrawTest,StateMappingTest,BackendTest,ContentTargetTest,CMakeLists.txt}`.
- Design: `.ai/design/vk-backend.md` §2.6 / §2.18 / §2.20 / §2.21 / §2.27 / §4.3 / §5.3 N9.
- Registry: `/usr/share/vulkan/registry/validusage.json` (`VUID-VkSamplerCreateInfo-addressModeU-01079`,
  `VUID-vkCmdSetPolygonModeEXT-fillModeNonSolid-07424`, `VUID-vkCmdCopyBufferToImage-dstImage-01997`,
  `VUID-VkImageViewCreateInfo-usage-02274`).
- Prior pass: `graphics-2026-12-23-review-53-class-structure-main-body-and-best-design.md`.
