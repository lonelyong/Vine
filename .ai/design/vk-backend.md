# the vk backend: a render backend straight onto Vulkan

> **Status**: current
> **Last verified**: 2026-12-30
> **Scope**: the `gfx_backend_vk` plugin (registered as `"vk"`) — a **straight-to-Vulkan** implementation of `RenderBackend`: device and queues,
> targets and windows, content drawing, the device memory pool, the pipeline cache, reports and diagnostics. It does **not** cover the SDK seam itself (see `graphics-*`)
> or the retired reference backend (record: `vsg-backend.md`).
> **Sources**: `src/plugins/gfx_backend_vk/include/vine/backend_vk/**` (the contract), `tests/test_vk/**` (behaviour),
> `scripts/check_vk_exposure.py` (the exposure boundary), `scripts/check_vk_layout_literals.py` (the layout spelling),
> `scripts/measure_graphics_claims.py` (re-derives the case / suite counts quoted here)
> **Backlog**: `../backlog/graphics.md`
>
> **Numbering**: this page's `F#` / `C#` / `R#` / `N#` / `P#` / `D#` / `T#` are **this module's** stable ids; an audit finding is written
> "audit `F#`" and a backlog entry "backlog `T#`" — the three sets never stand in for each other.

## 1. Overview

### 1.1 Problem and background

- The SDK's shared mechanisms (`vine/graphics/`) are written for an implementation that does not share the engine's machinery: this plugin's path is **straight onto
  Vulkan** (its own `VkInstance` / `VkDevice` / pipelines), with no scene graph between it and the driver. That path is what the seam's neutrality is judged against
  (`graphics-architecture.md` 2.9, `check_vk_exposure.py`); the second **family** (D3D12) is the next reader and is a plan with a directory, not a wish.
- It consumes the seam, not the engine: what to draw comes from `FrameDescription`, how to draw it from this backend. That is what lets `test_vk` drive it directly
  (the plugin is a MODULE and the test compiles its sources) **with no window**.
- Status: every milestone is landed; among the industry-standard audit's findings (F1–F13, 2026-11-14) the resource and
  cost-model items (audit F1 / F2 / F4 / F7 / F8 / F12) are landed. Behaviour is pinned by `test_vk` **443 cases / 62 suites** (2026-12-31; excluding `HostWindowReadTest.*` 440 cases / 61 suites, 438 pass and 2 environment skips in the recorded run).

### 1.2 Goals

1. **Specification compliance**: the validation layer is silent (0 VUIDs); every Vulkan call's failure shape is classified, not "it does not draw".
2. **Comparable**: a frame's rendered region is read back and compared exactly (`Probe` cases in `test_vk`), so "the seam is implemented" is a measurement rather than a
   coincidence.
3. **Diagnosable**: capabilities report only what is actually enabled; every refusal is "one report per episode" (`ReportOnce`); a missing report field is **not 0**.
4. **Industrial resource and cost model**: a device memory pool (one session, one block, one pool), a descriptor-set cache, a constant ring (dynamic offsets),
   a per-session and a cross-session pipeline cache, and a device clock.
5. **Checkable boundary**: no `Vk*` appears in the plugin shell; Vulkan shapes exist only in `internal/`; the only escape hatch is
   `support/Handles.hpp` (`vkHandles()`), and the frame path does not use it.

### 1.3 Non-goals

- **Several frames in flight** (audit F5): one `submit` + `fence wait` per frame is the **current contract choice** (§2.3); changing it would touch the SDK's "read when drawn"
  and needs an ADR; it is recorded in the backlog, not in the code.
- **A dedicated transfer queue / queue-family ownership transfer** (audit F11): the gain under the synchronous submission model is tiny (`G8`).
- **`VMA`**: no third-party dependency; the hand-written pool already covers today's consumers (§2.4, `MemoryAllocator`).
- **Wayland** (backlog T13): **NOT served** - there is no Wayland branch (`instanceExtensions()` answers
  `VK_KHR_xcb_surface` + `VK_KHR_xlib_surface` on Linux, and `WindowSystem` is one file with a per-platform branch: X11 and Win32), so a Wayland-only
  host gets `UnsupportedSurface` from every window target and the session runs off-screen. Measured 2026-11-28 on a
  host that has both `DISPLAY` and `WAYLAND_DISPLAY`: with `DISPLAY` unset the `Probe` window cannot be brought up
  (`windowing::createWindow()` answers "no X display is reachable (is DISPLAY set?)") and all eight `test_vk`
  window/probe cases SKIP, because the instrument connects with `xcb_connect` - so the off-screen path itself is
  covered and the TRANSITION (a window refused, then frames on) is not.
  The two SERVED branches are measured on hardware - X11 through `XGetImage` and Win32 through a `PrintWindow`
  compositor read, one shared instrument for `WindowPresentTest` (2026-11-23).
- **Becoming the default backend**: the gate is in `../decisions/ADR-2026-11-14-vk-becomes-the-default-target.md`. **This backend is the one the application names
  today** — `app_shell`'s `chooseRenderBackend()` states `"vk"` (`VN_RENDER_BACKEND` overrides it) — and that is a host decision, not a verdict from the switch gate:
  the registry has **no** default to switch (an unknown name answers null, and several registered with none stated is a refusal that lists them —
  `appfw-render-surface.md` 2.4 and its `D7`). What the gate still wants is the Wayland ANSWER (serve it, or record that a
  Wayland-only host runs off-screen - backlog T13) and a performance reading it accepts (backlog T35), so Windows does not
  ship before them.

### 1.4 One-paragraph conclusion

**A session = one device + one memory pool + one pipeline cache; a frame = one command buffer + one submission + one fence wait; and every capability, every refusal
and every cache has a witness a test can read.**

## 2. Design Points

### 2.1 The two halves: the shell exposes only the seam, Vulkan lives only in internal

- **What it is**: `shell/` (`Plugin`, `BackendFactory`) names `RenderBackend` / `RenderBackendFactory` only; `internal/` is where Vulkan lives; `support/Handles.hpp` is
  the only door that hands `Vk*` out (to tests / tools).
- **Why**: `G1` (each concept in its place) + `G2` (dependencies point one way: `internal` → SDK → `base`, and `shell` does not depend back on Vulkan types). It also makes
  "replace vk with another implementation" a plugin swap rather than an SDK change.
- **Boundary**: `scripts/check_vk_exposure.py` is the gate (V2 the SDK's backend face, V4 the plugin shell, V5 the SDK's prose, V6 the
  plugin-internal unit names, E1 the frame path, E2 the seam-free low-level units) and it
  runs with ctest.
- **The low-level half**: `MemoryAllocator`, `PipelineCacheFile`, `WindowSystem`, `ReadbackStaging`, `HostBuffer`, `ImageResource`, `Handles` and `BarrierPlan` **do not include
  `vine/graphics` at all** (~3.7k lines) — they are candidates for "a tool may use them without the seam", and E2 pins exactly that. No **external** consumer uses
  them today (`G8`), so they are **not pulled out into a library**: pulling them out would only move code, the boundary is already here; once a consumer that bypasses
  `graphics` exists, cutting them out is a move rather than an excavation. `ShaderCompiler` includes one seam header (`ShaderAbi` for `ShaderStage`), so it is not
  in this group - and `ImageLayout`, the one Vulkan-flavoured input `BarrierPlan` used to take from the SDK, is **this module's own type** since 2026-11-23
  (`internal/ImageLayout.hpp`, backlog T15 closed). `BarrierPlan` joined the group when `loadOpOf` / `storeOpOf` - its last seam dependency, `AttachmentPolicy` -
  moved to `DynamicRendering`.

### 2.2 The device is session semantics, and loss is the first kind of failure

- **What it is**: `initialize()` / `shutdown()` are idempotent; `initialized()` turns `false` after `VK_ERROR_DEVICE_LOST` and frames are skipped instead of touching the
  device; the rebuild path is fixed at `shutdown()` + `initialize()`.
- **Why**: `G4` (failure modes written into the type / contract) + `G11` (one failure can be located). Device loss is not "a frame failed" but **the session is over** —
  treating it as a frame error makes the host retry on a dead device until the process ends.
- **Boundary**: `noteDeviceLost` is the single classification point (queue submission, acquire and present all go through it), one report per episode.

### 2.3 One submission per frame: synchronisation bought for determinism

- **What it is**: `executeFrame` records one command buffer → submits → waits on its own fence → readback / release can happen right after that call; `prepareFrame`
  exceptionally allows **one transfer-only** submission (ADR-2026-11-14-prepare-may-submit-transfers).
- **Why**: `G3` (the flow reads in one pass) + `G11` ("read when drawn" means neither the tests nor the host has to guess the ordering). The price is written here: the
  **host and the device are serialised**. Measured (lavapipe, 60-frame benchmark): one `renderFrame()`'s wall-clock median is **8.63–8.94 ms** and the same frame's device
  time **7.95 ms**, so the difference of **≈0.7–0.9 ms is the host side** ⇒ **the device is the bottleneck (about 90%)**, not the host. The ceiling on the gain from
  several frames in flight is therefore `max(host, device) ≈ 7.95 ms` (about 10%), and the price is changing the "read when drawn" contract — the decision and the
  arithmetic are in `../decisions/ADR-2026-11-15-vk-keeps-one-frame-in-flight.md`.
- **Boundary**: a synchronous frame is **one reason release became cheap**, but no longer the only one: release now goes to the retirement queue (§2.15), so "no idle
  needed" is the queue's guarantee (witnessed by `device_waits`), not an accident of timing. Breaking "one submission per frame" would still change release and readback
  together, so it needs an ADR rather than deleting one `waitForFence`.

### 2.4 The cost model: four items per frame, each with a witness

- **What it is**: a frame's constants go into **one** persistently mapped ring (`MemorySlice` + `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC`); descriptor sets are cached
  by **the resources they bind**; geometry / instance streams, programs and pipelines are cached by **identity**; device memory comes from **one session-level pool**.
- **Why**: `G5` (a change stays inside the module) + `G7` (the complexity is absorbed, not pushed to the caller) + `G10` (counts, lifetimes and layouts are measured).
  The old shape built and destroyed a buffer and its memory per draw per frame and allocated a set per draw per frame; measured, it moved the steady-state median from
  9.03–9.23 ms to 8.16–8.30 ms (−10%).
- **Boundary**: each of the four has a readable witness — `Device::contentCacheCounters()` (`ring_builds` / `set_builds` / `sets_live`), `Device::contentPipelines()`,
  `Device::memoryStats()`, `Device::pipelineCacheReport()`. **An optimisation without a witness has not landed.**
  The per-frame ring is split by owner (`material` / `packet` / `draw` slices, F8), the frame head resolves each material
  declaration once (`FrameHead::Material`, F8) and `RecordingNumbers::material_packs` counts one pack per material entry
  per frame, while `RecordingNumbers::content_set_reuses` counts the draws that reuse a material entry's content
  descriptor set for the pass' shadow pair (F9). `RecordingNumbers::program_resolutions` / `pipeline_resolutions` count
  the program and content/full-screen-pipeline lookups that actually reached the device tables from the frame head:
  one per distinct recipe per head, not per command, and a refused recipe is memoized too. Repeated chunk draws
  therefore share the packed block, its ring slice, its descriptor-set lookup and its compiled pipeline resolution.

### 2.5 Content identity, never content comparison

- **What it is**: a row is keyed by the value's OWN IDENTITY where the value has one - a geometry by
  `GeometryDescription::ref()` (the geometry's `NodeId`, its revision), a program by `ShaderProgramDescription::ref()` plus the variant bits, a texture by
  `Texture::ref()` (`TextureId`, its revision) - and by `StreamKey` = the `Buffer`'s address + revision for uploaded bytes, the one table whose value names no
  identity; `releaseContent` only empties the matching streams (leaving a hole) and the next frame fills the holes only. Every entry **names** the value its key
  is, through a `wptr` of it (`StreamEntry::source`, a geometry entry's source, a program entry's source, a texture entry's source), and a lookup is a map find
  plus a failed-entry check: no lookup compares a value against the row it found, because the key already says which value it is
  (`../decisions/ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md`).
- **Why**: `G5` (the cache key is identity, release leaves a hole, no traversal to compare) + `G1` / `G4` (one answer per question: a generation-checked id
  says WHICH value, the weak handle says WHETHER it ended) + `G10` (one release, one upload, not one rebuild).
- **Boundary**: the identity is minted and moved by `ContentRegistry` - a released slot's generation moves on and a wrapped generation retires the slot - so two
  values that lived at one address are two keys, and the row for the first can never be found by the second: the address-vs-identity guard every lookup used to
  carry is DELETED rather than documented (`C8` is now the key itself). The upload table is the exception, because a `Buffer` names nothing: there the weak handle is
  what keeps the address honest, and a fresh `Buffer` starts at revision 0, so an entry keyed by a predecessor's address used to answer for the new object's
  bytes **silently** - the revision check passed. The liveness half (why a weak handle and not a share) is
  `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`.
- **The unit of residency is the uploaded bytes, not the reader** (`T74`, `G1` / `G6`): one `StreamEntry` per `(Buffer, revision)` owns one `VkBuffer` and the
  whole buffer's bytes; a geometry entry holds `ChannelBinding` / `IndexBinding` **shares** - where in that upload it reads (`offset`, `first_index`, counts) -
  so an edit uploads exactly the buffers whose identity moved, two geometries reading one arena copy it once, and the instance stream is one more reader of
  the same table rather than a second mechanism. The slice is NOT part of the key: it is the reader's view, and keying by it would upload one arena once per
  segment (`VkResidencyTest.TwoGeometriesReadingOneBufferShareOneUpload`, `AnArenaSlicesOneUpload`, `AShapeEditPaysOnlyForTheBufferThatChanged`).
- **A table takes the ref at its word** (`G1` / `G4`): a row is found by `(id, revision)` and re-checked only against the
  UPLOAD's key - `(buffer, revision)` per binding - so a byte edit, an announced release and a hole whose buffer moved on
  are "not current", and nothing else is. The row's DECLARATION (offset, count) is deliberately not compared: a report
  that goes backwards is refused by the SDK (`Geometry::setRevision` / `Buffer::setRevision` / `Shape::setRevision` throw
  `std::invalid_argument`), so a host cannot re-describe an identity with another value. Repairing a repeated ref in the
  geometry table alone was tried and REJECTED (`D16`), because the value half cannot be compared there; the SDK now makes
  the hazard impossible at the reporting boundary. What a table does check itself is BOUNDS: a description with more
  channel slots than the row holds is re-resolved, never read past the end.
- **Withdrawal**: an entry ends two ways - the host's announcement (`releaseContent(Buffer)`, `releaseContent(Texture)`, and
  `releaseContent(Geometry)` / `releaseContent(ShaderProgram)`, which name the value the object has CACHED - a read, never a description built to find a key), and the
  frame end at which nothing **outside the table** can ask for it any more (`StreamCache::sweepUnheld`, called from `endFrame` after `sweepUnheldGeometries` dropped the
  bindings). For an upload that question is the bytes' own answer (`StreamEntry::sourceIsStale`: the buffer ended, or it moved past the entry's revision), which is
  why an upload holds a **lease** of the buffer and not a share: a share would keep the buffer alive for as long as the entry exists, so "the host let go" could
  never be observed, and a second device's entry would look like an outside holder. A binding that still names such an entry can only read the
  PREVIOUS revision, so it is not a reader: withdrawal clears every binding that names it COPY-ON-WRITE (`withdrawStream`
  runs `clearBindings`, the body `dropUploads` uses for the same reason) and ends the entry - from a stale lookup, a host
  release or the frame-end sweep alike - which is what makes an edit no later frame draws leave no `VkBuffer` behind. It is the only arm an instance stream has - its reader is a
  command that lives one frame - and the revision half is what keeps a host that edits its instance buffer every frame from leaving one upload per revision behind
  (`VkResidencyTest.AnInstanceBufferEditedEveryFrameLeavesOneUpload`, `AnEditNoFrameDrawsLeavesTheSupersededUploadBehindAtOnce`). Cost: one walk of the stream
  table per frame, O(entries), under the lock `endFrame` already takes; the binding clear runs only for an entry that IS stale, one entry copy per geometry that
  named it (`../decisions/ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end.md`). A host release also cancels matching
  PENDING copies in every batch (`dropUploads`): they are erased, their bindings already cleared, and their
  device-local buffers parked, so a later `batchCompleted` cannot publish bytes the host released; `ContentImages` counts
  every dropped resident/pending row in its `released` progress figure.
- **A refused fill is remembered WITH ITS CAUSE** (`G11`): `StreamEntry::failed` records the revision an upload failed
  at, so a broken stream answers null from then on - one report, no second allocation or copy - exactly as
  `ProgramEntry::failure` and `GeometryEntry::failure` keep the failed compile's / geometry fill's sentence for every
  later lookup. `FrameAdmissions` also caches a geometry refusal with that sentence per head, so a later command of the
  same head receives the same `why` without asking the residency table or the cache again. A NEW revision is new bytes,
  so it retries there, and a host's `releaseContent(Geometry)` forgets the refusal of every buffer its shape reads.

### 2.6 Shape vs extent: a resize does not recompile a pipeline

- **What it is**: the ATTACHMENT SET is decided by the **shape** (colour / depth formats, sample count); images and views by the **extent**. `planTarget`
  therefore answers Rebuild / ResizeInPlace / Repair (`TargetDecision`; this module's `TargetPlan.hpp` is the unit, `planTarget` the verb). `Repair` is only
  the unusable extent (`SizeUnknown`): a never-built record has no attachments and answers `Rebuild` (the former
  `Repair/Bootstrap` branch was removed rather than overridden in `TargetTable`).
- **Why**: `G1` (shape and size are two concepts) + `G9` (a new format or sample count only extends the shape table) + `G10` (a resize pays no recompile).
- **Boundary**: `ResizeInPlace` keeps the shape, and the shape is the WHOLE pipeline key half that describes the attachments; `Rebuild` is the only path that changes
  it. Nothing is created per attachment set any more, so a load op cannot split the set into variants (see §2.7 and `F4`).
  **Depth readability is a build input beside the shape** (`TargetDesc::sampled_depth`): a promotion change
  decides whether a multisampled target owns a resolve picture and whether a full-screen source binds a depth at all, so
  `planTarget` answers `Rebuild` when only that bit moved - extent and formats equal - and the rebuild keeps the
  pipelines. Witness: `CoreTargetPlanTest.ADepthPromotionChangeRebuildsTheTarget` and
  `VkDeferredTest.ADepthPromotionChangeAfterTheBuildRebuildsThePicture`.

### 2.7 Barriers are one table, not scattered calls

- **What it is**: `BarrierPlan.hpp` (`stateOf` / `barrierBetween` / `recordBarrier` / `transitionImage`) maps this
  module's `ImageLayout` (a "purpose") into Vulkan's layout + stage + access; every transition goes through
  `barrierBetween`, and `recordBarrier` is the ONE place that names `vkCmdPipelineBarrier2`.
- **Why**: `G1` (one definition, one owner) + `G11` (a synchronisation mistake has exactly one place it can be made, and both the tests and validation point there).
- **Synchronisation 2**: the stage masks travel ON the barrier (they are two rows of the table), so no call site passes a
  stage pair of its own and no site can pair a layout with another row's stages. The Vulkan-1.0 form is not kept - the
  floor is 1.3 and the `synchronization2` feature is enabled and required (`vk.init.device_features_missing` otherwise).
  A sampled image's row states BOTH graphics stages (`VERTEX_SHADER_BIT | FRAGMENT_SHADER_BIT`), because the content
  and full-screen set layouts declare their sampler bindings for both (a vertex-stage fetch must not race the transition).
- **Dynamic rendering, and the dependency it does not insert**: since the attachments are stated on the command buffer
  (`vkCmdBeginRendering`), there is no render pass to move them from `initialLayout` to the subpass layout and no subpass
  dependency to order two passes into one image. `DynamicRendering::beginRendering` does both: one barrier per attachment
  from the layout its owner records to the rendering layout, INCLUDING a barrier between two identical states (that is the
  execution dependency), then the instance. `TargetObjects::beginPass` / `WindowTarget::beginPass` are the two call sites; the
  layout bookkeeping is theirs (see `F4` and `P15`).
- **Two depth images, two layouts; a borrowed depth is a dependency, not an exception**: the depth ATTACHMENT and the picture
  it resolves into are two ROLES (`PassAttachmentSet::depth` / `depth_picture`), because a reader sampling the picture moves only
  the picture - a multisampled image may not be sampled at all, so stating the picture's layout for the sample buffer is an illegal
  barrier (`VUID-VkImageMemoryBarrier2-oldLayout-01211`, measured). On a SINGLE-SAMPLED set the two names resolve to ONE
  image, which therefore has ONE record (`TargetObjects::depthPictureLayout`) and the `depth_picture` role is simply
  absent, so the next pass transitions it back (`VkShadowTest.ASingleSampledMapDrawnAgainStatesItsDepthAgain`). A `shareDepth`
  target states the LENDER's record for that image - one image, one layout record, observed WEAKLY by the borrower
  (`TargetObjects::depth_lender`) while the claiming frame's `PassTarget` keeps the lender strong until the pass ends
  (a self-borrow or a borrow of a lender that itself borrows is refused, and the extent check reads the built
  lender's record) - with the borrow indirection inside the record's own accessors - and the barrier that follows
  transitions nothing and is recorded for exactly that reason: it is the execution dependency between the lender's pass and the
  borrower's LOAD. A failed frame logs the lender's previous record before a borrowing pass opens and restores it from the
  frame's rewind log (in reverse order when several moves touched the record); `resetLayouts()` resets only the set's own
  records, never the lender's.
- **Layouts are RECORDS, not derivations**: every image of an attachment set has one `ImageLayout`, written by the command that
  moves it (`TargetObjects::color_layouts` / `multisample_color_layouts` / `depth_layout` / `depth_picture_layout`, and
  `WindowTarget`'s per-image record) and read by the barrier that states where it starts. `TargetObjects::beginPass` only picks
  WHICH record belongs to which role - it computes nothing - so the two answers an image used to be able to acquire ("the
  attachment is never sampled", "the picture was sampled") cannot disagree, and the shape that produced both halves of `P15`
  is no longer expressible. The two READBACK verbs are deliberately not movers: each reads one image and puts it back in the
  layout it found, so a device verb changes no record. `fresh` stays as the one SET-level, atomic MIRROR of "no record
  differs from Undefined", because it is the only form of that fact a reader outside the frame gate may take.
- **A MOVER IS ONE CALL, NOT TWO**: `BarrierPlan::transitionImage` records the barrier AND writes the record it read it
  from, and `TargetObjects::transitionDepthPicture` is the same verb where the record is reached through the
  borrow/resolve indirection. Before this, every site assembled the pair by hand (`barrierBetween(stateOf(record), …)`
  then `record = to`), which is the shape that shipped VUID 09588 and 09592: the barrier and the record drifted and the
  next pass stated a layout the image had never been in. A new mover calls one of those two verbs; a caller that needs a
  same-layout dependency (two passes into one attachment) is `BarrierBatch::order`'s job (see `beginRendering`), not theirs.
- **A LAYOUT IS ONE SPELLING, AND EVERY COMMAND THAT NAMES ONE READS THE TABLE**: the barrier is not the only command
  that states where an image is - the rendering attachment info (`imageLayout` / `resolveImageLayout`), a descriptor's
  `imageLayout`, a copy's layout argument and an image's creation `initialLayout` name one too, and each used to spell a
  raw `VK_IMAGE_LAYOUT_*` constant of its own (fourteen places in seven files when the seam was audited). They
  now read `stateOf(...).layout` / `transferReadState()` / `transferWriteState()` - and a consumer that repeats the value
  (a draw's texture slots) takes it once - so a row and its consumer cannot drift, and
  `scripts/check_vk_layout_literals.py` (ctest `vk_layout_literals`)
  fails the next literal placed outside `BarrierPlan.{hpp,cpp}`. The WRITE-BACKS stay with their callers
  (`TargetObjects::beginPass` / `WindowTarget::beginPass` store the USAGE after the instance opened): that is the pass
  model's role→usage rule, and the Vulkan layout behind it still lives only in the table. `ReadbackStaging` is the one
  consumer outside the frame path: it records the copy in the caller's `transferReadState().layout` because the unit
  names no render-seam type at all (`C10` / E2).
- **LOAD AND STORE ARE PER ATTACHMENT, AND THE STORE IS DERIVED WHERE THE RESOLVE IS KNOWN**: `PassAttachmentOps` carries one
  `ResolvedAttachment` (the seam's `LoadOp` / `StoreOp` plus the clear value) for EACH colour attachment and one for depth,
  and `beginRendering` DOWNGRADES a resolved role to `DontCare` - a multisampled pass' sample buffers, and a depth that
  resolves, are content nobody can read afterwards, so keeping them is bandwidth nobody buys. **WHICH PASS RESOLVES IS THE
  FRAME'S ANSWER** (`resolvesSampleBuffers`): `TargetObjects::beginPass` states the `picture` (and `depth_picture`) role
  only for the LAST writer of the target this frame, a fact the frame head settles over its claimed passes
  (`PassTarget::hasLaterWriter`). Keying the resolve on "this target is multisampled" - true of EVERY pass into it -
  made each pass resolve and store its samples `DontCare` while the next pass LOADed them, i.e. blended onto content
  nobody wrote; an immediate-mode driver hides that (the bytes survive), a tiler does not.
  `resolveAttachmentOps` is the
  one rule that turns `AttachmentPolicy` (the group flags, plus the per-attachment `color_ops` / `depth_op` an author states)
  into those entries; the neutral ops are mapped by `DynamicRendering`'s `loadOpOf` / `storeOpOf`, which is what makes those two
  rows live instead of a second conditional inside the recorder. **A pass that announces NO policy clears NOTHING**: a
  later pass into a set that already holds a picture LOADs it, and only a fresh set falls back to `Clear` (there is
  nothing to keep). Reading nullopt as "clear both" wiped the demo's deferred result and every later window pass.
  **WHAT A LOAD MAY KEEP IS FRAME-SCOPED FOR SAMPLES**: an off-screen SINGLE-SAMPLED set answers `holdsPicture()` from its
  own record (its picture spans frames), a window answers `FrameRecording::window_written` - what THIS frame has already
  drawn, because the acquired image's earlier content belongs to the presentation engine - and a MULTISAMPLED set asks
  `FrameRecording::targetWritten` for the same this-frame fact. A multisampled set's last writer of every frame resolves
  its sample buffers and stores them `DontCare` (`resolvesSampleBuffers`), so the samples never cross a frame: the first
  pass of a new frame has nothing to load and turns a stated `Load`/`depthOnly` into Clear, while a later pass of the
  same frame still loads the samples the earlier pass stored (the same-frame case is pinned by
  `VkMsaaTest.ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew`; the cross-frame case by
  `VkMsaaTest.AFirstPassOfAFrameDoesNotLoadSamplesAnEarlierFrameDiscarded`). So the frame's FIRST window pass and a
  multisampled set's first pass clear both attachments whatever they state, and from then on a later pass' stated colour
  clear CLEARS like any other dimension (nothing is refused - the retired backend's scissored `vkCmdClearAttachments`
  refusal did not carry over, `D15`).
  **A CLEAR IS A LOAD OP OVER THE WHOLE ATTACHMENT** (the instance's render area is the target's), which is why a HUD
  that wants a reset only inside its rectangle writes depth there instead (SDK `AttachmentPolicy` /
  `AttachmentPolicy::depthOnly()`).
  Witness: `VkWindowPresentTest.ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy` (`T24`).
- **A pass states four ROLES, not thirteen fields**: `PassAttachmentSet` is `color` (the images rendering writes), `picture`
  (their resolve targets), `depth` and `depth_picture` (`DynamicRendering.hpp`). A role with one image is a `PassImage`
  value (image + view + its record), a role with one image per colour attachment is a `PassRole` of three parallel spans -
  three and not one array of structs because a full-screen draw binds the views as ONE contiguous `VkImageView` span, and
  converting per pass would allocate on the recording path.
- **Boundary**: the table covers the FIVE purposes `ImageLayout` states (Undefined / ColorAttachment / DepthAttachment /
  ShaderReadOnly / Present) plus the two a device verb needs (`transferReadState()` / `transferWriteState()`, kept out of the
  enum because a readback or an upload is not something a pass declares); a new purpose is one more row, not one more inline barrier.
  An ATTACHMENT row states the read side of its access as well as the write side, because under dynamic rendering the
  LOAD (and a blend's destination read) has no implicit ordering.
- **ONE DEPENDENCY PER PASS ENTRY, AND THE SUBMISSION IS 1.3 TOO**: every attachment barrier a pass needs is stated in a
  single `VkDependencyInfo` (`recordBarriers`), so a seven-attachment multisampled set is one command with seven barriers
  (`BarrierBatch` is the same batching for a pass' sampled-source moves). The queue follows the same rule: the frame
  submits through `vkQueueSubmit2`, the wait stage travels on the semaphore, and no 1.0 stage mask is paired with a 1.3
  command buffer. The clock is the one place where a stage is chosen for a REASON rather than by the table: a frame's
  start takes no wait, every other boundary waits for `ALL_COMMANDS` (see F13 and P18).

### 2.8 Honest reporting: absent is not zero, one report per episode

- **What it is**: a missing `timing` in `FrameReport` means "this card does not report a clock", not 0; the same holds for `PrepareReport`, `FrameCounters`,
  `memoryStats` and `pipelineCacheReport`; every "cannot" has its own `ReportOnce`.
- **Why**: `G4` (a field says what it is) + `G11` (the host can tell "did not happen" from "happened and was 0").
- **Boundary**: `ReportOnce`'s `rearm` is called at the place where the condition ends, not cleared wholesale at shutdown (otherwise the next session's first refusal
  would be swallowed by the previous session's silence). A set of episodes is indexed by its cause enum, so `rearmAll` is the enum's walk and not a second list (§2.31).

### 2.9 The location is the host's, the format is the backend's

- **What it is**: `DeviceDesc::cache_directory` is a **creation input** (the host says where files may go); `PipelineCacheFile` says what the file looks like
  (`[magic][format][key][size][blob]`, the key = vendor / device / driver / API / `pipelineCacheUUID`). When the host passes nothing, the plugin uses its own application
  data directory as the default in `Plugin::load`; neither = no persistence.
- **Why**: `G1` (ownership) + `G2` (the SDK does not know the cache format and the backend does not know the user's paths). Putting "where user files go" into the backend
  makes the render layer take a product decision for the application; putting the cache format into the SDK makes the seam know about Vulkan.
- **Boundary**: the cache is an optimisation, not correctness: an unreadable file, a driver rejection and a missing directory all mean a cold start only.

### 2.10 The test is half the contract

- **What it is**: `test_vk` compiles the plugin's sources and drives the device with no window; `tests/BackendSeamTest.cpp` is the conformance suite every backend's
  build carries; and key guards are proven load-bearing by **mutation batteries** (turn it off and the matching case must go red).
- **Why**: `G11` (the module is testable on its own and a failure can be located). A windowless test puts CI and the desktop on the same path.
- **Boundary**: `test_vk`'s device cases **skip** on a machine without a Vulkan device instead of failing (the environment is not the contract).

### 2.11 One `Device` object = one session pool (`G1` / `G8`)

- **What it is**: this plugin's `Device` is both the **device pool** and **its own session**: one `VkInstance` / `VkPhysicalDevice` / `VkDevice` / graphics queue, one
  device-level content cache and target table, one `SubmissionTimeline` + `RetirementQueue`; `createFrameDriver()` lends an additional `FrameDriver`.
  `RenderDevice::executor()` answers the device's own driver.
- **The frame machinery** lives in the driver — command pool / fence / timestamp pool / frame books / `FrameGate` / driver id; the device owns it and destroys it in
  `DeviceCore::close()`; the frame body (`executeFrame` / `prepareFrame` / `frameReport`) is in the driver too, and `Device` keeps three one-line forwards.
  The shared device state lives in `DeviceCore` (`include/vine/backend_vk/internal/DeviceCore.hpp`), which owns the session's life as well — `open()` (the ordered
  bring-up, defined in `src/internal/DeviceLifecycle.cpp`) and `close()` (the ordered shut-down): the Vulkan handles, the memory pool, the content caches, the
  target table (with its build-refusal episodes, re-armed by `open()`), the submission timeline + park queue, the locks and the device-level report episodes. `DeviceWindows`
  (`include/vine/backend_vk/internal/DeviceWindows.hpp`, `src/internal/DeviceWindows.cpp`) is the window half it holds: the window system, the Probe own window,
  the presented targets and the one presentation state `capabilities().presentation` answers from. `FrameDriver`
  (`include/vine/backend_vk/internal/FrameDriver.hpp`, `src/internal/FrameDriver.cpp`) is the first-class per-driver unit that borrows the core. `Device.cpp` keeps
  only the `RenderBackend` facade and its host verbs — `initialize()` / `shutdown()` are the two SDK rules plus the single failure exit over `open()` / `close()` —
  with readbacks in `DeviceReadback.cpp` and reports/test doors in `DeviceReport.cpp` (§4.3).
- **The session seam**: `createFrameDriver()` builds a `FrameDriver` (allowed before `initialize()`, which then starts it; built on the spot on a started device), and
  `releaseFrameDriver()` destroys and forgets it (the device's own driver cannot be given back). The default content program belongs to `RenderFrameExecutor`: each of this
  device's `FrameDriver`s holds its own, and `Device` overrides the call to forward to its own driver.
- **Concurrency**: the device's big lock is `FrameGate body_gate`: a (non-window) frame body takes SHARED, so two drivers on two threads record and submit at
  the same time; a frame outside a window and every host verb (readback / release / default program / release target / create window / diagnostic reads) take EXCLUSIVE
  (they may wait for a frame, they do not race it); `DeviceCore::close()` takes EXCLUSIVE too. **A host verb called from a frame-body thread gets an empty lease**: it answers its own
  refusal value (a read answers `Failed`, a target creation answers `UnsupportedSurface`, a counter answers 0) and reports **one** `vk.device.reentry` (`G4`: a refusal
  must be heard rather than silently continuing). `Device::frameReport()` is the one diagnostic read that runs BESIDE frames: the driver publishes one closed books value
  under `answered_books_`'s lock and reads residency / memory / retirement under their owners' locks, which is what lets a host see what a still-recording driver keeps. The report sink's lock is **recursive**, because a sink may itself call back (a second report from the same thread is
  that `vk.device.reentry`). Around it sits a set of small locks: `timeline_mutex` (`SubmissionTimeline` + `RetirementQueue`, both this module's types, documented as not
  thread-safe with the device supplying their lock, `P4`), one for the allocator, one for the target map, one for the report sink, one for the published capabilities
  (`DeviceCore::publishCapabilities` / `capabilities`: a whole value any thread reads, N6), one for each session's default program and its books. The window half takes
  no lock of its own: a frame or host verb that reaches `DeviceWindows` holds `body_gate` (its bring-up is `initialize()`'s, before any frame), and `capabilities().presentation` reads `DeviceWindows::presenting()`. `presenting_` is a relaxed atomic because that read is askable from any thread (`graphics-sessions.md` N6) while a frame thread pumps the window or a host verb ends it. `FrameTimeline` supports several open frames (a number is minted when a frame opens). Texture staging and replaced images belong to
  their driver by `ContentBatchId`, and a replaced image parks to the watermark. Sampled targets (a full-screen source / a pass input) also take a target lease.
  **Cases**: `VkMultiSessionTest.AFrameBodyDoesNotWaitForAnotherDriversFrame`,
  `VkConcurrentFrameTest.AHostVerbCalledFromInsideAFrameIsRefusedInsteadOfHanging`.
- **Release**: `releaseContent` (five typed overloads: `Geometry` / `ShaderProgram` / `Texture` and the two `Buffer` types; materials keep no per-material GPU state) and `releaseRenderTarget` do not take the body gate: they wait for one cache operation only (the lock the frame head's
  resolution holds), and safety comes from the cache lock + park + the watermark's open-frame rule. An entry in `targets` is a `shared_ptr<TargetObjects>` (a release hands
  the reference to the park, and a frame that already resolved it still holds a valid pointer), `released_nodes` is atomic, and the queue's readers
  (`retirementNumbers` / `frameReport`) take `timeline_mutex` too.
- **Three pieces of frame scratch**: `ContentDraw` is not one object that holds everything but three: `ContentCaches` (**the device**: its one `ContentLock` over the
  three units `ContentPrograms` / `ContentGeometry` / `ContentImages`, with the layouts / pipeline cache those units own), `FrameScratch` (**the driver**: the constant
  ring + its slice cursor, plus a `DescriptorSetCache` member holding the pool, the set tables and the per-draw set), and `ContentDraw` itself (**the recorder**: it borrows the first two and has `beginFrame` /
  `record` / `recordFullscreen` plus its state helpers). `FrameDriver` owns its `scratch`, `recorder` and `planner` (`ContentPlanner`); `DeviceCore` keeps the shared state
  (including `caches`); `createScratch()` is called by `initialize()` once the layouts exist, and on teardown the scratch goes before the caches (the sets' layouts are
  borrowed).
- **Why this shape**: one frame in flight per driver (§2.3) makes "between frames" an **instant**, so release, readback and cache filling can share one machine;
  `ContentDraw`'s `beginFrame` and `ContentCaches`'s `endFrame` resetting the frame state is a direct consequence. Under that premise, splitting it into two objects would only add a layer
  of forwarding (`G8`).
- **Boundary**: two drivers' frame bodies may run at the same time; two frames of the same driver are still serialised by its `FrameGate` (another thread **waits**, a
  same-thread reentry is **refused**, `vk.session.frame_reentry` / `PresentOutcome::Refused`). A window frame takes the body gate exclusively (the swap chain is one device
  resource). Each frame reports what it spent on the cache lock (`FrameReport::locking`: one hold at the frame head + one sample at the frame tail, a constant in the
  steady state with `waits` 0, see `VkFrameHeadTest.AFrameReportsWhatItSpentOnTheCacheLock`). Readback still takes the body gate EXCLUSIVE, so it **waits** for an in-flight
  frame; release does not (R6). The shape and its argument are in `../decisions/ADR-2026-11-15-device-is-a-pool-sessions-own-frames.md`.
- **What would move if the split were taken further** (a starting list, not the split itself): half of `ContentDraw`'s `Impl` is **cache** (modules / streams / pipelines /
  layouts, the device's) and half is **frame state** (the constant ring / the descriptor pool / per-draw UBOs, the session's); `command_pool` and `completion` belong to
  the session; `allocator`, `targets`, `surfaces`, the pipeline cache and `default_program` belong to the device.

### 2.12 Allocation failure is classified in one place, the device (`G1` / `G4`)

- **What it is**: `MemoryAllocator` answers **facts** only — a `MemoryRefusal` (`NoType` / `DeviceLost` / `OutOfMemory` / `BeyondAllocationLimit` /
  `BeyondBufferLimit` / `DriverRefused` / `InvalidRequest` / `NotOpen` /
  `Internal`) + the driver's raw `VkResult` + the requested bytes / type / pool's current numbers, in a `MemoryRefusalReport`, handed to a sink on **every allocation,
  including a successful one**. The sink is installed by `Device` in `initialize()` and is its only consumer; `DeviceCore::noteMemoryRefusal` is the only classification
  point: `DeviceLost` goes through `noteDeviceLost` (the session ends, one report), `OutOfMemory` is a warning that the host may release content, `DriverRefused` is an
  error to report, and the two wiring defects each have their own. The clause each refusal leads with is `memoryRefusalClause` (one per value, tested by walking the
  vocabulary); the numbers are added by the device. The pool builds the report under its lock and calls the sink after releasing it, because a host diagnostic
  route may call back into the pool or the device; `HostBuffer`'s factory forwards the pool's refusal from both its creation check and the allocation that follows.
  A caller that holds another lock across an allocation (a target build holds `TargetTable`'s map lock) opens a thread-local
  `MemoryFailureBatch`: reports from that thread are captured and delivered through `MemoryAllocator::deliverFailure` after the lock is released.
- **Why**: `allocate` has six call sites and five of them need only "did it work" — handing the reason back means asking every call site to remember to use it, and they
  will not. That is exactly the defect that was fixed: `vkAllocateMemory`'s `VkResult` was dropped and **device loss was read all the way through as "out of video
  memory"**, with the host retrying on a dead device (audit `A1`).
- **Boundary**: the pool does not include the seam (`C10`), so it does not know `DiagnosticCategory` and should not; the sentence (with its numbers) is written by the
  device. A success is reported as well, because a `ReportOnce` episode must re-arm where its condition ends.
- **Cost**: one `std::function` call and one stack report value per allocation; allocation is a miss-path event (`R24`: a steady-state frame allocates nothing), so the hot
  path is unaffected.
- **An actionable refusal** (audit `A2`): `MemoryStats` carries `free_bytes` / `largest_free_run`, and **only on a refusal** does it walk the block table to fill them
  (the success path takes the existing counters). So "the heap refused a new block while the pool still has 12 MiB free (largest contiguous run 1 MiB)" becomes one
  sentence, and the host knows from it that releasing one large resource helps and releasing small ones may not. **There is no reclamation ladder**: nothing in the pool
  can be evicted (a release already destroys wholly empty blocks, keeping at most one as a cache), and what really frees video memory is the host's `releaseContent`, so
  the honest move is to say why it is not enough rather than to grow a mechanism that pretends it can make room (`G8`).
- **The device's single-allocation ceiling is refused before the driver is asked**: every block is one `vkAllocateMemory`, and `allocationSize` must be at
  most the memory type's heap (`VUID-vkAllocateMemory-pAllocateInfo-01713`) and at most `VkPhysicalDeviceMaintenance3Properties::maxMemoryAllocationSize` (a platform
  ceiling "even if there is more space available in the heap", spec floor 1 GiB). A request above the smaller of the two is `BeyondAllocationLimit` — the resource must
  shrink, and releasing content cannot help — and every block is clamped inside the same ceiling so a 64 KiB rounding cannot cross it. Both facts are read where the
  pool opens (`initialize()`: the memory properties and one `vkGetPhysicalDeviceProperties2` for maintenance3); a stated 0 means "not read", not "nothing fits".
- **The device's single-buffer ceiling is refused in the same place, before `vkCreateBuffer`**: `VkBufferCreateInfo::size` must be at most
  `VkPhysicalDeviceMaintenance4Properties::maxBufferSize` (`VUID-VkBufferCreateInfo-size-06409`, spec floor 1 GiB) - an INVALID call rather than a failed one, and the
  failure a caller would see above it (a refused or clipped allocation) reads as driver pressure. `MemoryAllocator::acceptsBufferSize` answers it (and the zero-size
  rule, `VUID-VkBufferCreateInfo-size-00912`) and reports a refusal through the same sink as `BeyondBufferLimit`, carrying the ceiling in `limit_bytes`; the two
  ceilings are read in ONE `vkGetPhysicalDeviceProperties2` call (maintenance3 + maintenance4 chained) because they are the same kind of device answer about one
  resource's size. It is a command, not an accessor: no memory changed hands, and a caller's own "could not be uploaded" cannot tell "shrink it" from "the device is
  full".
- **One buffer factory**: `detail::createHostBuffer` / `destroyBuffer` in `HostBuffer.hpp` are the only place a `VkBuffer` is created or released in this
  backend - streams, staging buffers, the uniform ring and a readback all come through them, so every creation rule (the two ceilings above, the binding, the mapping
  policy) is stated once. The rule used to be spelled three times (the factory, a verbatim copy in `ContentImages`, an inline sequence in `ReadbackStaging`, which had
  no zero-size guard), and the copy is how a rule gets added to one path and missed by another; `scripts/check_vk_buffer_creation.py` (ctest `vk_buffer_creation`)
  fails the day a `VkBufferCreateInfo` appears in code anywhere else under the plugin. The verbs have their own header because they are about buffers, not about the
  content ABI - `ReadbackStaging` includes the factory without the content vocabulary (`C10`).
- **Allocation reports are captured across the target table's build lock**: `TargetTable::ensure` holds
  `map_mutex_` while building attachments, and an allocation failure inside it reaches the host sink synchronously. A
  `MemoryFailureBatch` thread-local capture defers those reports until `ensureLocked` returns; `ensure` then forwards
  them through `MemoryAllocator::deliverFailure` outside the map lock, so a host sink may re-enter `peek` / `release`
  without deadlocking. Witness: `VkContentTargetTest.AnAllocationReportMayReadAndReleaseTheTableWithoutDeadlocking`.

### 2.13 Diagnostics carry a code, a subject and a limit: the sentence is for people, the values are for the host (`G4` / `G11`)

- **What it is**: every report carries a **stable code** (`vk.<class>.<cause>`, registered in `scripts/diagnostic_codes.txt`), a **subject** (which target this report is
  about) and an optional **limit** (a `requested` / `supported` pair). The `message` still carries every number, but **it may be reworded** and the code may not.
- **Why**: the host and the cases must be able to act **without parsing the sentence** (`R28`: assert by code). Two causes under one category ("over the limit" and "not a
  power of two") are two codes in value and two sentences in prose — with sentences only, a case can do nothing but `find(u8" MiB")`.
- **Boundary**: the code vocabulary belongs to **the module that reports it** (the SDK does not know `Vk*`, `C3` / `C10`), so it is a string rather than a central enum;
  `check_diagnostic_formats.py` checks it both ways (what is used must be registered, what is registered must be used) and uses `scripts/diagnostic_code_baseline.txt` to
  put a **ceiling** on call sites that have not been converted — a new report must carry a code.
- **Converted**: **every report** in this backend — memory, session, targets, windows, initialisation, frames and preparation, content: seven families, 75 codes in all;
  `scripts/diagnostic_code_baseline.txt` no longer lists any of this plugin's files (audit `A3`), and that file has been **empty** since batch 4.
- **The numbers in a sentence come from `vn::String::number`**: the digits a report states ("asks for 8, this device offers 4", "3.2 MiB") are
  spelled by core's `QString::number`-shaped factory, so one value reads the same way in every module; this backend used to carry an internal
  `numberText` wrapper and now has none - the capability lives on `String`, not in a copy of it.
- **Cost**: one `String` field on the report path (the episode is already deduplicated, so it is not on the hot path); `limit` is a `std::optional` and costs nothing when
  no limit is reported.

### 2.14 The cause is named where it is known: a content refusal is one value, not two out-parameters (`G1` / `G4` / `G7`)

- **What it is**: a refusal on the content path (why this draw did not come out) is produced by **the recorder** — only it knows which level refused (program, stream,
  instance stream, pipeline, ring buffer, descriptor set). It fills one `ContentRefusal` — **it is an alias of this module's `DiagnosticDraft`** (`category` +
  **code** + subject + limit + sentence, with `refuse()` as the only writer and first-writer-wins); `executeFrame` / `prepareFrame` only **forward** it as a
  `RenderDiagnostic`. A readback refusal produces the same type: a refusal has one shape only (`ADR-2026-11-16` §4).
- **Why**: this path used to be two out-parameters, `(vn::String* why, DiagnosticCategory* category)` — fill one and forget the other, and of the seven reasons for
  "skip one draw" only one `ContentSkipped` reached the host. Putting the code on **the side that knows the reason** is what first lets the host and the cases say "this
  draw has no program" rather than "some draw was skipped" (`R28`'s landing point).
- **Boundary**: `refuse()` is the only writer and **first-writer-wins** — a second reason ("no geometry, so no pipeline either") does not overwrite the first, a rule that
  used to be repeated three times as `if (why.empty())` at the call sites. An empty sentence with a code is still a refusal: whether a sentence exists was never the
  criterion. `ContentRefusal` is an **internal header** (`internal/ContentRefusal.hpp`) and does not enter the SDK; the shape itself (`RenderDiagnostic`) lives in the SDK.
- **The reason is an enum and the code is one `switch` with no `default`** (`ContentRefusalCause` / `contentRefusalCode`): `refuse`'s call sites used to write string
  literals directly, so a new cause could compile without a code (D-22). Now adding an enum value fails to compile without its `case` (the same shape a readback
  refusal's mapping uses); `VkContentRefusalTest.EveryCauseNamesAStableCode…` additionally checks that every value has a code and that no two share one.
- **The two halves of the gate**: a report call that **constructs** a diagnostic (≥3 arguments) must write a code; one that **forwards** a `RenderDiagnostic`
  (`reportDiagnostic(diagnostic)`) does not count — the code travels inside the value and a sink cannot drop it. `check_diagnostic_formats.py` checks the registry both
  ways at once: what is used must be registered, and what is registered must be used by some builder / code table / report.
- **A dropped light is NOT a refusal** (2026-12-03): a draw that announces more typed lights than the block carries is still recorded, so the
  overflow cannot travel in `ContentRefusal` (first reason wins, and the draw was not refused). `ContentDraw::record` / `recordFullscreen` answer the two counts
  instead (`ContentDraw::LightCounts`: enabled non-ambient lights announced, and how many the block represents - the synthesized ambient fill excluded on the
  block's side, and a typed light the block could not carry counted as dropped), and the device reports ONE `ChannelIgnored` per driver episode
  (`FrameDriver::lights_report_`) with `vk.content.lights_ignored`: the sentence names the carried / announced / capacity numbers, `content_refused` stays clear,
  and a frame whose draws all fit ends the episode. The promise is `LightAbi.hpp`'s `kMaxLights` note (and `graphics-scene.md` §2.7); the witness is `T26`.

### 2.15 Release is handed to the queue, not destroyed at once (`G4` / `G10`)

- **What it is**: `releaseContent` / `releaseRenderTarget` **forget the cache entry on the spot** (the residency count drops immediately and the next frame uploads again),
  while the Vulkan object behind it goes to `RetirementQueue.hpp` and is destroyed only once the device's completion watermark has passed that
  submission. The evidence is `SubmissionTimeline.hpp`'s submission sequence (`ADR-2026-11-24-completion-belongs-to-the-submission`): every
  `vkQueueSubmit2` takes the next number inside the queue's lock and reports that number's proof after its fence, and the watermark is the oldest
  unproven submission minus one. Driver registration (`addDriver` / `removeDriver`) is identity only - the watermark never consults it, which is what
  keeps an idle engine from freezing every parked release. The queue's due list is scratch storage reused across frames (`due_`), so releasing
  parked objects on a frame end does not allocate a temporary vector.
- **Why**: release has to say two things — "is this content still wanted" and "may this object be destroyed now" — and putting them together is what forces the host
  to keep the ordering "release only between frames". Split apart, each answer has one mechanism (`G6`), and the split is the premise of several sessions
  (`.ai/design/graphics-sessions.md` §2.6).
- **Cost (written here rather than hidden)**: a released object lives to `submissions + slots + 1`, i.e. is destroyed **at most two submissions later** (the conservative
  price of the evidence "the slot that recorded it has been reclaimed"). Two frames of memory latency is cheap against one device stall, and the waiting becomes a background
  event timed in submissions.
- **Boundary**: **teardown does not park**. `shutdown()` calls `vkDeviceWaitIdle` first, then clears the seam and calls `releaseAll()` (it is the verb for "arbitration has
  already happened"); otherwise parked objects leak with the session. A non-success, non-`VK_ERROR_DEVICE_LOST` idle result refuses teardown (and frame-driver release)
  instead of destroying resources live GPU work may still name. The **replacement path** (an old buffer on re-upload, a ring rebuild) still destroys immediately, because
  it happens while this frame is recorded and before submission; with several sessions they must park together.
- **Observation point**: `Device::retirementNumbers()` (`pending` / `released` / `device_waits`). `device_waits` records "the host stopped the device": destructive paths that
  cannot park, and **readback's wait** (readback waits for the frame it reads, one count per wait). The frame's assembly path (record / submit / fence wait) never raises it —
  that is the invariant this number guards.
- **Completion proof is the fence, not the accepted submit**: a warm-up's transfer batch calls `noteCompletion` only when
  the submission was proven (the fence signalled) or when the queue never took the number (a refused submit); a submission
  the queue accepted whose fence failed may still be executing, so its number stays pending until device teardown.

### 2.16 The device is a pool, drivers are frames: caches and frame scratch split (`G1` / `G4` / `G10`)

- **What it is**: the content path is split into the device's `ContentCaches` (the coordinator: one `ContentLock`, the three units `ContentPrograms` /
  `ContentGeometry` / `ContentImages`, the line-width limit and the uniform alignment) and `FrameScratch` (the driver), with `ContentPlanner` resolving the
  frame head over the units and `ContentDraw` degraded to a recorder over both. `ContentPrograms` coordinates `ProgramStore` (compilation, compiled modules
  and compile refusals) and `PipelineStore` (the three set layouts, two pipeline layouts, pipeline cache, pipelines, creation feedback and pipeline refusals)
  under one lock proof and retirement seam, keeps the full-screen vertex stage and orders pipeline withdrawal before program modules;
  `PipelineBuilder` (`buildGraphicsPipeline`) still performs every raw `VkGraphicsPipelineCreateInfo` construction; `PipelineStore` copies only the `creation_feedback` switch from `DeviceFacts` (it borrows no facts pointer), every other unit that retains facts owns its immutable snapshot too (§2.34), `ContentGeometry` owns the geometry entries, their bindings and the `ResidencyClaims` table, and borrows
  `StreamCache` for the uploaded stream bytes (the stream table, pending batches, retirement, release/sweep and progress; its observer reports withdrawn
  entries before the geometry bindings are re-pointed at holes); `ContentImages` owns textures, the stand-ins and the driver's upload batch books
  (consuming the coordinator's `ContentBatchId`; the books persist across the driver's frames and `closeBatch` drops them) and borrows `SamplerCache`
  for the device samplers; `ContentPlanner` owns nothing (it borrows the three units). `FrameScratch` holds the constant ring (one host-visible buffer + a draw/packet slice cursor), `ring_builds`, and borrows `DescriptorSetCache` for the
  descriptor pool, the cached content / full-screen sets, the per-draw set and `set_builds` / `sets_live`.
- **Why**: the caches are keyed by **host identity** (program revision / geometry revision / buffer address) and rebuilding them is expensive — a second driver wants to
  **find** them, not to copy them; while the ring and the set cache are written **per frame** (`beginFrame` hands out slices from zero and they grow inside a frame), so two
  frames interleaving writes to one ring overwrite constants the other's submitted frame still reads. Cutting "expensive and shared by identity" from "written and broken
  every frame" along that line is what makes `createFrameDriver()` "one more driver" rather than "one more thing that can destroy the first" (`G5`).
- **Boundary**: layouts belong to the caches (pipeline state needs them), the pool and the ring to the scratch (allocation happens inside a frame), and the descriptor
  sets to `DescriptorSetCache` (one per driver, evicted by its own frame stamp); the scratch **borrows** the layouts and the device entry, so the teardown order is
  scratch → caches → allocator → device (the same family of rule as `P8`). The set cache is evicted by `frame_index` rather than by a lock: it belongs to its own driver,
  and `FrameScratch::beginFrame` advances its stamp only after a ring replacement has cleared the sets that named the old buffer.
- **Cost (honestly)**: `ContentDraw`'s `record` pays one more pointer indirection per frame (two borrowed references), and what it buys is that "who owns in-frame state" can
  point at one object in one line.
- **Lock and frame-head snapshot**: `ContentCaches` owns **one lock** (`ContentLock`, non-reentrant; its `ContentLock::Lock` guard is default-private, so only `lock()` can
  make one) and a frame takes it **once, at the frame head**: `ContentPlanner::planCommand` / `planFullscreen` / `resolveFrameTextures` / `resolveTextures` / `resolveImports` write
  what each draw call needs (pipeline, vertex / index / instance buffer handles, material, texture view / sampler, shadow sampler) **by value** into `FrameHead::DrawPlan` and
  `FrameHead::Material` (the material declaration and its five resolved slots live on the frame-level entry; a plan names it by `material_entry`, and the frame-level texture /
  sampler facts hang off `FrameHead`), and texture uploads are recorded into the frame's own command buffer at the frame head (outside any rendering instance, the only legal
  place). **The recording path afterwards takes no lock and touches no cache entry**; when an entry is replaced or released the old object **parks to the watermark** through
  `ContentParkFn`, so "the values resolved at the frame head" stay valid for the whole frame (`G10`). The `ContentLock::Lock&` parameter turns "I hold the lock" into
  compile-time evidence (`G4`).
- **Observation point (T3's exact form)**: `Device::contentCacheCounters().cache_lock_acquisitions` is a cumulative count. A whole frame is a fixed **4** (1 at the frame head +
  1 each for the frame head's and the frame tail's content bookkeeping (`ContentCaches::numbers()` reads the three units once) + 1 in `endFrame`) and **does not grow with the draw
  count**; "a steady-state frame takes 0" means **the recording path**, and the frame head's 1 is the mechanism §2.3 describes (see `graphics-sessions.md` §8 T3's correction).
  `VkFrameHeadTest.AFramesCacheWorkDoesNotGrowWithItsDrawingCalls` compares the same number with 1 vs 6 commands; putting per-draw locks back on the recording path turns it red
  (measured 6 → 10).
- **Observation point (the other half)**: `Device::contentCacheCounters()` is assembled from two halves — the ring / set numbers come from the device's **own driver**'s
  `FrameScratch`, the rest from `caches.numbers()` (one hold composing `ContentPrograms::Progress` / `ContentGeometry::Progress` / `ContentImages::Progress`). The
  single-session semantics are value for value what they were before the split (`test_vk` green).
- **Frame-head storage reuse and its witness (I-02)**: `FrameHead`'s pass, source-slot, packet, plan and material storage
  is `clear()`ed rather than rebuilt (`storageGrows()` increases only when capacity is short; the source, packet, plan and
  material slots follow the same rule, so `clear()` keeps their element storage and a steady frame performs no allocation
  for the head); `Device::frameHeadStorageGrows()` exposes it to tests, and
  `VkFrameHeadTest.ASteadyFrameDoesNotGrowTheHeadsStorage` pins it with "3 warm-up frames, then 5 unchanged",
  `VkFrameHeadTest.TheGrowthWitnessCountsOnlyStorageBeyondTheRetainedCapacity` pins capacity-sufficient fills (a reserved
  pass frame reports one reservation, not four `beginPass` growths, and a pass past capacity counts under
  `T130`), while `VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames` pins the slot reuse directly (the
  plan and stream-binding pointers survive `clear()`). **It proves the head's storage reuse only**, not a whole frame
  allocating nothing (pipeline keys and content caches have their own allocations, which this page neither claims nor
  measures).
  `planCommand` clears with `plan.clear()` rather than releasing and rebuilding the reused vector per command; `clear()`
  resets `import_count` and leaves the bounded import array untouched (entries at or past the count are never read),
  and `FrameHead::clear()` walks only the live pass slots - slots past `used_` were cleared when their frame ended.
- **Frame-level texture facts and materials are resolved once per head**: the stand-ins, their sampler and the shadow
  sampler are the same for every draw packet of one frame, so `ContentPlanner::resolveFrameTextures` fills them on the head
  once (`FrameHead::texture_facts_resolved`) and later packets reuse them; a shadow-sampler refusal is kept on the head
  (`shadow_sampler_refusal`) and merged into each packet's draft. `ContentPlanner::resolveTextures` is the material half:
  it memoizes each `MaterialDescription` identity in an `EpochTable` (retired with the head) and resolves its
  five slots and `texture_flags` once into `FrameHead::Material`; every later command of that material names the same
  entry, so a frame with thousands of chunk placements over a few materials performs one slot/image/sampler resolution
  per material rather than one per command, and `DrawPlan` carries only a 4-byte entry index instead of a 120-byte slot
  array and a shared material handle. The same per-head memo covers program and pipeline resolution on BOTH draw paths:
  `planCommand` and `planFullscreen` call `openHead(head)` before any lookup and share one `resolveProgram` /
  pipeline memo. `resolveProgram` memoizes `(program identity, variant bits)` -> `ProgramMemoEntry` (the compiled entry,
  or a refused compile's failure sentence, so a failed program is not retried per command of the head or per frame).
  `resolveContentPipeline` and `resolveFullscreenPipeline` memoize the recipe `(draw kind, program identity, variant,
  compatibility VALUE, topology, instanced, vertex layout)` -> `PipelineMemoEntry` (the handle, weak share and
  borrow state, or the refused recipe's failure and sentence); the compatibility is part of the key BY VALUE, so two
  target records with the same attachment shape share one row instead of missing on their addresses, and the layout is
  part of the KEY (the geometry's non-empty channels plus the instance columns for a content command; empty for a
  full-screen command), so two alternating layouts are two rows rather than one row overwritten on every command. The
  key is rebuilt in one reused scratch key, paying no vector allocation on a steady lookup. A frame with thousands of distinct chunk
  `Geometry`s sharing one layout, program and material therefore reaches `ContentPrograms::ensureProgram` once and
  `ContentPrograms::ensureContentPipeline` (or `ensureFullscreenPipeline`) once instead of rebuilding the pipeline key
  and hashing it per command; the resolving miss borrows the pipeline handle into `FrameAdmissions`, and later hits in
  the same head only copy the raw handle. `FrameHead::frameSerial` (incremented by `beginFrame`) drives
  `ContentPlanner::openHead`, which retires the material, program and pipeline `EpochTable`s in O(1) before the new
  head's first lookup while keeping their storage across frames. `FrameAdmissions`' resolved-geometry memo carries a
  refusal's sentence too, so a refused geometry is one answer per head just as a refused program or pipeline is; and a
  full-screen packet whose recipe was refused at the head resolves neither frame stand-ins nor declared imports, so a
  draw that cannot record uploads nothing (`VkContentDrawTest.AFailedFullscreenRecipeUploadsNoImportsOrStandIns`). One
  shared `fillVertexLayout` rules the vertex layout recipe for both the per-head memo key and the persistent
  `ContentPrograms` pipeline key, and `ContentPrograms::ensureContentPipeline` consumes that `VertexLayoutKey` directly
  (it no longer depends on a `GeometryDescription`); the layout is therefore one value rather than two derivations
  (`G1`, `G6`). `ContentDraw::FullscreenSource::fromTarget` is the one picture set a target contributes (its colours,
  then its readable depth while the ABI has a slot left); its `hasPicture()` / `fitsAbi()` predicates and
  `samplerBindingCount()` are the one source-eligibility rule shared by the frame head and the recorder, so an absent,
  empty or over-wide source is refused by the recorder BEFORE any binding while the head resolves no stand-ins and
  uploads no imports for it, and a declaration with no binding is reported without uploading a texture for a draw that
  cannot bind it (`VkContentDrawTest.AFullscreenImportTheSourceLeavesNoBindingForUploadsNothing`,
  `VkContentDrawTest.ATooWideFullscreenSourceIsRefusedBeforeTheStandInCheck`, `T128`). The image cache's
  own lookup tables are hash tables now:
  samplers by value in
  `SamplerCache` (normalizing `-0.0F` to `+0.0F` so equal states share a row) and each batch's pending uploads by texture
  identity / stream key, so a frame uploading many textures or streams does not walk every earlier pending entry per
  draw. The geometry cache's live stream totals are maintained where the stream table changes, so `contentNumbers()`
  (called twice per frame) is O(1), not a walk of every resident upload. Witnesses:
  `VkContentPlannerTest.FrameLevelTextureFactsAreResolvedOncePerHead` (`stand_in_requests` / `sampler_lookups`),
  `VkContentPlannerTest.MaterialSlotsAreResolvedOncePerHeadAndReusedByCommands` (`materialResolutions` and the head's
  one material entry), `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice` (`program_resolutions` /
  `pipeline_resolutions` deltas of 1 for 1000 draws), `VkUniformRingTest.ManyDistinctChunkGeometriesResolveOneProgramAndPipeline`
  (the same deltas for 64 distinct chunk geometries), `VkUniformRingTest.DistinctTopologiesResolveSeparatePipelinesInOneHead`
  (the recipe key separates two topologies while sharing the program and material),
  `VkUniformRingTest.AlternatingVertexLayoutsResolveOnePipelineEachPerHead` (two layouts alternating eight times
  resolve two pipelines, not eight),
  `VkContentDrawTest.AFullscreenRecipeIsMemoizedOncePerHead` (two full-screen packets resolve two programs and one
  pipeline per head), `VkContentDrawTest.AFailedProgramAndPipelineRecipeAreResolvedOncePerHead` (a refused program and
  a stage-missing recipe stay one resolution per head; `VkContentProgramsTest.AFailedCompileAndAMissingStageKeepTheirReason`
  pins the stored sentences),
  `VkContentImagesTest.SamplerCacheReusesEqualStatesAndRefusesInvalidOnes`,
  `VkContentImagesTest.TwoTexturesInOneBatchAreBothPendingAndPublished`,
  `VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem`.
- **Cache and pool hot-path lookups are indexed**: `ContentPrograms` groups its variant rows and pipelines
  by program identity (`program_variants` / `program_pipelines`), so `withdrawProgram` and the frame-end sweep touch
  one identity's rows instead of walking every resident program and pipeline, and the sweep reads each identity once.
  `ContentImages` keeps one resident row per texture id in a `resident_by_id` index, so promotion and release find the
  row to replace in O(1) rather than scanning every resident texture, and its `Progress::pending` / `pending_bytes`
  totals are maintained at the pending-book sites (O(1) `progress()`, like the geometry stream totals). Both upload
  units keep a driver's batch book across frames (`batchCompleted` / `batchAbandoned` clear its contents and keep its
  storage; destroying the batch handle drops the image and stream books), with `Progress::batch_books` as the witness.
  `StreamCache` batches stream withdrawal: `sweepUnheld` and `releaseBuffers` notify the binding owner once (the
  `StreamCache::WithdrawObserver` replaces every affected geometry binding in one pass) and then erase/park each stream
  (and `ContentGeometry::releaseGeometry` drops all of its shape's buffers in one call). `MemoryAllocator` keeps each
  block's live ranges and free runs in offset-keyed ordered maps: placement walks only free runs (O(#free runs), not
  every live slice), release finds its live row and merges its free neighbours in O(log R), free totals are cached per
  block and recomputed only after a range change, and block ids resolve through `blocks_by_id` for `map` / `release` /
  `hostVisible`; `MemoryStats::range_probes` is the placement cost witness. `EpochTable` is the one reusable
  frame-scoped open-addressing index (SplitMix64-mixed keys, 70% growth without rehashing on updates, O(1) epoch
  retirement, probe totals) behind `FrameAdmissions`' resolved-geometry memo and borrow set and `ContentPlanner`'s
  per-head material memo, so one frame's thousands of chunk placements or repeated part occurrences resolve each
  geometry/material once and deduplicate each share in O(1) rather than walking every earlier entry. `ContentDraw` then
  indexes its per-frame material state (ring slice and last content descriptor set) by the plan's `material_entry` with
  no hash lookup, reusing the set for the pass' shadow pair. `FrameAdmissions::numbers()`,
  `RecordingNumbers::material_packs` and `RecordingNumbers::content_set_reuses` expose the witnesses. Witnesses:
  `VkResidencyTest.ReleasingAProgramWithSeveralVariantsDropsEveryVariantAndPipeline`,
  `VkResidencyTest.SweepingDeletedGeometriesWithdrawsEveryStreamAndBinding`,
  `VkContentImagesTest.PendingTotalsFollowCompletedAbandonedReleasedUploads`,
  `VkContentImagesTest.ManyTexturesInOneBatchPromoteAndReplaceByIdentity`,
  `VkContentImagesTest.ABatchBookIsReusedAcrossFramesAndDroppedByCloseBatch`,
  `VkResidencyTest.AStreamBatchBookIsReusedAcrossFramesAndDroppedByCloseBatch`,
  `VkMemoryAllocatorTest.ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly`,
  `VkMemoryAllocatorTest.BlocksAreFoundByIdAfterGrowthAndRelease`,
  `VkMemoryAllocatorTest.PlacingManySlicesWalksFreeRunsNotLiveSlices`,
  `VkContentPlannerTest.FrameAdmissionsIndexesManyGeometriesAndBorrows`,
  `VkContentPlannerTest.MaterialSlotsAreResolvedOncePerHeadAndReusedByCommands`,
  `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice`.
- **Release, compiler and persistence edges**: `StreamCache::releaseBuffers` cancels pending stream copies
  in every active batch as well as resident rows (parking their buffers and counting releases), so a release announced
  before `batchCompleted` cannot be resurrected; `ContentImages::releaseTexture` adds every dropped entry to
  `Progress::releases`, and the sampler/shader metadata rules follow the built record rather than a stale declaration
  (`VkResidencyTest.ReleasingABufferCancelsItsPendingStreamCopy`,
  `VkContentImagesTest.ReleasingResidentAndPendingRevisionsCountsEveryEntry`,
  `VkResidencyTest.AFailedRepublishDoesNotLeaveTheGeometryKeyResident`,
  `VkVertexInputTest.ANonVertexStageDeclaresNoInputsAndAFailedCompileClearsMetadata`). `PipelineCacheFile::write` uses
  one temporary path per write and `read` classifies an `exists` error as `Unreadable`, not `Missing`
  (`VkPipelineCacheFileTest.TwoWritersToOneDirectoryKeepOneWholeBlob`,
  `VkPipelineCacheFileTest.AnUnreadableDirectoryIsNotMissing`).
- **A pass' SELECTION is applied at the same place as its state and its program override** (`G1` `G10`, 2026-11-27): a
  `PassSelection::Opaque` pass (a depth map) answers "not recorded" for a command the sort calls transparent, so the plan
  stays empty and the recorder skips exactly that command - the pass' other commands keep theirs. The command list is never
  filtered: it is the shared, immutable list every pass of the frame draws, and rewriting it per pass would cost a
  command-sized copy on every frame (the same trade `PassDraw::program_override_description` documents). The empty plan carries no `ContentRefusal`
  - the pass asked for the content's opaque set and this command is not in it, which is an answer, not a failure.
  Witness: `VkShadowTest.ADepthPassRecordsOnlyWhatCanOcclude` runs one blended caster twice (selection `Opaque` vs `All`) and
  reads the map's texels.

### 2.17 Residency's three states: one key has one publisher (`G1` / `G4` / `G10`)

- **What it is**: `internal/ResidencyClaims.hpp` is a state machine with one entry per key: `Absent → Uploading(owner, token) → Resident`. `admit(key, session)` answers one of
  three things — `Use` (already published, use it), `Build` (I won the compare-and-set and hold a move-only `Claim`), `Copy(owner)` (someone else is filling it, build an
  unpublished temporary copy). `Resident` may only be declared by the token-holding owner through `Claim::publish()` ("the fill is complete and the evidence is mine"); an
  unresolved `Claim` returns the key to `Absent` when it is destroyed.
- **Why not "wait"**: waiting is the one shape that can lock two drivers against each other (design §2.4 `P2` / `D3`), while copying is bounded — at most one copy per key per
  competitor, in the frame where "two engines first draw it at the same time". An `Uploading` entry equals `Absent` for everyone else, so a half-built entry is never used as
  `Resident`.
- **Why a token rather than "whoever built it publishes"**: tokens are monotonic and never reused, so three real orderings can be answered honestly: `forget`
  (`releaseContent`) happening mid-fill, the claim already withdrawn, and the key taken by a new claim after a release — an old token's `publish` always fails and counts in
  `Numbers::stale` ("the caller believed it owned it").
- **Boundary**: the table **destroys nothing** and **retires nothing**: `forget` only forgets the key, and the Vulkan object still goes to `RetirementQueue` (§2.15).
  The table answers one question only — "who may build this key" (two drivers, up to publication only) — and never "may this value be released now"; that is
  `RetirementQueue`'s sentence (§2.15).
- **Wiring**: `ContentGeometry::ensureGeometry` asks the table first (`Use` / `Build` / `Copy`), the frame-scoped `FrameAdmissions` `publishAll()`s after the frame
  fence was waited on (skipping failed fills), and `releaseGeometry` also `forget`s the key; a competitor takes `Copy`, builds a **detached** temporary entry and destroys it
  when the frame ends.

### 2.18 The target table: objects, shapes and one holder per frame (`G1` / `G6` / `G7`)
- **What it is**: the device holds one `TargetTable` — from the host's `RenderTarget*` to the `TargetObjects` it becomes (map + shape cache + build / rebuild / repair), the
  one episode per target-refusal cause (collected in `TargetTable::Episodes`, re-armed by `open()`), and the per-frame claims (`RenderTarget* → FrameDriverId`) **are three questions of one table**; `claim(driver)` issues a frame-scoped
  `Claims` (mutual exclusion, so neither a liveness probe (`wptr`) nor a lock, `C5`);
  `executeFrame` and `prepareFrame` `claim` each pass' targets **before `ensure`**. On a conflict that pass **is skipped** (the frame's other passes still run) and  `vk.target.claim_conflict` is reported — **one per (target, episode)**, the episode ending after a frame or a preparation without a conflict.
- **Why per pass rather than per frame**: one local conflict must not be amplified into "the frame failed"; the conflict takes the existing "this device cannot build this
  target" report path (`G6`), with one more code.
- **Why the claim comes before `ensure`**: building / rebuilding attachments is **the holder's verb** (`R5`), so "who may rebuild" and "who may draw" are the same answer; a
  claim one step later would let two sessions interleave rebuilds on one target.
- **Residency borrowing: a release ends residency, not the objects** (`ADR-2026-11-24-residency-borrowing`). A target's
  or a content entry's GPU objects have one owner (the device's residency) and are LENT to a frame for that frame's
  life and to a host verb for that call's life; the destruction waits for two windows — no submitted work names them
  (the park's timeline) and no value the device lent still names them (a `use_count` probe the park re-asks at a later
  frame end). Neither window ever makes a release wait (`R6`). The second window is not academic: off-screen frame
  bodies overlap (`executeFrame` takes the body gate SHARED), so one engine's frame end can run the park while another
  engine is still recording. Values that name a record keep it alive — the pass handle for what a frame DRAWS INTO
  (§2.20), `FrameHead::Pass::sources` / `shadow_map` for what a frame READS — and both are dropped when the frame ends.
  **Content obeys the same rule** (`G12`: one rule, two tables). Each table holds `shared_ptr` entries
  (`GeometryEntry`, `StreamEntry`, `PipelineHandle`, `ContentImages::Impl::Entry`), `FrameAdmissions::borrow` keeps every
  entry a head resolved until the frame ends, and every release path erases or REPLACES the table's share before it
  parks - replacing rather than mutating, because a table's own share inside a parked entry would make the `use_count`
  probe count it and never destroy anything. Park witnesses: `VkMultiSessionTest.AFrameKeepsTheContentItResolvedUntilTheFrameEnds`
  (a release announced while another engine records: three frame ends run the park, and the frame still draws its
  picture; with `borrow` made a no-op the pool loses the streams and the picture is black),
  `VkMultiSessionTest.AReleaseRacingAFramesContentNeverLeavesACommandBufferNamingAFreedBuffer` (the interleaving is not
  forced; every interleaving must have a legal answer), `CoreRetirementQueueTest.AReleaseCallbackMayParkSomethingNew`
  (a release act is handed the submission timeline, which is what lets it ask for another window without the lock it runs under).
- **Why `ensure` answers the record, not a boolean**: the borrowed pointer a pass keeps must be the record the build left behind, taken under the same map lock. A release
  does **not** wait for the frames in flight (`R6`), so it can erase the entry at any moment — a boolean answer resolved by a second `lookup` was one lock late, and that
  call answered null for exactly that release (`G4`: one call, one answer; `G10`: the window was a lifetime the caller had to re-prove). The answer is a `shared_ptr`, so a
  release announced right after the call parks the record instead of destroying it — **and the pass handle keeps it** (§2.20), so the record cannot be destroyed while a
  frame that already resolved it is still recording. A borrowed target also returns the strong LENDER share through `ensure`'s `lender_out` (only on a non-null answer),
  which the frame's `PassTarget` holds for the pass; the table's record observes its lender weakly, so releasing the lender is not pinned by an unused borrower
  . **The refusal report is spoken outside the map lock**: `ensureLocked` builds the diagnostic under it (where the episode lives) and `ensure` hands the copied
  sink the value after unlocking, so a host report route calling `peek` / `release` back into the table cannot deadlock. Allocation reports raised inside the locked
  build travel the same way through a thread-local `MemoryFailureBatch`.
  Witnesses: `TargetTableTest.EnsureWithoutASessionAnswersNoRecord` (the refusal is the same spelling — a null record, no entry),
  `VkMultiSessionTest.AReleaseCannotTakeAwayTheRecordAPassHasJustResolved` (the answer is whole after an erasing release),
  `VkMultiSessionTest.AReleaseRacingTheFramesClaimsNeverLeavesAPassWithoutATarget` (the interleaving is not forced; every interleaving must have a legal answer) and
  `VkMultiSessionTest.APassHandleKeepsItsTargetAliveAfterARelease` (the park's release act runs first, then the handle still names a live record — ASan reports a
  heap-use-after-free with the old borrowing handle), `VkContentTargetTest.ReleasingALenderTargetDoesNotPinItsImagesBehindABorrower` (weak observation) and
  `VkContentTargetTest.ABorrowChainAndASelfBorrowAreRefused` / `ABorrowExtentIsCheckedAgainstTheBuiltLender` (borrow graph rules).
- **Why one table**: the map and the claims answer the same question — "what is this target now, and who may touch it". With two tables a release had to do half in each place
  and a test had to drive two objects at once (`G1`); merged, `release(target)` is one call ("the entry leaves the map + the record goes to the park") and `drain()` clears
  records and claims together. The claim books still hold their own lock (another driver's per-pass claim must not queue behind one build). The driver keeps one
  `TargetTable::Claims` and opens it per frame (`Claims::open` / `releaseAll`), so the held-target storage is reused instead of allocated each frame; the reuse
  witness is `TargetTableTest.ReusingAClaimSetKeepsNoObligationFromThePreviousFrame`. `Claims::claim` records its
  held-target entry before it takes the table claim and removes it again when the table refuses or its map allocation
  throws, so a claim is never left untracked (a stale held row re-claiming a target another driver now owns is refused
  and dropped); and a refused `Repair` (a zero-extent target) inserts no record at all, while an accepted request builds
  its `TargetObjects` before the map row exists so an allocation failure also leaves no empty row (`lookup` answers
  null and `release` answers false, `TargetTableTest.ARefusedZeroExtentTargetLeavesNoRecord`). `tryClaim` resolves the
  holder in one table lookup (`try_emplace`).
- **Boundary**: a claim is not a lock (`C5`) — waiting would tie two engines' frame rates together; a conflict destroys nothing and the target is retried next frame. `Claims`'s
  destructor is the **only release point** (`P3`), so no early return in a frame can pin a target. A window target needs no claim: `createSurfaceTarget` already guarantees one
  window belongs to one session (`WindowOccupied`).
- **When a conflict happens**: once two drivers are lent out by `RenderDevice::createFrameDriver()`, the conflict is exercised by a claim set impersonating "another driver" and by
  `VkMultiSessionTest`'s concurrent cases; a single driver never conflicts.
- **The borrow graph and target records are validated by their built facts**: a borrow chain is refused
  (`borrow_source_unreadable`) because a lender that borrows owns no single-sample picture; a self borrow is refused by
  name (`borrow_source_missing`) before it can form a `shared_ptr` cycle; the extent check compares the built lender's
  dimensions, not current host declarations; and an unbuilt record that matches the requested shape takes the Rebuild
  path instead of returning a Bootstrap placeholder with no attachments.
- **Attachments are values and validation is pure** (`F4`): `TargetObjects` holds one `ColorAttachments` value that owns
  the picture and sample columns under one size invariant with zero-copy span accessors and a parallel view-token
  column, plus one `DepthAttachment` value in an `Owned` or `Borrowed` state (never partially-null fields). A borrowed
  edge names the lender's weak observation and the lender picture's last-seen `ResourceToken`, not a copied view
  handle; `TargetTable::ensure` compares that token with the lender's current picture token on every call and forces a
  borrower rebuild when the lender replaced its picture, even while the lender still owns one. `TargetRequest` is
  extracted once per `ensure` into reusable scratch storage; `TargetPolicy` validates it against immutable `DeviceFacts`
  and lender facts, returning one `TargetRefusalCause` plus the cleared-conditions mask or a plan, with no allocation,
  no lock, no Vulkan call and no sentence construction (`TargetTable` builds the sentence only when the cause-indexed
  episode opens). The live-borrower reverse-edge rule is checked only when a rebuild would stop the target lending its
  own depth picture; `TargetObjects`'depth record is checked at BOTH ends. Depth readback (`DeviceReadback`) and
  `TargetTable::Peek` read the built record's borrowed state/depth picture, never the host's current
  `RenderTarget::depthSource()`.
  Witnesses: `VkContentTargetTest.ABorrowChainAndASelfBorrowAreRefused`,
  `VkContentTargetTest.ALenderWithALiveBorrowerCannotBecomeABorrower`,
  `VkContentTargetTest.ALiveBorrowerKeepsItsLendersOwnedDepthPicture`,
  `VkContentTargetTest.ABorrowExtentIsCheckedAgainstTheBuiltLender`,
  `VkContentTargetTest.ABorrowerRebuildsWhenItsLenderReplacesTheDepthPicture`,
  `VkContentTargetTest.ReleasingALenderTargetDoesNotPinItsImagesBehindABorrower`,
  `VkContentTargetTest.ATargetWithNoAttachmentsIsNeverHandedBackAsABootstrapRecord`,
  `VkContentTargetTest.DepthReadbackFollowsTheBuiltRecordNotTheCurrentBorrowDeclaration`,
  `TargetPolicyTest.*`.

### 2.19 The recording path is batched, shadowed and named (`G10` / `G11`)

- **What it is**: three facts that used to be conventions are mechanisms with numbers.
  * **ONE DEPENDENCY PER PASS ENTRY** (`BarrierPlan::BarrierBatch`): `DynamicRendering::beginRendering` states every
    attachment barrier of a pass in ONE `VkDependencyInfo` through one batch (`order` per attachment, one `flush`), and
    a pass' sampled-source moves are one dependency per source (`move` + `flush`). Before this, a seven-attachment
    multisampled pass issued seven `vkCmdPipelineBarrier2` calls that each said the same thing about a different image -
    the same ordering, stated expensively.
  * **A STATE COMMAND IS ISSUED WHEN THE STATE CHANGES** (`ContentDraw::RecordedState`): viewport, scissor, line width,
    depth bias, cull, front face, polygon mode, depth test/write/compare and blend are diffed against what this frame's
    command buffer already holds. The viewport and the scissor are PASS facts (they are computed from the pass'
    rectangle), so a pass with ten draws used to state the same rectangle ten times. The shadow SURVIVES a pipeline
    bind, and that is a property of THIS backend rather than of Vulkan: a bind resets no dynamic state, and every
    pipeline here comes from `buildPipeline`, which declares the same twelve dynamic states - so the value the buffer
    holds is still one the new pipeline reads, and a pass that alternates two pipelines pays one command per bind
    instead of re-stating everything
    . It is reset by `beginFrame()` alone, because every frame begins a new command buffer.
  * **A DESCRIPTOR BIND IS ISSUED WHEN ITS SETS CHANGE** (`ContentDraw::BoundDescriptors`): the recorder shadows the
    last layout, descriptor-set handles and dynamic offsets and skips a repeated `vkCmdBindDescriptorSets`. A pipeline
    bind does not clear the shadow - descriptor-set bindings persist across pipeline binds and the layout handle is part
    of the compared key - so a same-layout pipeline change reuses the sets and a different layout rebinds. The shadow
    is reset by `beginFrame()` and its number is published as `RecordingNumbers::descriptor_binds`.
  * **THE FRAME NAMES ITSELF** (`Device::debugMarkers`): one `VK_EXT_debug_utils` region around the frame and one around
    each pass, named from `RenderPass::name` - so a capture tool's tree, the host's `PrepareReport` and
    `FrameReport::timing`'s per-pass entries all use the same names.
- **Why**: `G10` (a command is a cost, and repeating a state the buffer already holds is a cost with no meaning) + `G11`
  (a capture without labels is one anonymous command stream, and a pass timing nobody can match to commands is a number
  without a consumer). Both are recorded as NUMBERS rather than as claims: `Device::recordingNumbers()` answers
  `barrier_dependencies` / `barriers` / `state_commands` / `descriptor_binds` / `debug_labels`, cumulative, and each case takes its delta -
  the same rule §2.4 lays down for the ring, the set cache and the pool.
- **Boundary**: the shadow is the recorder's and lives for one frame; a second pipeline BUILDER with a narrower dynamic
  list would have to invalidate it where it binds, which is why the list is one constant inside `buildPipeline` rather
  than a property each call site restates. A session whose
  loader has no `VK_EXT_debug_utils` names nothing (`debugMarkers()` answers false) rather than failing a frame, and its
  `debug_labels` stays 0.
- **Cases**: `VkContentDrawTest.APassEntryIsOneDependencyWhateverItWrites` (a three-attachment pass = one dependency
  carrying three barriers), `ARepeatedStateIsNotARepeatedCommand` (two identical commands cost what one does),
  `TwoAlternatingPipelinesRestateNoState` (two pipelines that differ only by program cost one command - the bind - per
  switch) and `AFrameAndItsPassesAreNamedToACaptureTool` (passes + 1 regions).

### 2.20 One pass is one value; one frame is one command buffer (`G1` / `G5` / `G6`)

- **What it is**: the frame body used to keep four descriptions of "the pass about to run" - a local `Runnable` list,
  `FrameHead::Pass`, `PassAttachmentSet` and `PassAttachmentOps` - plus the `pass_position` / `pass_index` arithmetic that kept the
  indexings in step. `FrameHead::Pass` now carries the frame facts (`entry`, `draw`, `target`, and
  what the pass READS): the walk claims them, the head resolves the plans into the same slots while it holds the cache
  lock, and the recorder walks that one array. **A
  pass' attachment set is itself a value** (`PassTarget`): the off-screen set and the window's acquired image answer the
  same four questions - extent, pipeline compatibility, what is already in it, open and close it - through ONE handle,
  so the frame body has no `if (window) A else B` pair left (it used to have four). **The handle also states who keeps
  the set alive** (`G4` / `G12`): the window is the device's object and is borrowed for the session, while an off-screen
  set belongs to the target table and a host may release it mid-frame (`R6`: a release does not wait), so the off-screen
  handle SHARES OWNERSHIP of the record and the record lives as long as the head's pass slot does. The park then dates
  only the images' destruction against the frames that were **submitted** - the one window a handle cannot cover. Before
  this the handle borrowed both halves and a record survived a frame only because a frame body never runs beside a
  submission: an implicit mechanism no type stated. The pass' COMPATIBILITY is BORROWED from the record the handle
  keeps alive (the window caches its own with the chain's format) rather than copied per pass: the
  `TargetTable` also fills one reusable `TargetDesc` scratch and calls `planTarget` on the record's `desc` directly, so
  a claimed pass neither builds small format vectors nor copies them on the recording path. The pass' RECTANGLE is a
  pass fact too, so it is resolved once (`ContentDraw::DrawScope`) instead of in every draw call's argument list.
  Witness: `VkContentTargetTest.APassTargetBorrowsTheRecordsCompatibilityInsteadOfCopyingIt`.
- **ONE WALKER FOR BOTH FRAME VERBS** (`FrameDriver::claimPasses`): "which passes can this device run, and which claims
  does each one take" was answered once for a recorded frame and written out again for a warm-up - and the second copy
  had already lost three of the four claims (the depth LENDER, a full-screen source, a declared input; §2.18). It is one
  walk with one rule, and `PassMode` states only what the walker does with its answer: a recorded frame acquires the
  window's image and counts what it ran, a warm-up does neither. The resolution is one function too
  (`resolveFrameHead`), so the warm-up's separate texture path is gone and a prepared texture is found resident by the
  frame that samples it (§2.21). A pass with no effect (`passHasEffect`) is skipped before it claims or counts anything;
  a recorded window pass claims its sampled targets before acquiring a surface image, and a frame whose acquire already
  failed (`window_refused`) does not ask again; a packet with no camera (`view.camera.present == false`) is neither
  planned/compiled nor recorded.
- **The frame's own state has an owner** (`FrameWorkspace`, the driver's reusable storage, opened by `FrameRun`):
  `FrameHead`, `FrameRecording` (what the frame claimed, lent, moved, its counters and labels), `TargetTable::Claims`,
  `FrameAdmissions`, `BarrierTally` and the transaction's book staging live in one value whose storage stays on the
  driver; the transaction opens it and clears every frame-local record on exit with capacity kept. Timestamp pool,
  cadence, sample buffer and query count are `FrameClock`'s alone. **The upload batch is the transaction's too**:
  `FrameRun` arms its settlement before the head may record any copy and settles it exactly once with the queue's verdict,
  defaulting an armed run that exits early to `Refused`; a frame or warm-up path cannot return with pending copies left
  un-settled (see §2.21, `T127`).
- **A PASS ALSO OWNS WHAT IT READS** (`FrameHead::Pass::sources` / `shadow_map`): the walk already
  CLAIMED every sampled target (a full-screen source, a declared input, a depth lender), but the RECORD was looked up
  again in the record loop - per pass and per source, under the target map's lock - so a release landing between the
  claim and that second call took the picture away from a frame that had claimed it (a full-screen copy refused with
  `ScreenNoSource`, a shadowed pass drawn unshadowed with no report), and the recording path took the one lock the
  head/record split exists to keep off it. `FrameDriver::resolveReadSet` resolves the records AFTER the whole walk - so a
  record a LATER pass builds, or a depth a LATER pass lends, is still seen - and the pass slot keeps them, which is the
  same "a frame owns what it names" rule the pass handle already followed (`N10`).
- **And so does the command buffer** (`FrameDriver::commands_`): the command pool, the fence and the query pool were the
  driver's; the buffer was allocated and freed per frame, with a failure branch (`vk.frame.command_buffer_missing`) a
  host could do nothing about. It is created with the pool and reset by `vkBeginCommandBuffer`, and the warm-up records
  into it under the same exclusive gate - so both frame bodies spend no allocation on it.
- **The frame body is a composition of named phases** (`FrameDriver::executeFrame` / `prepareFrame`): the guards are one
  `FrameRun` value for BOTH verbs (token -> admissions -> head / recording -> target claims, released in reverse; a
  recorded frame also snapshots and closes `FrameBooks`), and the body reads `claimPasses` (`claimWindowPass` /
  `claimTargetPass` behind the one walker) -> `recordFrame` (`transitionSampleSources` + `recordPass` per pass) ->
  `submitFrame` (through `DeviceCore::submitAndWait()`) -> `presentFrame`; a warm-up runs the same `FrameRun` with
  `publishes_books == false` and submits through `submitWarmupBatch`. The frame machinery is private to `FrameDriver`;
  the device reads the witnesses through `uploadBatch()` / `frameHeadStorageGrows()` / `recordingNumbers()` /
  `scratchNumbers()`.
- **Why**: `G1` (one concept, one definition, one owner), `G5` (the expected change - "the warm-up must prepare what the
  frame will run" - stays inside the walker rather than being re-derived in a second function) and `G6` (the frame
  machinery is listed in one object). Three indexings over one list is exactly the shape that lets a report name the
  wrong pass, and a per-frame allocate/free pair is the frame machinery's own cost paid outside the machine.
- **Boundary**: the PASS VALUE is a structure change with no behaviour - no `test_vk` case moved,
  `FrameHead::storageGrows` still answers what it did, and the timestamp clock's per-pass spans are what F13 says they are. The
  read-set half is the one behaviour change here: it is stated as `N10` and pinned by its own case, and the rest of the
  suite was unchanged by it.

### 2.21 Content becomes resident when its fill is PROVEN (`G6` / `G10`)

- **What it is**: this backend fills content from two sources, and both follow ONE publication rule (`G6`). A texture's
  image is filled by a COPY THE GPU records, so between "recorded" and "the fence reported" it is in `UNDEFINED` and no
  descriptor may claim it. A geometry stream lives in DEVICE-LOCAL memory (`T67`, §2.30): host-written through the
  persistent mapping where the device offers a type that is both device-local and host-visible (integrated, ReBAR), and
  otherwise filled by a `vkCmdCopyBuffer` from a host-visible staging buffer, recorded on the frame's command buffer at
  the frame head - so a stream is PENDING in its driver's batch until that batch completes, like a texture.
  `ContentImages` and `StreamCache` (through `ContentGeometry`) therefore keep a recorded copy PENDING in the batch that recorded it and promote
  it into the table in `batchCompleted`, which runs exactly where the fence was waited; `batchAbandoned` parks it
  instead, so a frame that never reached the queue leaves the LAST PROVEN revision in place. A batch is a DRIVER
  (`ContentBatchId`, minted by `ContentUploadBatches::open()` through `ContentCaches::openUploadBatch()` when the driver
  creates its scratch; neither unit mints ids), because a frame and its warm-up share one command buffer and one fence.
  Each unit materializes its book on the driver's first upload and keeps it across frames: `batchCompleted` /
  `batchAbandoned` clear pending, staging and retired contents while retaining the book's storage, and destroying the
  driver's `ContentBatchHandle` drops both units' books (`ContentGeometry::closeBatch` forwards to
  `StreamCache::closeBatch`); a handle whose coordinator was destroyed first is inert (`valid()` false, destructor
  no-op), so teardown order cannot dangle it. An empty handle from an allocation failure refuses the driver's scratch
  and tears down what `FrameScratch::create` built; coordinator teardown under the content lock closes every still-open
  batch (its participant callbacks before the batch leaves the open table) and only then runs quarantined staging
  cleanup. `Progress::batch_books` in both units counts book creations; witnesses
  `VkContentImagesTest.ABatchBookIsReusedAcrossFramesAndDroppedByCloseBatch` and
  `VkResidencyTest.AStreamBatchBookIsReusedAcrossFramesAndDroppedByCloseBatch`. Each batch's pending copies are keyed by the content identity (`ContentRef` for textures,
  `StreamKey` for streams), so a frame that samples one texture twice or reads one buffer twice finds its
  own pending copy in O(1) instead of walking the batch's pending list. PROMOTION KEEPS ONE RESIDENT ROW PER TEXTURE (`TextureId`): a newer
  revision parks the row it supersedes, and an older copy completing after a newer one is parked instead of resurrecting
  it; `releaseTexture` drops every revision of the object and counts each dropped resident/pending row. A host release of
  a buffer cancels matching pending stream copies in every batch without clearing another reader's bindings twice
  , and a pending texture revision whose live source `ref()` moved before `batchCompleted` is retired rather
  than briefly published (`VkContentImagesTest.APendingRevisionSupersededBeforeCompletionIsRetired`). A failed geometry
  `republish` forgets its residency key (`residency.forget(ref)`) so the remembered refusal stays observable. A REFUSED
  TEXTURE UPLOAD IS REMEMBERED PER REVISION (`ContentImages::Impl::FailedUpload`): the row holds the texture's weak
  handle and the refusal sentence under `(id, revision)`, is consulted by `viewFor` before any allocation, and answers
  later frames the same sentence without rebuilding image/memory/view/staging (its `live` and `pending` counts stay
  unchanged because nothing was published); a newer revision, `releaseTexture` (the explicit retry door) or the unheld
  sweep clears it. The resident row is found through the `resident_by_id` index rather than a walk of the texture
  table, and the pending count / bytes are maintained where the pending books change so `progress()` is O(1).
  Witnesses: `VkContentImagesTest.ManyTexturesInOneBatchPromoteAndReplaceByIdentity`,
  `VkContentImagesTest.PendingTotalsFollowCompletedAbandonedReleasedUploads`,
  `VkContentImagesTest.ARefusedUploadIsRememberedUntilReleaseOrNewRevision`,
  `VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage`.
- **What that fixes**: `T66` - a failed submit used to leave a resident entry whose image nobody had filled, and the
  next frame found its revision, bound it and never uploaded it again. The same rule closes the half nobody had written
  down: another driver's frame head used to find that entry before its copy was even submitted.
- **Why**: `G6` (one resource-lifecycle rule for both kinds of content, stated once) + `G10` (a competitor that wants the
  texture meanwhile records its own copy, which is the bounded cost the alternative - waiting for another driver's frame -
  would charge every time).
- **Boundary**: the 1x1 stand-ins (a 2D view and a 6-face cube view, each matching the sampler kind that binds it)
  follow the SAME publication rule, one step firmer: a batch's copy is PENDING in that batch's
  `Batch::stand_ins`, so the frame that recorded it may bind it (its commands are earlier in its own command buffer),
  another driver that asks meanwhile gets its own pending entry and copy, and the first `batchCompleted` publishes its
  copy as the SHARED CONSTANT every later frame binds (a competing copy is retired like a replaced image); a batch that
  never ran parks only its own pending copy. A frame that resolves the stand-ins borrows BOTH entries for its life
  (`StandInViews`), because a batch that never ran parks its own stand-in while the frame that bound it may still be
  recording. Witness: `VkStandInTest.ADriverGetsItsOwnPendingStandInUntilTheFirstCopyCompletes`.
  `ContentImages::Progress::pending` / `pending_bytes` say what is
  recorded and not yet proven, and they are deliberately NOT part of `live`.
- **ONE SETTLEMENT RULE FOR EVERY FRAME AND WARM-UP EXIT**: `ContentCaches::endFrame` is the only settlement verb (the
  former pre-submit `abandonFrame` wrapper is gone). `FrameRun::settleUploadBatch` arms on the transaction and settles
  once with `Completed`, `Refused` or `Unproven`; its destructor settles an armed-but-unsettled run as `Refused`, so an
  early return after the frame head may have recorded copies cannot leave them pending. `FrameDriver::ensureCompletionFence`
  failing is now one such refused exit: the frame reports `vk.frame.fence_failed`, rewinds its layouts
  (`rewindUnrunFrame`), gives the window image back and refuses its batch, and the warm-up reports the same code and
  refuses its transfer batch; the next frame uploads again and no `vk.frame.did_not_complete` is emitted for a frame that
  never reached the queue. Witnesses: `VkPrepareUploadTest.AFrameWhoseCompletionFenceFailsPublishesNothingAndTheNextFrameUploadsAgain`,
  `VkPrepareUploadTest.APrepareWhoseCompletionFenceFailsReportsAndTheNextFrameUploadsAgain`, and
  `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents`'s fence-failure arm (`T127`).
- **Cases**: `VkPrepareUploadTest.APrepareWhoseSubmitFailsPublishesNothingAndTheNextFrameUploadsAgain` (§8 T10).

### 2.22 A graphics pipeline states two stages, and the builder is where that is required (`G1` / `G4` / `G10`)

- **What it is**: `vkCreateGraphicsPipelines` needs a module for every stage a pipeline states - a vertex stage always,
  and a fragment stage unless rasterisation is discarded (this backend never discards it). A `ShaderProgram` is editable
  to ANY stage list (`clearStages`, a fragment-only file, a compute stage), so "the program is complete" is not a
  property of the program: `ContentPrograms`'s `buildPipeline` asks for the two modules it is handed and refuses a pair
  with a hole, naming the stage, before the driver sees it. The raw pipeline create-info construction
  lives in `PipelineBuilder::buildGraphicsPipeline` (a pure builder over a fully stated `GraphicsPipelineBuild`: key,
  compiled stages, vertex input spans and layout), while `ContentPrograms` stays the cache of modules, handles, refusals
  and program indexes.
- **Why the builder and not the program entry**: one description can be complete for one use and incomplete for another
  - a fragment-only program IS a whole full-screen program (that path states the engine's canonical vertex stage) and is
  no content program at all. A refusal remembered on the program entry would refuse the legal draw for the rest of the
  session, and a refusal per (program, need) would be two answers under one key. So the requirement is stated where the
  stages are stated to the API, and the two guards that used to sit in `ensureContentPipeline` /
  `ensureFullscreenPipeline` (two sentences, neither naming the stage) are gone.
- **Two failures, two codes**: the builder answers a `PipelineFailure`, so a hole in the program is reported as
  `vk.content.program_stage_missing` (the repair is the program's stage list) while a state the driver refused keeps
  `vk.content.pipeline_refused` / `vk.content.screen_pipeline_refused` (the repair is the state, and the loader's report
  says what). Reporting both under one code sent a host to the blend/depth state for a defect in the program (§2.14).
- **No stage is dropped silently**: a `Compute` stage used to be `continue`d past, so an entry that resolved NOTHING was
  cached as compiled and the draw was reported as a missing *graphics* stage. This backend stages no compute program,
  and that is the entry's own refusal now (`vk.content.program_refused`, a sentence that says so), cached like every
  other failure. A program with two vertex (or two fragment) stages is refused by the same code before a second
  `VkShaderModule` is created, instead of overwriting/leaking the first module
  (`VkContentDrawTest.ADuplicateStageIsRefusedRatherThanOverwritingItsModule`); `ShaderCompiler::compileStage` records
  input locations only for a vertex stage and clears its metadata at entry so a reused `SpirvModule` cannot keep a
  previous stage's answer. A missed compile keeps its sentence on `ProgramEntry::failure`, so a later lookup answers
  the same reason instead of the generic "could not be compiled"; a stage-missing or driver pipeline refusal is
  remembered in `PipelineStore::refused_pipelines_` per `PipelineKey` (failure + sentence) through one
  `rememberRefusal` body, so one failing state costs one attempt/report until the key changes or its program is
  withdrawn. Witnesses: `VkContentProgramsTest.ADriverRefusedPipelineIsRememberedOncePerKey`,
  `VkContentProgramsTest.AFailedCompileAndAMissingStageKeepTheirReason`.
- **Boundary**: the rule is the GRAPHICS pipeline's. A compute pipeline (M2) states its own requirement, and the SDK keeps
  allowing any stage list - an empty program is a legal editing state (`clearStages()` then `addStage()`) and a value,
  not a claim about how it will be used (`graphics-rendering.md` F20).
- **Cost, stated**: the refusal lands after the geometry upload, because the pipeline is resolved last (program ->
  uploads -> pipeline). That is one upload on the first frame that names such a program and nothing after it; moving the
  check earlier would state the rule in a second place, which is the defect it removes.
- **Cases**: `VkContentDrawTest.AProgramWithNoVertexStageIsRefusedAsAProgramFault`,
  `VkContentDrawTest.AFragmentOnlyProgramIsAWholeFullScreenProgram`,
  `VkContentDrawTest.AComputeStageIsRefusedRatherThanDropped` (§8 T12).

### 2.23 An upload is prepared, then recorded (`G3` / `G4` / `G10`)

- **What it was**: `ContentImages`' texture upload was ONE function that both allocated and recorded. Each layer's
  staging buffer was created inside the copy loop, so the first faces were already recorded when a later allocation
  failed - and the failure path then ran `destroyEntry`, an immediate `vkDestroyImage`, while the caller's command buffer
  held the barrier into `TRANSFER_DST` and the copies of the faces built so far. The frame went on to submit that
  command buffer, which names a destroyed image. `ensureStandIns` had the same shape one step further
  along: its `vkCreateImageView` ran AFTER the barrier and the copy, so a refused view destroyed the image those
  commands named.
- **What it is**: two halves with different contracts. The **prepare** half builds every object the copy names - the
  image, its memory, its view, ONE host-visible staging buffer holding every layer and mip, and the region array that
  reads it - and may fail: it records no command, so its failure path destroys what it built and leaves the caller's
  command buffer exactly as it found it. The **record** half states `UNDEFINED -> TRANSFER_DST`, one
  `vkCmdCopyBufferToImage` carrying every region, `TRANSFER_DST -> SHADER_READ_ONLY`, hands the staging buffer to the
  batch, and ANSWERS NOTHING. The stand-ins take the same order (image, memory, view, tiny white buffer, then the
  record verb), so there is one copy path rather than a second one for the 1x1s.
- **Why**: `G3` (prepare -> record -> commit reads in one pass) + `G4` (the SIGNATURE carries the rule: the record half
  has no failure to report, so no caller can believe it may "undo" a recorded command) + `G10` (one allocation, one
  mapping and one copy command per upload instead of one per layer). The alternative - park the
  failed entry against the batch instead of destroying it - buys a correct destroy for a state that should not exist,
  and leaves a batch holding staging for a copy whose destination nobody publishes (`D13`).
- **Boundary**: the split is the rule for anything this backend records from host bytes; a new fill (an array texture, a
  compute writeback) is prepared first and recorded second. A destroy that follows a recorded command is a RELEASE
  through the batch's books (`batchAbandoned`) or the park queue (`releaseLater`), never an immediate `vkDestroy*` -
  which is what those books exist for (`P17`, `P19`).
- **What it costs** (`G10`): the staging is ONE contiguous range, so an upload's atomicity is "one free run of this
  size" instead of "N holes of this size", and on a fragmented host-visible heap a large upload can be refused where
  the per-layer shape would have found room in pieces. The bytes are unchanged and the pool states the evidence when it
  refuses (`MemoryStats::largest_free_run`, reported in the `vk.memory.out_of_memory` sentence), and the property bought
  in exchange is the one this point exists for: N separate allocations cannot be atomic, so the shape that can fail in
  pieces IS the shape whose failure lands mid-recording (`P21` keeps the recognition test).
- **A witness, not a comment**: the upload's barriers carry the frame's `BarrierTally` like every other frame-path
  barrier, so "a refused upload records nothing" is a number `Device::recordingNumbers()` answers. Before this the
  upload was the one recording path whose barriers no report counted.
- **Cases**: `VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage` (§8 T15).

### 2.24 A frame answers for the picture it promised (`G1` / `G3` / `G4`)

- **Skipped work stays skipped on every path**: `claimPasses` does not claim a `PassDraw` with no effect
  (`passHasEffect`), `resolveFrameHead`/`recordPass` do not plan or index camera-less packets, and a window pass claims
  its sampled targets before acquiring an image (with `window_refused` preventing retries inside one frame). A refused
  content command reports no dropped lights (`setupCall` counts only draws actually issued), a depth-only source is a
  legal full-screen source at binding 0, and the present transition passes the frame's `BarrierTally`. Witnesses:
  `VkFrameRecordTest.APassWhoseDrawAnnouncesNoEffectIsNotClaimedOrBuilt`,
  `VkPrepareUploadTest.APacketWithoutACameraIsNotPreparedOrCompiled`,
  `VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame`,
  `VkContentDrawTest.ADepthOnlyTargetIsAFullscreenSource`,
  `VkContentDrawTest.AScenePacketReachingTheFullscreenRecorderIsRefused`; the present tally is included on window frames.
- **What it was**: two answers a frame that did not run gave were not its own. A window frame whose submit or fence
  failed answered `Skipped`: `rewindUnrunFrame` gave the acquired image back (clearing `window_acquired`) before the
  present block read that same flag, so the `Lost` branch was UNREACHABLE - and the two consumers that act only on `Lost`
  (the engine's size re-announcement, the surface's lost-picture line) never ran for the one failure a host must act on
  . And a frame that did not complete answered with the PREVIOUS sampled frame's GPU time and per-pass
  costs: every `books.timing` reset sat inside `if (completed)`, so the failing path carried the last number forward
   (- which `N7` already forbade, so the second was code behind its own contract).
- **What it is**: a frame keeps the two facts apart and answers from the right one. `FrameRecording::window_acquired` is
  the HOLD - "the presentation engine's image is still owed back" - and the one give-back act clears it
  (`FrameRecording::giveBackWindowImage`, which also replaced the copy of that act `claimPasses` kept).
  `FrameRecording::picture_owed` is the PROMISE - "this frame took the surface's image, so a picture is coming" - set
  with the acquire and cleared only by the next frame's `clear()`. The answer is `FrameRecording::unrunOutcome()`: `Lost`
  when the promise was made, `Skipped` when there was no surface or nothing to present. And the books OPEN DISENGAGED:
  `books.timing.reset()` sits at the frame's start, beside the frame's own state reset, so a read of THIS frame's pair is
  the only thing that can engage the device time.
- **Why**: `G1` (one name, one meaning - a bool that answered both "is the image held" and "was a picture promised" is
  what let the give-back erase the answer) + `G3` (the answer is computed once instead of re-derived at each failing
  exit) + `G4` (`unrunOutcome` names a QUESTION, so the three exits that do not present - the buffer that will not
  begin, the buffer that will not end, the submission the fence never confirmed - all read the same statement). The
  timing half is the same rule on a different field: an answer that only its own measurement can engage cannot inherit
  its predecessor's, whatever path the frame leaves by.
- **Boundary**: `Skipped` keeps two jobs, both "there was nothing to present" - a frame with no presenter at all (an
  off-screen target), and one whose walk claimed no pass: there the walk withdraws the promise when it gives the image
  back, because no picture was ever recorded and a swapchain rebuild cannot fix a refused pass (answering `Lost` would
  buy a device wait per frame for a content defect). A frame that failed BEFORE the acquire (`Refused`, a device that is
  not up, a lost device) never made a promise and keeps its own answer, and a frame that did run keeps the platform's
  answer from `WindowTarget::present` - a third fact, unchanged.
- **Cases**: `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents` (§8 T16) - the assertion
  used to read `Skipped`, which is the defect itself - and `VkDeviceClockTest.AFrameReportsItsDeviceTime` (§8 T16).
  Both mutations are recorded: answering from `window_acquired` again turns the first red, and putting the timing resets
  back inside `if (completed)` turns only the second's new assertion red.

### 2.25 An entry that names its key ends when the value ends (`G1` / `G6` / `G10`)

- **What it is**: the caches' four tables keep entries between frames, and every one of them NAMES the object its key is -
  an upload names the `Buffer` of its `(address, revision)` key, a geometry entry the `GeometryDescription` of its shape, a
  program entry the `ShaderProgramDescription` (with the pipelines compiled for it), a texture entry the `Texture`. The name
  is a `wptr` (the framework's weak handle), NOT a share. At a frame's end `ContentCaches::endFrame` ends
  every entry whose weak handle has expired (`ContentGeometry::sweepUnheldGeometries` ends geometry bindings then `StreamCache::sweepUnheld` ends stale streams, `ContentPrograms::sweepUnheldPrograms`,
  `ContentImages::sweepUnheldTextures`). The `wptr` is the whole probe: a value nobody holds has ended, so its entries can
  answer no caller again. ONE OBJECT SPANS REVISIONS (`Texture::setImage` bumps `ref()`), so for the image cache the
  probe is the value AND the entry's key: a row whose `(id, revision)` is no longer the texture's current `ref()` can
  never be looked up again and is withdrawn by the same sweep. One withdrawal body per table serves both the host's
  announcement (`releaseContent`) and the sweep, so "when does this entry end" has one answer.
- **Why a weak handle and not a share** (`G1` / `G10`): a share held by the cache keeps the value alive for as long as the entry
  exists, so the answer to "did the host let go" could never be "yes" - the old probe (`useCount()` at the sweep) could only
  infer it by counting, and on programs that count was a census (`(description, variant)` rows times shares). The `wptr` is
  the framework's weak handle over the value's own control block: it answers `expired()` without keeping the value alive,
  and the last owning `sptr` drops the value with no call to anyone (`graphics-threading.md` 2.22,
  `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`); the entry
  still owns nothing, so a release, a supersession and a dropped object all end at the same rule.
- **Why holdings and not a policy**: a time window picks a number nobody can defend, and re-deriving "is this content alive"
  from the scene graph would put a second answer beside the host's own reference count (`G1`). The pin ADR
  (`ADR-2026-11-10-gpu-residency-pinned-by-content`) already says residency follows live content; this is that sentence
  implemented rather than approximated.
- **Why the sweep had to become a rule, not a case**: a shape revision is a NEW IDENTITY (`Geometry::revision()` moves
  with a shape setter -> the next `description()` builds the next value, `DescriptionCache` keeps one), so `releaseContent(Geometry)` can only ever name the CURRENT revision - a
  superseded one is unreachable from the host, and a DROPPED geometry has no object left to hand the verb at all. Ending them
  by holdings is the only spelling that a host does not have to participate in; without it, a host that regenerates a shape
  (the in-tree one is `FpsOverlay::writePattern`) keeps one entry's streams and its own `Buffer<float>` per regeneration for the
  session's life.
- **What it deliberately does not end**: culling and hiding do not move a revision, so the geometry still holds its
  description and the entry stays (F27 / F28 - becoming visible again retransmits nothing). A frame that is still recording,
  a cached publication and a host-held command list all hold the description, so a sweep can never take what a submission may
  still name - it is a stronger guard than the entry-share the park uses, and the park still decides *when* the objects go.
  Neither does a second driver: a frame end on one driver runs while the other driver is still recording, and that body's
  commands hold what they resolved, so the entry stays for the whole recording and ends at the first frame end after it
  finished (`VkMultiSessionTest.AFrameEndBesideARecordingDriverKeepsTheContentThatDriverNames`).
- **Cost**: O(#resident entries) once per frame - one acquire load of a cell per entry. The old program probe walked a reused
  census vector because one revision held one share per variant; that is gone with the share, so no sweep allocates and no
  sweep needs a second pass. It is the same order the stream sweep already paid: a frame walks the entries that exist, never
  the content (§2.5's "holding is identity" argument).
- **Boundary**: the sweep ends entries, it does not decide residency POLICY. `releaseContent` still exists for a host under
  memory pressure that wants to keep its objects, and nothing here reintroduces a cap or a window (§2.15, `T27`).
- **Cases**: `VkResidencyTest.ASupersededShapeLeavesTheResidencyItReplaced` (a kept command list holds the old shape, so the
  entry stays; dropped, the next frame's end releases it), `VkResidencyTest.ContentTheHostNoLongerHoldsLeavesResidencyBehind`
  (a closed document's geometry, texture and pipeline leave while the open one's stay),
  `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` (two devices cache one geometry and one program, the host's
  last reference is dropped on a THIRD thread while both frame, and both ledgers reach zero at their own frame end - with
  no shared accounting, which is the case a device-side share reddens on both) and
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` (the lookup, not the sweep, refuses a row whose value
  ended before a later texture took the address) and `VkResidencyTest.AnEditNoFrameDrawsLeavesTheSupersededTextureBehindAtOnce`
  (a texture's superseded revision leaves at the frame end even when no frame samples it: the row is live only while its
  key is the texture's current `ref()`, so the image and its bytes drop without waiting for the session or the object to end;
  removing the key arm reddens `live` and `bytes`). The sweep cases are red with the sweep arms off, and each arm restores
  exactly its own assertion.

### 2.26 The binding numbers are one table, and the shader texts are checked against it (`G1` / `G12`)

- **What it is**: `ContentAbi.hpp` states every `(set, binding)` the engine's shader ABI uses - the content set's material
  (`kMaterialBinding`), its texture slots (`kTextureBindingBase` + `TextureSlot`), the lights (`kLightsBinding`), the shadow
  pair (`kShadowMapBinding` / `kShadowBlockBinding`); the full-screen set's samplers (`kFullscreenSamplerBindingBase`..) with
  the SAME lights and shadow pair; and set 1's per-draw block (`kDrawSet` / `kDrawBinding`). The set layouts
  (`ContentPrograms::create`), the descriptor writes (`DescriptorSetCache::buildContentSet` / `buildFullscreenSet` / `buildDrawSet`)
  and the recorder's offset order (`ContentDraw`) read those names; the table's own arithmetic is held by `static_assert`
  (the slots fit between the material and the lights, the shadow block is the map's binding + 1, the full-screen samplers
  end before the lights).
- **Why the GLSL needs a gate and not only the header**: a shader number cannot be included from C++ - the shipped sources
  must also compile standalone through `scripts/vn_shader_check.sh` - so `scripts/check_vk_bindings.py` (ctest
  `vk_bindings`) READS BOTH SIDES and compares: `vine_params.glsl`'s three blocks, the `vn_<slot>Map` samplers against the
  `TextureSlot` order, and the engine's `shadowBindings(<set>, <map binding>)` generator call. A mismatch cannot fail a
  build: the pipeline is created, the descriptor is written, and the shader reads whatever sits where it declared - a VUID
  only with the validation layer installed, and a plausible picture on a software rasteriser.
- **Why it was worth doing now**: the seam had already drifted. `BuiltinShaders.hpp` documented the shadowed deferred
  program's map at binding 5 and its block at 6 while the generated text and the full-screen layout said 7/8;
  the same numbers were also spelled as literals in the set-layout creation and in the descriptor writes.
- **Boundary**: the gate compares numbers and never restates them - it parses the constants from `ContentAbi.hpp` and the
  slot order from `MaterialParameters.hpp` - and a constant, block, slot or generator call that disappears is a finding too, so
  a rename cannot silently shrink what is covered.
- **What deliberately stays**: the recorder's two `pDynamicOffsets` arrays are hand-ordered by the layouts' binding order
  (Vulkan matches offsets by order, not by name), because both sets use binding 0 - a table-driven loop would need
  `(set, binding)` pairs and a switch to pick each slice offset, which is more machinery than the four-line array it would
  replace.
- **Cases**: `ctest -R vk_bindings` (mutation: the lights moved to binding 5 in `vine_params.glsl` and the generator's map
  moved to 5 both redden, one finding each) - plus every device case, because the whole picture rests on the bindings it
  checks.

### 2.27 A device limit is read once, refused against, and defaulted to a floor (`G1` / `G4` / `G10`)

- **What it is**: every `VkPhysicalDeviceLimits` field this backend consumes is read in the session bring-up
  (`DeviceCore::open()`, defined in `src/internal/DeviceLifecycle.cpp`) and forwarded
  as a NUMBER - `Capabilities::Limits` states it to the host, and `TargetTable::Limits` carries the ones a build compares
  against (the sample-count set, the colour-attachment ceiling, the extent ceiling). `properties.limits.` appears in that
  TU and nowhere else, which is the same rule `check_vk_exposure.py` applies to `Vk*` in the shell, one level down.
  The census is a GATE, not a sentence: `scripts/check_vk_limits.py` (ctest `check_vk_limits`) fails when
  `properties.limits.` appears outside `DeviceLifecycle.cpp` - measured 2026-12-03, the sentence stood
  while two fields were consumed and never read.
- **Why ONE number for the extent**: an attachment is an image (`maxImageDimension2D`), the rendering instance covers an
  extent (`maxFramebufferWidth` / `maxFramebufferHeight`) and a viewport (`maxViewportDimensions`), and one target must
  fit all of them - so `Capabilities::limits.max_target_extent` is their MINIMUM, read once. A declaration above it is
  refused by `TargetTable::ensure` (`vk.target.extent_above_limit`, one episode, `DiagnosticLimit{ requested, supported }`)
  before `vkCreateImage` could receive a spec-invalid extent whose failure shape is the driver's and whose report would
  blame the memory. Zero extents keep their own episode (`vk.target.size_unknown`).
- **A TEXTURE gets its own number, of the shapes it is built in**: `ContentImages` passed `Texture::width()` / `height()`
  straight into `vkCreateImage`, so a texture above `maxImageDimension2D` (or `maxImageDimensionCube` when a six-layer
  texture sets the cube flag) reached the driver as a spec-invalid call (`VUID-VkImageCreateInfo-extent-00944` /
  `-00945`) whose refusal read as a memory problem. `Capabilities::limits.max_texture_extent` is the SMALLER of those
  two answers - one number that holds for either shape - and `ContentImages` refuses above it before the create, naming
  both numbers. The refusal travels the content path's existing vocabulary (`vk.content.material_texture_skipped` /
  `vk.content.fullscreen_import_skipped`), so the failed slot's presence bit stays CLEAR and the stages contribute the
  material's factor, not the stand-in texel (the rule `vine_material.glsl` states - the failed slot's bit is the
  shader's switch, and `T25`'s case is its witness).
- **Why the defaults are FLOORS**: `TargetTable::Limits`' defaults are what Vulkan GUARANTEES (4 colour attachments, 4096
  in either dimension, 1 sample), never what it ALLOWS (`maxColorAttachments`' maximum is the API's 8). The count default
  used to be that 8 while the field's own doc said the API ceiling is "never a substitute" for the device's answer - a
  table built without the device's number would have accepted the 5..8 range on a 4-attachment device, which is the
  defect fixed on the live path. A default that under-promises refuses what the device might serve; one
  that over-promises draws what it may not.
- **Why some limits need no ask at all**: the push range is 128 B (Vulkan guarantees `maxPushConstantsSize >= 128`) and a
  content pass binds `kTextureSlots + 1` samplers (guaranteed `maxPerStageDescriptorSamplers >= 16`), so the guarantee is
  written as a `static_assert` in `ContentAbi.hpp` - a table that outgrew the floor fails the BUILD instead of failing
  on some device. The same argument covers every uniform descriptor RANGE: `maxUniformBufferRange`'s floor is
  16384 and the four block sizes are compile-time values, so one `static_assert` holds them under it - while
  the batch record binding is the one storage descriptor: its dynamic chunk range is bounded by
  `maxStorageBufferRange` and its offset by `minStorageBufferOffsetAlignment` (`DeviceFacts::batchRecordBufferLayout`).
- **A SAMPLER'S TWO QUALITY REQUESTS ARE CLAMPED**: `Sampler::anisotropy` and `Sampler::lod_bias` are requests, and a
  value past `maxSamplerAnisotropy` / `maxSamplerLodBias` is a spec-invalid sampler
  (`VUID-VkSamplerCreateInfo-maxAnisotropy-01728`, `-mipLodBias-01069`), so `ContentImages::samplerFor` answers with the
  device's number - which is the number `Capabilities::limits.max_anisotropy` / `max_sampler_lod_bias` reports, so a host
  showing a slider can read the same answer instead of learning it from a clamp. The anisotropy row ten lines above is
  the positive control the coverage finding was measured against.
- **A SAMPLER'S COUNT IS REFUSED, NOT CREATED**: the cache creates one device sampler per distinct `Sampler` value, and
  the spec's note on `maxSamplerAllocationCount` says exceeding it is undefined behaviour - so the (N+1)th state is
  refused (`vk.content.sampler_skipped`, with both numbers in `DiagnosticLimit`) and the slot reads with the default
  sampler. `Capabilities::limits.max_sampler_count` is the same number, so a host animating a sampler field knows the
  bound it is spending. The cache is a hash table keyed by the value, so a session with many distinct
  states does not pay a linear walk on every textured slot; equal states (including `-0.0F` / `+0.0F`) share one row,
  and that row carries both the handle and its generation token, so one probe answers both (no reverse handle map).
  The residual cost is stated where it is paid: samplers are NEVER evicted, because a cached
  descriptor set and an in-flight frame may still name one, and an eviction protocol (park the sampler, track its
  readers across drivers) has no consumer today (`G8`). The ceiling is therefore a session-long budget.
- **A SAMPLER STATE NO DRIVER CAN BE HANDED IS REFUSED, NOT APPROXIMATED**: a non-finite field (which would also miss the
  cache every frame - a NaN never equals itself), an inverted LOD range (`min_lod > max_lod`,
  `VUID-VkSamplerCreateInfo-maxLod-01973`, which no level satisfies) and `AddressMode::MirrorClampToEdge` on a device
  whose optional `samplerMirrorClampToEdge` feature is not enabled (`VUID-VkSamplerCreateInfo-addressModeU-01079`) are
  SHAPES rather than quantities: reinterpreting either would silently change what the host authored, so they take the
  same named refusal as the count. `DeviceLifecycle` asks the chosen device for the mirror-clamp feature once and
  enables it when offered (`DeviceFacts::sampler_mirror_clamp_to_edge` / `SamplerCache`); the feature is optional in 1.2/1.3, so the
  refusal stays reachable. Witness: `VkContentDrawTest.AMirrorClampSamplerIsServedOnlyWhenTheFeatureIsEnabled`. The
  texture's pixels are untouched - only the read state is replaced - so this code is separate from the skipped-slot one.
- **THE RASTER AND FORMAT GATES SIT BESIDE THE LIMIT GATES** (/ F5): `VK_POLYGON_MODE_LINE` / `_POINT`
  are clamped to `FILL` when `fillModeNonSolid` is not enabled (`StateMapping::polygonMode(mode, fill_mode_non_solid)`,
  `VUID-vkCmdSetPolygonModeEXT-fillModeNonSolid-07424`) - the capability bit already says `Wireframe` is unavailable;
  and a texture format is refused before `vkCreateImage` unless the device's `VkFormatProperties` backs both
  `SAMPLED_IMAGE` and `TRANSFER_DST` (`textureFormatFeatures` / `supportsTextureFormat`, matching the image's usages and
  `VUID-vkCmdCopyBufferToImage-dstImage-01997`). A sample count above Vulkan's 64 is refused by
  `ensureBuildableSamples` even when it is a power of two
  (`CoreTimelineTest.APowerOfTwoAboveSixtyFourIsNotASampleCount`). Witnesses:
  `VkStateMappingTest.PolygonModesAndTopologiesMapOneToOne`'s feature-gated rows and
  `VkBackendTest.ATextureFormatIsUploadableOnlyWhenTheDeviceBacksSamplingAndTransfer`.
- **Boundary**: `DynamicRendering`'s stack arrays are sized by the API's 8 (`kMaxColorAttachments`) and trust the table to
  have refused more; the extent has no API ceiling, so it is the device's answer alone.
- **Cases**: `VkContentTargetTest.ATargetAboveTheReportedExtentLimitIsRefusedNotDrawn` (the request is the REPORTED
  ceiling + 1, so the case holds on any device; exactly one diagnostic with both numbers, and nothing built) plus
  `BackendTest`'s assertion that the answer is at least the guaranteed 4096 (`T21`), and
  `VkContentDrawTest.ATextureAboveTheDevicesCeilingIsRefusedAndItsSlotFlagStaysClear` (the texture is ceiling + 1 wide
  with ONE row, so the CPU-side image stays small and the refusal happens before anything is created; the control 1x1
  texture sets the slot's presence bit, the refused one leaves it clear - the probe draws the factor - and ONE
  `vk.content.material_texture_skipped` names both numbers: `T25`). The sampler half: `T27` (the clamp),
  `T28` (a shape refused), `T29` (the count refused), each with `BackendTest`'s floor assertions
  (`max_sampler_lod_bias >= 2.0`, `max_sampler_count >= 4000`) beside them.

### 2.28 The surface is the authority for what a swapchain may be (`G1` / `G3` / `G4` / `G7` / `G12`)

- **What it is**: `WindowSurface` (the pure surface-capability policy) provides
  `surfaceSwapchain(capabilities, formats, announced width, announced height)`, which resolves
  `VkSurfaceCapabilitiesKHR` and the format list into ONE value (`SurfaceSwapchain`: format pair, extent, image count,
  composite mode, current transform), and `Swapchain::create` fills `VkSwapchainCreateInfoKHR` from it without a second
  surface query - every field is INSIDE what the surface allows, narrowed by the three choices the function states
  (which pair out of the list, one image more than the minimum, which supported composite mode), so the request
  restates nothing and asks for nothing the surface refused (the earlier "every field is one the surface states"
  wording held for the extent and the composite MODE SET, not for those three).
- **Surface capability belongs to the session, not to one handle**: `DeviceWindows::surfacesEnabled()` says whether
  the instance was created with the served surface extensions and `swapchainEnabled()` whether the device enabled
  `VK_KHR_swapchain`; both are set from the presentation mode and machine availability independently of whether the
  creation handle was valid, so a valid `Handle` supplied after bring-up can still attach (otherwise `createSurfaceTarget`
  refuses with its explicit reason). On X11, `createXcbSurface` always goes through `openXcb`, which reopens a connection
  that `xcb_connection_has_error` reports dead, so a restarted X server can be served by a new window handle. The present
  transition passes the frame's `BarrierTally` (`WindowTarget::recordPresentTransition(commands, tally)`), so
  `Device::recordingNumbers` counts it with the frame's other barriers.
- **Which pair wins is ONE rule** (`G3` / `G7`): the FIRST pair of the HIGHEST rank, where rank 2 is an 8-bit sRGB image
  format, rank 1 any `SRGB_NONLINEAR` colour space, rank 0 anything else - within one rank the surface's own order
  decides. The rank is the engine's transfer-function rule, not a taste: the passes write linear, an off-screen 8-bit
  target stores linear, and the presenting target's `*_SRGB` format is the one place the encode happens
  (`RenderTarget::ColorFormat`, `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format`); wgpu reaches the same
  preference by sorting the surface's list with `sort_by_key(|fc| !fc.format.has_srgb_suffix())` (its `formats` doc
  names the first entry "preferred"), and vk-bootstrap lists the same two 8-bit sRGB pairs first. The priority is a
  value (`formatRank`), so a third tier is one edit; the two sequential scans it replaced encoded the same priority in
  loop order.
- **One refusal, one sentence** (`G1`): `SurfaceRefusal` names the causes and `surfaceRefusalSentence(SurfaceRefusal)`
  the words a host reads for each - `createSwapchain` prints it instead of re-spelling the three sentences, so a cause
  cannot arrive without words and two causes cannot share one. The format listing call is the authority on its own
  COUNT: the vector is sized by the count the second call writes, so a list that shrank between the two calls is not
  padded with entries nobody named, and a surface that lists none reaches `SurfaceRefusal::NoFormats` instead of a
  sentence spoken a second time.
- **Why it is a pure function**: no desktop produces the interesting answers, so the branches live in a value a test can
  drive (`VkWindowSurfaceTest`, `T22`): the `VK_FORMAT_UNDEFINED` sentinel, a free surface's clamp
  (`currentExtent` = `UINT32_MAX` into `minImageExtent`..`maxImageExtent`), the `minImageCount + 1` cap, the format rank
  (an 8-bit sRGB pair beats an earlier wider sRGB one, an sRGB space beats a non-sRGB first entry, and the earlier
  entry wins within a rank), and the composite fallback - whose last arm needs no test of its own because Vulkan states
  `supportedCompositeAlpha` has "at least one bit" set, so with OPAQUE / POST / PRE absent the remaining bit is
  INHERIT, a mode the surface supports.
- **Why a refusal is a value**: every window pass draws into the image, so a surface whose `supportedUsageFlags` has no
  `VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT` has no window target at all. Asking the usage before requesting it turns that
  into `SurfaceRefusal::NoColorUsage` (the acquire's `why` says it), instead of a `vkCreateSwapchainKHR` failure whose
  sentence names nothing. `NoFormats` and `ZeroExtent` are the other two, each with its own sentence
  (`surfaceRefusalSentence`).
- **Why the sentinel is substituted**: `VK_FORMAT_UNDEFINED` is the spec's "no preferred format" answer, not a format -
  `imageFormat` may not be UNDEFINED - so the classic `B8G8R8A8_UNORM` + `SRGB_NONLINEAR` pair is chosen, the same
  fallback vk-bootstrap uses.
- **What needs no resolve**: `presentMode = FIFO` (guaranteed), `preTransform = capabilities.currentTransform` (the
  transform the presentation engine applies), `imageArrayLayers = 1` (Vulkan guarantees at least one), and the window's
  pixels are read through the platform's capture, never a transfer - so the usage is exactly one bit.
- **Boundary**: an off-screen target's extent ceiling is the DEVICE's answer (§2.27); a window's is the SURFACE's
  (`currentExtent` / `min-maxImageExtent`), and `surfaceSwapchain` is where the second one lives.

### 2.29 The frame clock is the queue family's answer, not the device's floor (`G1` / `G4` / `G12`)

- **What it is**: the session bring-up (`DeviceCore::open()`) reads the CHOSEN family's
  `VkQueueFamilyProperties::timestampValidBits` where the family is chosen, carries it beside `queue_family`, and
  `queueWritesTimestamps(valid_bits, timestampPeriod)` - the one rule - decides both whether the query pool is engaged
  and whether `Features::GpuTimings` is advertised.
- **Why the device-wide bool was the wrong question**: `VkPhysicalDeviceLimits::timestampComputeAndGraphics` promises
  timestamps on ALL graphics and compute queues, so a false only says that promise does not hold for the whole machine.
  The family's own `timestampValidBits` is the answer for the queue every frame records on - Vulkan defines it as 0 (no
  support) or 36..64 - so the old gate refused the clock on a device whose chosen graphics family can write timestamps.
  That is the same shape in the mirror: a capability refused because a device-wide floor was read where the chosen
  family owns the answer.
- **Why 36, not "> 0"**: the spec's non-zero range starts at 36, so a count below it is an answer Vulkan does not
  define, and a clock that wrapped there would make the frame's tick arithmetic read as a negative or a tiny time. The
  period is the other half of the rule - ticks become nanoseconds through `timestampPeriod`.
- **Why one rule for two consumers**: a feature that answers YES beside a report that is always DISENGAGED is the
  defect `Capabilities.hpp` warns about; the pool and the feature now call the same predicate, and `VkPassTimingTest`
  asserts the agreement on a real device (disabling only the pool turns its two cases red).
- **The family's two COPY answers need no read**: the `GRAPHICS_BIT` that qualifies the family pins them -
  `minImageTransferGranularity` must be (1,1,1) and `queueCount` at least one (`VkQueueFamilyProperties`) - so every
  upload and readback (recorded in command pools of this family, at offset 0 with the image's own extent) is inside the
  granularity by construction, and queue index 0 exists without asking. A future transfer-only family would have to read
  both answers; the selection's comment says so where such a change would land.
- **Grounding**: wgpu's Vulkan backend enables its timestamp features from the chosen graphics family's
  `timestamp_valid_bits >= 36` ("Vulkan strictly defines this as either 36-64, or zero"), a value its adapter refuses
  without - the same per-family question this backend now asks; the spec's `VkPhysicalDeviceLimits` page states the
  device-wide floor and `VkQueueFamilyProperties` the family's answer.
- **Cases**: `VkDeviceChoiceTest`'s four clock cases (0 bits answer no clock whatever the device reports, 36/64 are a
  usable clock, 20 bits is not a clock, a zero period is not a clock; the `>= 36` → `> 0` mutation reddens exactly the
  20-bit case) plus `VkPassTimingTest` on a real device (`T23`).

### 2.30 Content streams live in device-local memory (`G1` / `G6` / `G10`)

- **What it is**: `MemoryPurpose::Stream` resolves a content stream (and the frame batch data buffer, §2.35) to a type
  in the device's LARGEST device-local heap (`MemoryAllocator`) - a small BAR-exposed host-visible window beside a much
  larger VRAM heap (GeForce RTX 3050: 224 MiB beside 8 GiB) is never preferred - and within that heap a
  `HOST_VISIBLE | HOST_COHERENT` type is preferred (integrated / unified memory). `StreamCache::upload` writes the bytes through the pool's persistent mapping when `map()` answers
  an address, and otherwise fills a host-visible staging buffer and records two buffer barriers around one
  `vkCmdCopyBuffer` on the frame's command buffer at the frame head (`recordCopy`; the `ContentImages` shape, with
  `BarrierPlan`'s buffer state rows). A stream is PENDING in its driver's upload batch in either case, and
  `StreamCache::batchCompleted` promotes it when the fence was waited - so a frame whose submission failed publishes
  nothing and the next frame uploads again (`G6`, the texture rule of §2.21 applied to streams);
  `ContentCaches::hasPendingUploads` ORs the two units, so a warm-up whose only work was a stream copy submits its
  transfer batch.
- **Why**: `T67` - streams used to live in host-visible coherent memory, which on a discrete GPU is system memory the
  vertex fetch reads across PCIe on EVERY draw. Measured in MeshStudio with a 2.1M-triangle STL (6,315,108 per-corner
  vertices): `RTX 3050` + `UHD 770`, ~50 fps with the GPU at 90% against MeshLab's 120 fps at 15% GPU on the same file.
- **Boundary**: the stream buffers carry `TRANSFER_DST` (one creation site for the direct and the staged paths); `map()`
  admits only types that are `HOST_VISIBLE | HOST_COHERENT`, because the pool never flushes and a device-local type that
  is host-visible but not coherent takes the staged path instead. A stream's staging buffer is its batch's:
  `batchCompleted` destroys it and `batchAbandoned` parks it. A host-written stream adds no staging buffer, only its
  pending entry.
- **Cases**: `VkMemoryAllocatorTest.AStreamLandsInTheLargestDeviceLocalHeapAndIsWritableOnlyWhereThatHeapIsHostVisible`,
  `VkResidenceWireTest.ARefusedBuildIsWithdrawnInsteadOfPublished`,
  `VkResidenceWireTest.ARefusedInstanceUploadIsRememberedInsteadOfRetriedEveryFrame`,
  `VkPrepareUploadTest.APrepareWhoseSubmitFailsPublishesNothingAndTheNextFrameUploadsAgain`.

### 2.31 An episode set is indexed by its cause enum (`G1` / `G6` / `G11`)

- **What it is**: `ReportEpisodes<Cause>` (`internal/ReportEpisodes.hpp`) holds one `ReportOnce` per value of `Cause`
  (the enum ends with `Count`) in an array and derives `rearmAll()` from that array. `DeviceCore::MemoryReports` is
  `ReportEpisodes<MemoryRefusal>`; `TargetTable` uses `ReportEpisodes<TargetRefusalCause>` for its build refusals;
  `FrameDriver` uses one `ReportEpisodes<FrameCause>` (`FrameReentry`, `NoRunnablePass`, `Content`, `LightsDropped`,
  `PrepareForeignTarget`) instead of loose `ReportOnce` fields; `DeviceWindows::Reports` keeps two sets (`Creation` and
  `Window`), so `rearmCreation()` ends only the creation episodes while `rearmAll()` ends both.
- **Why**: an episode set used to be N named `ReportOnce` fields beside a hand-written `rearmAll()` that named every one
  again. A condition added without a line in that list compiled cleanly, reported once and then stayed silent for the
  rest of the session - the failure mode the one-report-per-episode rule exists to prevent, hiding behind a list no
  compiler checked. The cause enum is the table: adding a cause grows the set and its re-arm together (`G1`: one
  definition, `G6`: one mechanism, `G11`: a refusal that cannot be heard again is a trap).
- **Boundary**: `rearmAll()` is a BOUNDARY operation (a session starting, a window target handed out), never a policy;
  the site where one condition ends still calls `episodes[cause].rearm()` (or `window[cause].rearm()`). The cause enums
  remain the vocabulary: `MemoryRefusal` carries a `Count` sentinel reports never carry, and the no-default switches in
  `memoryRefusalClause` / `noteMemoryRefusal` still force a new cause to state its clause, severity, category and code.
  A set does not make reporting thread-safe across causes: each `ReportOnce` is atomic, walking the set is the owner's
  boundary operation.
- **Cases**: `CoreReportEpisodesTest.EveryCauseHasOneEpisodeAndRearmAllCoversTheWholeSet`,
  `CoreReportEpisodesTest.WindowCreationAndWindowEpisodesRearmApart` (`test_vk`, device-free).

### 2.32 One factory creates every image and view (`G1` / `G6` / `G10`)

- **What it is**: `detail::createImage` / `destroyImage` and `detail::createImageView` / `destroyImageView` in
  `internal/ImageResource.hpp` are the only code that spells `VkImageCreateInfo` / `vkCreateImage` and
  `VkImageViewCreateInfo` / `vkCreateImageView`. The factory fixes the birth rules every image shares - 2D, optimal
  tiling, exclusive sharing, the barrier table's `Undefined` layout, device-local memory - and binds a
  `MemoryAllocator` slice; a caller states only its own facts (`ImageSpec`: extent, format, usage, mip/layer/sample
  counts, flags; `ImageViewSpec`: type, format, aspect, exposed counts). A failed create, memory refusal or bind
  leaves `image == VK_NULL_HANDLE` and an invalid slice, destroying the image and returning the slice it could not
  bind; a failed view leaves the view null.
- **Why**: `TargetObjects` (target attachments and depth pictures), `ContentImages` (texture revisions and 1x1
  stand-ins) and `WindowTarget` (swapchain views and the depth image) each repeated create -> requirements ->
  allocate -> bind -> view and carried their own partial-failure cleanup. The rules were already the same, so the
  copies were a place for a new image kind (a layered target, a new attachment) to miss one of them or to leak on a
  refusal. One factory keeps the birth rules, the slice ownership and the cleanup in step (`G1` one definition,
  `G6` one mechanism for three callers, `G10` no half-built image or slice can survive a failure).
- **Boundary**: the factory decides only the shared birth rules and allocation/binding mechanics; extent, format,
  usage, samples, mips, layers and flags stay the owner's policy, and the device-limit / format-feature checks and
  their diagnostics stay with `TargetTable` / `ContentImages` (`G4`). The pool still reports its own refusal through
  its failure sink (`MemoryAllocator`); the returned `ImageCreateError` lets a caller keep its own sentence. The
  unit is low-level and seam-free (`C10`), so it can move with `HostBuffer` / `MemoryAllocator` when a consumer needs
  them beside the plugin (`G8`).
- **Gate**: `scripts/check_vk_image_creation.py` (ctest `vk_image_creation`) fails on `VkImageCreateInfo` /
  `vkCreateImage` / `VkImageViewCreateInfo` / `vkCreateImageView` outside the factory and asserts the factory still
  names all four entry points.
- **Cases**: `VkImageResourceTest.ImageFactoryBindsASliceAndCleansUpARefusedAllocation` (`test_vk`: success binds
  a slice and view; an injected block refusal returns `MemoryRefused` with a null image, invalid slice and no live
  allocation) and `T36`.

### 2.33 Structural refactor: one owner per device boundary (`G1` / `G4` / `G10` / `G14`)

- **What is**: the 2026-12-29 refactor split the device's shared boundaries into explicit owners. `WindowConnection` holds
  a platform connection behind a lease (`shared_ptr` impl) that every `WindowSurface` keeps alive until its last surface
  drops; `WindowSystem` reopens a dead XCB connection without cutting live surfaces. `Swapchain` owns its images, views,
  per-image semaphores, acquire semaphore and depth attachment; `PresentationDevice` maps acquire/present/surface/chain
  outcomes into actions and destroys the chain only after `DeviceQueue` proves wait-idle. `DeviceQueue` owns every
  queue/fence/swapchain raw call (`DeviceQueue.hpp` / `DeviceQueue.cpp`), its queue lock, numbered submission protocol,
  transient fence and retired-fence list; fence waits run outside the queue lock. `WindowTarget` carries one typed
  `PresentationState` (`Ready` / `NeedsSwapchain` / `SurfaceLost` / `Detached` / `NotAttached`) plus the explicit
  device-binding flag (window presence is `handle.isValid()`; no `detached` mirror), and `DeviceWindows`
  exposes report methods and `pump`/`close` instead of a mutable reports object. `DeviceFacts` (`DeviceFacts.hpp` /
  `DeviceFacts.cpp`) is assembled once in `SessionOpen`, published whole under the facts guard, copied into each unit
  that retains it (no borrowed facts pointer outlives `create`/`open`), and borrowed only for a single call such as
  `capabilities()`; `Capabilities` is derived on call. `FrameClock`
  (`FrameClock.hpp` / `FrameClock.cpp`) owns the timestamp query pool, cadence, boundary writing and readback, and routes
  `VK_ERROR_DEVICE_LOST` from a query read to `DeviceCore::noteDeviceLost`. `ContentUploadBatches`
  (`ContentUploadBatches.hpp` / `ContentUploadBatches.cpp`) is the ONE batch-id authority, owning ids, three-valued
  verdicts and staging quarantine behind a move-only `ContentBatchHandle` that observes the coordinator's lifetime
  through a weak token (a handle outliving its coordinator turns empty and destroys inertly), and its no-throw `open`
  answers an empty handle when its open table cannot allocate; `StreamArena` (`StreamArena.hpp` / `StreamArena.cpp`)
  owns device-local arena blocks and the per-batch host-visible staging arena with one batch barrier for every touched
  block, and releases a block it created when its own container allocation fails so its no-throw verbs answer failure
  instead of leaking or terminating. `FrameDriver` owns its teardown through a destructor (not only `DeviceCore::close`)
  and is declared after every resource it borrows, so reverse member destruction releases drivers before the caches,
  queue, pool and device; `ContentCaches` declares its batch coordinator after its participant units (reverse
  destruction drops the coordinator first) and clears each unit's park seam before closing open batches. Frame-level
  read-set policy (`resolveShadowSource`), content-total deltas and residency-report composition live on `FrameDriver`
  rather than `DeviceCore`; `ProgramStore` / `PipelineStore` keep their reverse program index consistent with the
  primary table on a failed insert (rollback destroys any already-created row/module or pipeline), so a release or
  sweep can always find and withdraw every row. `ResourceTokens`
  (`ResourceTokens.hpp`) mints device-scoped generation tokens for texture views, target views, samplers and ring buffers
  and every descriptor/cache key carries the token beside the handle. `DynamicStateContract.hpp` is the one X-macro table
  of declared dynamic states and recorder shadow fields used by `PipelineBuilder` and `ContentDraw`. `TargetObjects`
  carries `ColorAttachments` (parallel picture/sample columns, zero-copy spans, view tokens) and `DepthAttachment`
  (`Owned` or `Borrowed` with the lender weak edge and last-seen picture token); `TargetTable::ensure` extracts a
  reusable `TargetRequest`, validates it through pure `evaluateTargetRequest` (`TargetPolicy.hpp`), compares the
  lender's current picture token and forces a borrower rebuild when it moved. `ContentPrograms` coordinates the
  separated `ProgramStore` (compilation, modules, compile refusals) and `PipelineStore` (layouts, cache, pipelines,
  refusals) under one lock proof and retirement seam, destroying pipelines before program modules. `FrameHead` owns a
  reusable per-frame geometry-plan table (`GeometryPlan`, `GeometryBinding`) keyed by stream identity and offset
  through a stamped hash index (reused across frames), so repeated placements share one vertex binding plan; one
  binding vector carries both the key facts and the recorder's buffer/offset, so no second vertex-stream vector is
  stored;
  `FrameWorkspace` groups the reusable per-frame head/recording/claims/admissions/tally/book-staging values on the
  driver; `FrameRun` is the one open/release transaction for `executeFrame` and `prepareFrame`, and the driver's
  refusal episodes are one `ReportEpisodes<FrameCause>` set. `FrameClock` owns the reused timestamp sample buffer.
- **Why**: these units remove the cross-boundary races and double books of the previous shape: a dead connection outliving
  its surfaces (T126), swapchain waits outside the device gate and surface-loss answers being flattened (T125), queue calls
  bypassing the queue lock, capabilities/limits duplicated across post-create setters, staging freed on an unproven submit,
  per-stream buffers and barriers, raw-handle cache keys colliding after handle reuse, and target views absent from the
  descriptor key. Each boundary is a `G1` concept with one owner, `G4` states its failure as a value, `G10` exposes its
  cost witness, and `G14` groups values by the resource and lifetime they describe rather than by call cost.
- **Boundary**: public SDK types, plugin ABI, value layouts, Vulkan 1.3 floor, one-frame-in-flight contract and hot-path
  allocation/lock discipline are unchanged. The structural waves are landed; residual performance work such as the
  fixed 200k-face/edge B-rep benchmark and record-copy cost tracking stays in `../backlog/brep.md`.

### 2.34 Structural follow-up: value-owned facts and single-source state (`G1` / `G4` / `G14`)

- **What is**: the 2026-12-30 main-body pass completed the ownership rules the preceding structural wave introduced.
  Every unit that keeps device facts now owns an immutable snapshot taken at `create`/`open`: `ContentCaches` keeps
  its three scalars (line width, fill-mode support, uniform alignment), `ContentImages`/`SamplerCache` keep the
  `DeviceFacts` value, `MemoryAllocator` keeps its facts value (both open overloads), and `TargetTable` keeps its
  facts value; no unit retains `const DeviceFacts*` across the call. `WindowTarget` states one presentation state plus
  the device-binding bit: window presence is derived from `handle.isValid()`, the duplicate `detached` mirror is gone,
  and every transition (`attach`, failed move, surface loss, rebuild) updates those two facts together. The unreachable
  pre-submit `ContentUploadBatches::abandon` callback was deleted; batch lifetime is exactly `open` -> `finish(verdict)`
  -> `close`. `FrameHead::frameSerial` advances only when `beginFrame` opens a generation (not again at `clear`), and
  `FrameDriver::destroy` clears its claims, head, recording records and admissions before releasing the driver's shared
  objects. `FrameDriver::prepareFrame` arms upload settlement only once its command buffer has begun. The device
  façade uses `DeviceCore::deviceUp()` as the one initialized rule, and the unused debug-utils object-name entry point
  and stale `DeviceCore -> WindowTarget` friendship were removed.
- **Why**: `G14` places facts with the unit whose lifetime they share; a raw borrowed pointer requires a hidden
  clear-order rule and already produced a dangling read under ASan when a temporary `DeviceFacts` crossed `create`.
  `G1` keeps one answer for "is this window present, attached, or ready", and `G4` makes no-throw declarations truthful:
  the allocating timeline/queue/readback/image/target/window helpers that removed `noexcept` now let host allocation
  failure propagate instead of terminating, while destructors and teardown remain no-throw. `G3` removes the unreachable
  batch-abandon branch and the early prepare-batch moment.
- **Boundary**: public SDK types, plugin ABI and value layouts are unchanged; the facts snapshots are private to the
  backend's `internal/` units. The frame-head reuse witness and recording cost model are unchanged (the snapshot copies
  happen once per session, not per frame). Witnesses: `TargetTableTest.TheTableKeepsTheFactsItWasOpenedWith`,
  `VkContentImagesTest.TheCacheKeepsTheFactsItWasCreatedWith`,
  `VkMemoryAllocatorTest.ThePoolKeepsTheDeviceFactsItWasOpenedWith`,
  `VkContentDrawTest.ContentCachesKeepTheFactsTheyWereCreatedWith`, and the existing window state cases
  `VkProbeTest.AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain` /
  `VkWindowPresentTest.AWindowFrameIsDrawnAndPresented`.

### 2.35 Batch recipes, staged records and indirect runs (`G1` / `G4` / `G10` / `G14`)

- **What it is**: a `DrawPacket` carrying `DrawBatchList` is resolved by `ContentPlanner::planBatchPacket` into one
  `FrameHead::BatchPlan` per recipe and compact `RecordPlan`s, then recorded by `ContentDraw::recordBatchPacket`. A recipe
  resolves the program variant (`VN_BATCH_DRAW`), pipeline (`PipelineKey::batch_draw`), material entry and state once; the
  batch draws through `VineBatchView` (128-byte push: folded `clip_from_world` + `view`) and the set 1 binding 0
  `VineDrawRecords` std430 storage buffer exposed as `VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC`. `DeviceFacts`
  computes one dynamic chunk (`batchRecordBufferLayout`: largest multiple of `lcm(minStorageBufferOffsetAlignment,
  sizeof(VineDrawBlock))` under `maxStorageBufferRange`); `ContentPlanner` splits runs at chunk boundaries and records the
  run's `record_buffer_offset`, while `FrameDriver` packs records linearly, writes `firstInstance = slot % chunk_records`
  and pads a multi-chunk staged record region to whole chunks (a single-chunk frame clamps its descriptor range to
  the buffer capacity) so a frame larger than the storage range still draws without padding small frames to a full
  chunk. `FrameScratch`
  owns the per-driver batch record/indirect buffer in `MemoryPurpose::Stream` memory: when the device's device-local
  heap is host-writable (integrated / unified) the frame writes the mapped device buffer in place with no copy and no
  transfer barrier; otherwise a host staging buffer is copied before the rendering passes with the `bufferBatchRead`
  barrier. Each `BatchRun` (pipeline/geometry plan/index buffer/offset/indexed/reversing-winding/chunk key) binds once
  with four dynamic offsets (material, lights, shadow block, record chunk) and issues one `vkCmdDrawIndexedIndirect` or
  `vkCmdDrawIndirect`. Descriptor binds go through the recorder's shadow (§2.19), so distinct-stream runs that share a
  packet/material/chunk binding skip repeat `vkCmdBindDescriptorSets` calls. `RecordingNumbers` reports `batches`,
  `batch_runs`, `indirect_draws`, `batch_records`, `fallback_draws`, `descriptor_binds`, `batch_buffer_bytes` and
  `batch_buffer_direct`.
- **Why**: `G10` / `G11` - per-draw binds, push constants and descriptor writes are command-buffer state and cannot vary
  inside one indirect call; drawing a 500k same-recipe scene through one record buffer removes the per-record recording
  cost while keeping the derived order. `G14` - the record buffer is frame scratch (not content residency), while the
  backend's geometry identity table (`ContentGeometry::GeometryTable`) is a dense open-addressed table and a batch
  admission uses one `ResidencyClaims::admitMany` lock for all distinct geometries (`ContentGeometry::ensureGeometryBatch`).
  A one-record recipe uses the legacy launcher because staging a record and issuing one indirect command reduces no draw
  call; the per-packet admission scratch, the batch layout key and the admission vectors are retained across frames so
  steady planning allocates no per-packet vector. The admission pass checks a shared stream upload's liveness once per
  call through a scope-local checked-upload table; a live geometry entry's stream-binding plan is memoized per head
  (`geometryPlanForEntry`) across passes and records, the pipeline key's vertex layout is filled in place into the
  per-head key scratch, and the packet holds raw description pointers only for the duration of planning. The planner's
  per-packet geometry scan is one helper (`admitBatchGeometries`, backed by `BatchAdmissionScratch`): it maps each
  distinct geometry identity to one unique index, records that index per record, fills each unique row's primitive
  count once at admission, and fills its admitted entry, refusal and shared geometry plan once on first valid use
  (`resolvedBatchGeometry`), so a packet with thousands of records of one geometry asks the admissions memo and the
  geometry-plan memo once, not per record (`RecordingNumbers::geometry_memo_probes` is the probe witness). The recorder
  resolves a material entry's ring slice and content descriptor set through two helpers shared by both recording
  loops (`ensureMaterialSlice` / `ensureContentSet`), backed by the per-frame `MaterialState`, so later runs of a
  batch plan reuse the entry's content set (counted by `content_set_reuses`); vertex/index binds and descriptor
  binds go through `bindVertexStreams` / `bindIndexStream` / `bindDescriptorSets`, so both loops share one shadowed
  state rule.
- **Boundary**: the legacy `DrawItem` path, host programs and full-screen draws keep their ABI and recorder. A recipe whose
  vertex stage does not declare the batch storage binding, or a device whose `batchedDrawsSupported` check lacks
  `multiDrawIndirect`, `drawIndirectFirstInstance` or the record storage range, falls back through the legacy recorder.
  A one-record recipe takes the same legacy fallback (its geometry is admitted by the fallback command, not the batch
  admission pass), so one-record packets stage no batch records and issue no indirect draw;
  `recordBatchPacket` walks plans in derived order so a mixed host/builtin packet keeps fallback commands in their place
  and re-pushes `VineBatchView` after a legacy push. A recipe whose batch-defined compile fails is retried in legacy form
  before refusal: if the legacy program compiles, the recipe falls back; the recipe is refused only when both fail. A
  pre-grouped list whose opaque grouping relied on the default `TestAndWrite` depth policy reports
  `vk.content.batch_depth_policy` and is refused when the pass uses `TestOnly` or `Disabled`. Capability is advertised as
  `Features::Feature::BatchedDraws`; a staged batch that cannot be allocated (or an unrepresentable staging layout)
  reports `vk.frame.batch_failed` and skips the frame, while reaching `maxStorageBufferRange` only adds dynamic chunks.
  `prepareFrame` resolves batch heads/uploads but never packs or copies frame draw data.
- **Witnesses**: `VkBatchDrawTest.OneIndirectRunDrawsEveryRecordAndMatchesLegacyPixels`,
  `VkBatchDrawTest.MixedRecipesSplitIntoBatchesAndIndirectRuns`,
  `VkBatchDrawTest.HostProgramsWithoutTheBatchDeclarationsKeepTheLegacyFallbackPath`,
  `VkBatchDrawTest.FallbackAndBatchRecipesKeepTheirDerivedOrder`,
  `VkBatchDrawTest.BatchStagingBufferIsReusedAcrossFrames`,
  `VkBatchDrawTest.BatchBufferIsWrittenInPlaceWhenDeviceMemoryIsHostWritable`,
  `VkBatchDrawTest.ReflectionSeesTheBatchDrawRecordsBinding`,
  `VkBatchDrawTest.ABatchCompileFailureFallsBackToTheLegacyProgram`,
  `VkBatchDrawTest.PreGroupedOpaqueBatchesAreRefusedUnderAnotherDepthPolicy`,
  `VkBatchDrawTest.SingleRecordBatchUsesLegacyRecording`,
  `VkBatchDrawTest.DistinctStreamRunsReuseTheBoundDescriptorState`,
  `VkBatchDrawTest.BatchRecordsShareOneGeometryResolutionLookup`,
  `VkBatchDeviceFactsTest.BatchRecordChunksFitStorageRangeAndAlignment`,
  `ResidencyClaimsTest.AdmitManyAnswersInOrderAndMatchesTheSingleKeyProtocol`,
  `VkResidencyTest.AGeometryBatchAdmitsEveryIdentityAndRemembersARefusedOne`,
  `TargetPolicyTest.BatchedDrawsRequiresBothIndirectFeaturesAndStorageRange`.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Device lifecycle and loss | instance / device / queue / command pool / fence; loss ends the session | landed |
| F2 | Physical device selection | ordered by `VkPhysicalDeviceType`, ties keep the first seen | landed |
| F3 | Window and swap chain | surface, FIFO, one present semaphore per image, a 1 s acquire timeout, rebuild | landed (Linux/X11) |
| F4 | Offscreen targets | dynamic-rendering attachment sets, MRT, MSAA + depth resolve, borrowed depth, resize keeping the pipelines | landed |
| F5 | Content drawing | program → SPIR-V → pipeline (the pipeline states a vertex AND a fragment module, §2.22); state mapping; vertex / index / instance streams | landed |
| F6 | Fullscreen drawing | the screen ABI (source pictures, then the pass' imported textures); depth forced to Disabled; binds the shadow map the pass resolved | landed |
| F7 | Textures and samplers | revision cache, the 1×1 2D/cube stand-ins, uploads before the rendering instance | landed |
| F8 | The constant ring | one persistently mapped buffer per frame, slices + dynamic offsets | landed |
| F9 | Descriptor-set cache | cached by (the view set, the shadow map); released entry by entry, swept periodically | landed |
| F10 | Device memory pool | blocks + slices, purpose / tiling, granularity, whole-block mapping | landed |
| F11 | Readback | colour (RGBA8) and depth (D32); its own pool and fence; one counted wait per readback | landed |
| F12 | Pipeline cache | a session `VkPipelineCache` + a device-keyed cross-session file | landed |
| F13 | Device clock | `FrameTiming` (sampled every 30 frames; engaged from the chosen family's timestamp bits, §2.29) | landed |
| F14 | Reports and diagnostics | `FrameReport`, `PrepareReport`, driver messages, `ReportOnce` | landed |
| F15 | The exposure boundary | zero `Vk*` in the shell; the `Handles` escape hatch; the gate script | landed |
| F16 | Batch content ABI and indirect runs | `DrawBatchList` recipes resolve once; staged `VineDrawRecords` + `VineBatchView`; one indirect call per run; legacy fallback | landed |

### 3.1.1 F1 Device lifecycle and loss

- **Behaviour**: `initialize()` creates the instance, picks the physical device, creates the device / queue / command pool / fence, then the window surface and the
  content path; `shutdown()` releases in the order "content → targets → windows → pool → device → instance" and is idempotent. A lost device is torn down before
  re-initialization; if that teardown is refused (the idle wait fails for a reason other than the loss), `initialize()` answers false while the dead session remains,
  instead of answering true beside `initialized() == false`.
- **Constraints**: `C1`, `C2`, `C6`.
- **Acceptance**: `T1` (the whole set), `BackendTest`'s initialise / shut-down round trip.
- **Caveat**: `P14` (the shut-down order: content → targets → windows → pool → device → instance).

### 3.1.2 F2 Physical device selection

- **Behaviour**: enumerate every physical device; FILTER each candidate by the session's floor (the Vulkan 1.3 version,
  the `synchronization2` / `dynamicRendering` features, and `VK_EXT_extended_dynamic_state3` with all three switches),
  then order the SURVIVORS by type (discrete 4 / integrated 3 / virtual 2 / cpu 1 / other 0), keeping the first seen on a
  tie; with a window, the family's present support is required as well. A device that misses a floor is not ranked at
  all, and when NO candidate serves the refusal names the floor the highest-ranked device missed - a fact about the
  machine, not about a device this backend picked (`DeviceChoice.hpp`'s `candidateRefusal`; the peers
  filter the same way: `vk-bootstrap`'s `PhysicalDeviceSelector`, Diligent's adapter enumeration).
- **Constraints**: `C7`.
- **Acceptance**: `T1`; `VkDeviceChoiceTest` (the predicate driven with fabricated offers - two real GPUs are not in CI);
  the choice is readable through `handles()`.
- **Caveat**: `P10` (device identity is half of the cache key).

### 3.1.3 F3 Window and swap chain

- **Behaviour**: `WindowSystem` creates the surface for a TAGGED handle (X11: `NativeApi::Xcb` uses `vkCreateXcbSurfaceKHR` on its xcb connection, `NativeApi::Xlib` uses `vkCreateXlibSurfaceKHR` on its Xlib display - the window `windowing::createWindow()` makes is Xlib; Win32: `NativeApi::Win32` uses `vkCreateWin32SurfaceKHR`); **the connection an API needs is opened on first use and held for the session**, so a session that serves one API never opens the other and a Win32 session holds none; the swap chain is FIFO, and its format pair, extent,
  image count and composite mode are the surface's own answers, resolved once (see the next bullet); **one present-wait
  semaphore per swap-chain image**; `vkAcquireNextImageKHR` has a 1 s timeout, and a timeout skips "this frame got no
  image" and reports once per episode; `OUT_OF_DATE` rebuilds and asks once more, while `SUBOPTIMAL` is an image WITH A REBUILD
  OWED - the meaning `present` gives it, so the frame draws and presents from the chain it has and the next acquire replaces it
  . A **Probe** session whose machine or device cannot present fails `initialize()` with a sentence
  before a window is made, and the same probe promise fails bring-up when its surface cannot be created or attached; a
  **Handle** session answers a warning and runs off-screen.
- **The surface states what the chain may be** (`G4`): `surfaceSwapchain` resolves the surface's capabilities
  and format list into ONE value (`SurfaceSwapchain`: format pair, extent, image count, composite mode, current
  transform), and
  `createSwapchain` fills `VkSwapchainCreateInfoKHR` from it - §2.28. Two answers that used to be assumed became
  explicit: the `VK_FORMAT_UNDEFINED` sentinel resolves to the classic pair, and a surface whose images cannot be colour
  attachments is refused as `SurfaceRefusal::NoColorUsage` before the create, not inside the driver. A failed
  `Swapchain::create` now resets every field through `destroy()` (a refusal leaves the value empty, T131), and an empty
  chain states extent 0x0 instead of a fabricated 64x64 default (`VkWindowSurfaceTest.AnEmptySwapchainStatesNoExtentInsteadOfAFabricatedDefault`).
- **A failed rebuild is a state, not an ending** (`G1`): a target that was ATTACHED owes a chain, and
  `destroySwapchain` - the one function that removes one - raises `needs_recreate`, so an acquire that finds no chain builds it
  instead of refusing. **The FIRST chain follows the same rule**: `attach` binds the surface and checks that the queue can
  present to it, and the first acquire builds the chain - so a window that is temporarily unpresentable (a zero-extent
  surface) is retried by the next frame instead of ending the session's presentation. THE FRAME WALK ASKS THE QUESTION EACH MODE NEEDS: a recorded frame asks for its IMAGE (the acquire, which
  is what repairs), a warm-up asks for the CHAIN (it acquires nothing, `P11`). Both used to ask `ready()` first, and because the
  rebuild destroys the old chain BEFORE it builds the new one, one failed rebuild - a zero extent, a refused
  `vkCreateSwapchainKHR`, a refused depth-image allocation - ended the window for the session. A failure after the new
  chain exists destroys that chain before returning, and an out-of-date acquire keeps the rebuild's own refusal
  sentence for the frame's report instead of replacing it with a generic "did not hand out an image".
  Case: `VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame` (the refusal injected through
  `Device::setMemoryBlockCreator`, the repair required of the next frame, and the pool's sentence heard as the cause).
- **An invalid creation handle does not strand a later valid window**: surface capability is enabled at
  instance/device creation whenever the mode presents and the loader offers the extensions, independent of whether a
  window is present at bring-up; `surfacesEnabled()` / `swapchainEnabled()` gate a later target attach. XCB connection
  liveness is checked on every surface creation (a dead connection is reopened). Witness:
  `VkWindowPresentTest.AValidWindowAfterAnInvalidHandleCanStillPresent`.
- **An unready presenter names its own cause** (`G4`): a window pass whose presenter exists but cannot present
  answers `vk.window.not_ready` with the window's own state (`WindowTarget::presentationState`: `Detached` / `NotAttached`, and
  `NoSwapchain` for a warm-up - a recorded frame asks the acquire, whose failure is `vk.window.acquire_failed` with the target's
  own sentence), while `vk.window.presenter_missing` is kept for "no presenter this device handed out" - the sentence used to
  accuse the host of a foreign presenter when the target's own rebuild had failed.
- **Constraints**: `C1`, `C2`, `R3`.
- **Acceptance**: `WindowPresentTest`, `ProbeTest`, `WindowSurfaceTest` (the synthetic surface answers, `T22`); `T6` (a real host).
- **Caveat**: `P13` (suspect the environment first when a window test goes red; the swap-chain semaphores are one per image and cannot be shared).

### 3.1.4 F4 Offscreen targets

- **Behaviour**: `TargetObjects` holds the colour / sample buffer / depth / depth-resolve images and views, and the layout each
  one is in; a pass opens a **dynamic-rendering instance** over them (`beginPass` / `endPass`, and `DynamicRendering`), stating
  ONE load/store answer PER ATTACHMENT (`AttachmentPolicy::color_ops` / `depth_op`; a stated op overrides the group spelling) - so the HUD case (keep the picture, own the depth inside its rectangle) is two fields of one
  `VkRenderingAttachmentInfo` instead of a fourth load-op variant. The WINDOW owns the same pair (`WindowTarget::beginPass`), with
  a PER-IMAGE layout record: a swapchain image is `UNDEFINED` on its first use, `PRESENT_SRC_KHR` after it was presented, and
  the colour layout between two passes of one frame. A PRESENTED COLOUR ATTACHMENT IS ALWAYS `Store`d: `beginPass` overrides a
  stated `DontCare` (the compositor reads that image), while the depth is not forced, because it is not presented. An MSAA target draws into the sample buffers and resolves colour with
  `AVERAGE` and depth with `SAMPLE_ZERO` in the attachment info (`resolveMode` / `resolveImageView`, core 1.3 - no
  `vkCreateRenderPass2`); a depth-only target is a shadow map; a `shareDepth` target attaches the lender's depth picture and
  ALWAYS loads AND stores it (`TargetObjects::beginPass` overrides both halves - another target's image may never be
  cleared or discarded), and its
  barrier is recorded against that LENDER's image as a same-layout barrier: the dependency, not a transition. The borrow
  edge is also a CLAIM: a frame takes the LENDER as well as the borrower, so two drivers cannot write one depth image (and
  its ONE record) at once - a contended lender skips the pass and reports `vk.target.claim_conflict`, exactly like a
  contended target. The depth
  ATTACHMENT and the depth RESOLVE PICTURE keep separate layout records, because sampling the picture does not move the sample
  buffer - and every other image has its own record too (`color_layouts` per picture, `multisample_color_layouts` per sample buffer), which
  is what lets a colour picture a full-screen draw sampled return to the attachment layout on its own.
- **A target it cannot build is named at BUILD time**: a target with no usable extent answers `vk.target.size_unknown` and a borrowed
  depth of another extent answers `vk.target.borrow_extent_mismatch` when the host announces it, so the reason arrives with the
  announcement rather than at the first resize (a capability, not a difference -). A table opened without a park seam
  destroys a released record at once (`target.release` -> `destroyTarget`), as its `open` contract states, rather than
  dropping the record's share and leaking its images, views and pool slices
  (`VkContentDrawTest.AnUnparkedTargetTableDestroysAReleasedRecordAtOnce`). Build and resize allocation failures are
  `ReportOnce` episodes (`TargetRefusalCause::BuildFailed` / `ResizeFailed`), re-armed by the successful build or resize, so a
  retrying frame does not repeat the same `vk.target.build_failed` on every ensure.
- **Constraints**: `C5`, `C8`, `N2`.
- **Acceptance**: `MsaaTest`, `ContentTargetTest` (including `ABorrowChainAndASelfBorrowAreRefused`,
  `ALenderWithALiveBorrowerCannotBecomeABorrower`, `ALiveBorrowerKeepsItsLendersOwnedDepthPicture`,
  `ABorrowExtentIsCheckedAgainstTheBuiltLender`,
  `ReleasingALenderTargetDoesNotPinItsImagesBehindABorrower`,
  `ATargetWithNoAttachmentsIsNeverHandedBackAsABootstrapRecord`,
  `AnAllocationReportMayReadAndReleaseTheTableWithoutDeadlocking`,
  `VkMemoryFailureTest.ARepeatedTargetBuildFailureReportsOncePerEpisode` and
  `VkContentDrawTest.AnUnparkedTargetTableDestroysAReleasedRecordAtOnce`), `OffscreenClearTest`, `DeferredTest`,
  `TargetClaimFrameTest.ABorrowedDepthIsTheLendersToHold` (the borrow edge is a claim) and
  `VkFrameRecordTest.ADepthOnlyClearKeepsTheDrawnPicture` (a depth-only clear keeps the picture) plus
  `VkWindowPresentTest.AWindowFrameIsDrawnAndPresented`'s frame loop, which forces a presented image to be acquired again and is
  therefore the witness for the per-image layout record.
- **Caveat**: `P4`, `P15` (dynamic rendering inserts no dependency between two passes into one attachment).

### 3.1.5 F5 Content drawing

- **Behaviour**: `ShaderProgramDescription` → glslang → SPIR-V → `VkShaderModule`; the pipeline key is the
  this module's `PipelineKey` and NOTHING ELSE (kind, program identity + revision, the vertex layout slots,
  attachment-set compatibility, variant, primitive topology (one pipeline per enum value) - see `PipelineKey`); one `DrawItem` = one
  `vkCmdDrawIndexed`. The vertex layout is `fillVertexLayout`'s single recipe value (geometry channels in binding order,
  then the instance columns), shared with the frame-head pipeline memo. Instance streams are cached by buffer address + revision, and the entry holds that buffer (§2.5). The pipeline states NO render pass: it carries
  the attachment FORMATS through `VkPipelineRenderingCreateInfo`, so its blend-array length and the rendering instance's colour
  count are the same number derived from one value.
- **EVERY state item is a command** (`T54`, `ADR-2026-11-23` D4): viewport, scissor, line width and the depth-bias
  values always were; cull mode, polygon mode, depth test/write/compare and blend enable/factors joined them when the
  floor rose to `VK_EXT_extended_dynamic_state` / `_state2` / `_state3` (REQUIRED - a device without them is refused
  at `initialize` with `vk.init.dynamic_state_missing`). The commands live in ONE recorder helper
  (`ContentDraw::recordCallState`), so a state change compiles nothing: `VkContentTargetTest` pins that a wireframe paints fewer
  pixels than the filled frame and creates no pipeline, and `VkContentDrawTest.AStateChangeIsACommandNotAPipeline`
  pins the same for blend - with the pixel as the proof the command ran. The one EDS3 switch this helper does NOT state
  is alpha-to-coverage (`vkCmdSetAlphaToCoverageEnableEXT`): stating it is one command, but coverage is derived from the
  fragment's first colour output, which the forward program fills with the drawable opacity - the feature needs a shader
  branch and one seam fact as well, and nothing draws Mask content into a multisampled target yet
  (`graphics-material.md` F7 N6, backlog `T58`).
- **The declared vertex input is the vertex stage's own set**: the geometry contributes channels, but the pipeline declares only the locations the compiled vertex
  stage reads (read back from the module's `OpVariable`/`Location` interface, one location per matrix column, so the instance stream keeps 12-15). A geometry channel the
  stage does not read is neither declared nor fetched - it would otherwise be a validation warning ("attribute at location N not consumed by vertex shader") and a
  pipeline nobody wrote. When the module cannot be read the answer is "declares everything", so narrowing only ever happens on proof (`G10`).
- **Constraints**: `C4`, `C7`, `N3`.
- **Acceptance**: `ContentDrawTest` (including duplicate-stage refusal and the depth-only fullscreen source),
  `VariantTest`, `VertexInputTest` (including non-vertex / failed-compile metadata), `BuiltinProgramTest`, `BarrierPlanTest`.
- **Caveat**: `P6` (the ring only grows between frames).

### 3.1.6 F6 Fullscreen drawing

- **Behaviour**: the vertex stage from `fullscreenVertexProgram()` + the caller's fragment stage; the source's colour attachments bind to set 0's 0..N-1, its sampleable depth picture to N, the pass' imported textures
  to the bindings after that picture set in declaration order, the shadow map and the light block to 7 / 8;
  `planFullscreen()` **forces** `DepthPolicy::Disabled`. A declared import the picture set leaves no binding for is
  reported (`vk.content.screen_import_skipped`) and samples the stand-in. A source with more than `kFullscreenSamplerBindings`
  colour attachments is refused (`vk.content.screen_source_too_wide`) and the draw is skipped instead of recording a partial
  source; a source whose depth is declared unread (`setDepthPromotion(false)`) binds no depth picture. A source with no
  colour views but a readable depth picture is still a source: the depth occupies binding 0; only a source
  with neither a colour picture nor a depth picture is refused as `FullscreenNoSource`. A scene packet reaching the
  full-screen recorder is refused with `WrongPath` (the reverse of the content path's guard), and light counts are
  reported only when the draw is actually issued.
- **Constraints**: `C7`, `N3`.
- **Acceptance**: `ContentDrawTest`'s `AFullscreenCopyIsDrawnWhateverThePassDepthPolicySays`,
  `ADepthOnlyTargetIsAFullscreenSource` (a readable depth-only source binds at slot 0), `ShadowTest`'s
  `AFullscreenPassShadesWithTheMapItResolved`, `DeferredTest`'s `AFullscreenProgramReadsTheSourceDepthAtTheBindingAfterItsColours`,
  `AFullscreenProgramReadsItsImportedTextureAfterTheSourcePictures`,
  `ASingleSampledUnreadDepthIsNotBoundToTheFullscreenAbi`, `AFullscreenSourceWithMoreColoursThanTheAbiIsRefused`,
  `AFullscreenDrawWithoutABuiltSourceUploadsNoImports` and `AFullscreenImportTheSourceLeavesNoBindingForUploadsNothing`.
- **Caveat**: `P1`, `P2`.

### 3.1.7 F7 Textures and samplers

- **Behaviour**: `ContentImages` caches the image / view by `Texture::ref()` (`TextureId` + revision, §2.5); samplers are cached by `Sampler` value in `SamplerCache`'s hash table; a missing slot binds the 1×1 white
  stand-in and clears the material's slot; an upload (barrier + `vkCmdCopyBufferToImage`) may only be recorded **before** any rendering instance.
  Every `VkBufferImageCopy::bufferOffset` is rounded to the format's texel block size (`bytesPerPixel`: 1, 2, 3, 4, 8 or 16),
  not a universal four-byte boundary, and the staging size uses the same walk (`VUID-vkCmdCopyBufferToImage-dstImage-07975`).
  One resident row per texture id: a newer revision replaces the row it supersedes (an older copy completing later is
  parked), and `releaseTexture` drops every revision of the object; the frame borrows both stand-ins' shares. The
  resident-by-id index makes promotion/release O(1), and `Progress::pending` / `pending_bytes` are
  incremental rather than walked per `progress()` call; the sampler and pending tables are hash tables too.
  The sampler's mip state is Vulkan's COMPOSITION, not a fold: `minFilter` filters within a level, `mipmapMode` between two (the spec's
  OpenGL-mapping note pairs `VK_FILTER_LINEAR` + `MIPMAP_MODE_NEAREST` with `GL_LINEAR_MIPMAP_NEAREST`), and `minLod` / `maxLod` / `mipLodBias`
  choose the level - Vulkan always mip-selects when the view has levels, so a `VK_FILTER_*_MIPMAP_*` value would state the mip half twice,
  and `maxLod = 0` is what pins the base level (the spec defines it as always-magnification, so the MAG filter applies).
- **Constraints**: `C5`, `N1`.
- **Acceptance**: `ResidencyTest` (`ANewTextureRevisionReplacesTheResidentImage`), `ContentDrawTest`'s texture-sampling
  cases (including `ASamplerReadsTheMipLevelItsLodClampNames`, which forces level 1 with the clamp and reads the base
  level back with the control sampler), `PrepareUploadTest`.
- **Caveat**: `P5`.

### 3.1.8 F8 The constant ring

- **Behaviour**: `beginFrame(SliceCounts)` (named `material_slices` / `draw_slices` / `packet_slices` fields) resets
  the cursor to zero and sizes the ring for the frame BEFORE anything records: the frame head resolves its plans and
  frame-level materials first (`FrameHead::Material`, one entry per distinct declaration), then
  `FrameDriver::recordFrame` counts one MATERIAL slice per resolved material entry, one DRAW slice per resolved content
  DrawItem, and one PACKET slice per DrawPacket (the packet's lights and shadow; a full-screen packet needs only its
  packet slice). A material slice is written ONCE per material entry per frame and shared by every draw that names it;
  the packet slice is written ONCE per packet and shared by every command of that packet; every uniform binding is
  DYNAMIC, the offset travelling with `vkCmdBindDescriptorSets`. A heavy frame is therefore complete on its first frame
  rather than skipping draws whose slices did not fit, and `RecordingNumbers::material_packs` reports one pack per
  material entry per frame. A frame that did not state its counts (or understated them) reserves one slice of the
  requested scope per use; a rejected slice advances the cursor and records the frame's whole unmet extent, so
  `beginFrame` grows once to what the frame asked for instead of one slice per frame.
- **Constraints**: `C5`, `N4`.
- **Acceptance**: `VkUniformRingTest.ASteadyFrameCreatesNoRingAndBuildsNoSet`,
  `VkUniformRingTest.TwoDrawablesWithDifferentMaterialsShareTheRing`,
  `VkUniformRingTest.AFrameWithMoreDrawsThanTheInitialRingSizesItBeforeRecording`,
  `VkUniformRingTest.AOnePacketOfManyDrawsSharesItsPacketConstants`,
  `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice` (1000 draws of one material fit the initial ring;
  `material_packs` is 1 per frame and `content_set_reuses` is 999),
  `VkFrameScratchTest.AFrameThatOverflowsTheRingGrowsItToTheFramesWholeDemand` (rejected slices still advance the
  demand cursor so `beginFrame` grows to the whole frame's unmet need),
  `VkFrameScratchTest.APacketSliceOverflowGrowsTheRingToTheFramesWholeDemand` (the packet scope's own fallback),
  `VkFrameScratchTest.AStatedSliceCountGrowsTheRingBeforeRecording` (the material / draw / packet layouts and their
  alignment).
- **Caveat**: `P6`.

### 3.1.9 F9 Descriptor-set cache

- **Behaviour**: `DescriptorSetCache` owns the pool and the sets; content sets are cached by (the five texture views + the shadow map), full-screen sets by (the source's picture views - colour attachments and depth - plus the shadow map), and the per-draw set is one per
  ring generation; the pool is created with `FREE_DESCRIPTOR_SET`, entries are released one by one, and one unused for 600 frames is swept every 120 frames. The cache is a hash table keyed by the binding value, and
  its capacity is one `FrameScratch::create` parameter (`max_cached_sets`, default `detail::kMaxCachedSets`) that sizes the pool and triggers eviction: a miss at capacity evicts the least-recently-used set whose `last_frame` is
  older than the current frame, never a set the current command buffer already named; only a frame that used every cached set reports the pool exhausted (`VkFrameScratchTest.AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame`).
  The key carries the complete descriptor value - each slot's view, sampler AND image layout, the shadow pair, the
  fullscreen/content layout kind and the uniform ring buffer - so a different layout or ring generation cannot alias a
  cached set (`VkFrameScratchTest.ASetKeyIncludesTheImageLayout`). The content recorder adds one per-frame layer in
  front of this cache: a material entry's resolved slots and its content set depend only on that entry and the pass'
  shadow pair, so `ContentDraw` builds the five-slot key and asks this cache ONCE per material per pass's shadow pair
  and reuses the handle for every later draw of that material; `RecordingNumbers::content_set_reuses` counts those
  reused draws, while `set_builds` still counts cross-frame cache misses.
- **Constraints**: `C5`, `N1`.
- **Acceptance**: `VkUniformRingTest.*`; the mutation that turns the cache off makes both cost-model cases red at once; `VkFrameScratchTest.*` pins the capacity/eviction rule.
- **Caveat**: `N1` (only a new ring generation empties it; a miss at capacity evicts a stale entry, never one used this frame).

### 3.1.10 F10 Device memory pool

- **Behaviour**: `MemoryAllocator` creates `VkDeviceMemory` blocks per memory type, resources hold a `MemorySlice{memory, offset, size, block}` and bind by offset;
  `MemoryPurpose` decides the type (host-visible forces coherent), `MemoryTiling` carries `bufferImageGranularity`; a release merges with the adjacent free run; a wholly
  empty block is destroyed when another block of the same kind exists; a host-visible block is mapped once as a whole. Every block is at most the smaller of the type's
  heap and the device's `maxMemoryAllocationSize`, and a request above either is `BeyondAllocationLimit` - refused before the driver is asked (§2.12). The pool also
  answers a buffer's CREATION ceiling (`maxBufferSize`) and the zero-size rule through `acceptsBufferSize`, which the one buffer factory asks before
  `vkCreateBuffer` (§2.12, `HostBuffer.hpp`). Each block keeps live ranges and free runs in offset-keyed ordered maps:
  a placement walks only free runs in offset order (first fit, preserving deterministic offsets), release finds its
  live row and merges free neighbours in O(log R), free totals are cached per block, and block lookup by slice id is
  `blocks_by_id` rather than a walk of the block list; `MemoryStats::range_probes` counts placement's free-run visits.
- **The pool's byte account is the host's memory figure**: five numbers from `MemoryStats` (`used_bytes` / `reserved_bytes` / `peak_used_bytes` / `free_bytes` /
  `largest_free_run`) travel in `FrameReport::memory` (`DeviceMemory`) whenever the device is up, gated by `Features::Feature::MemoryUsage`; they are the pool's own
  bookkeeping - **not** the whole VRAM as the driver sees it, and **not** the frame's traffic (`FrameUploads`) - while the block / slice counters stay the snapshot's
  witness in `Device::memoryStats()`. A device that is down leaves the part disengaged rather than answering zeros.
- **Constraints**: `C6`, `N4`.
- **Acceptance**: `VkMemoryPoolTest.*` (6 targets = 12 slices ≤ 2 blocks; a steady-state frame allocates nothing; a readback gives its bytes back; shutdown reaches zero;
  `ThePoolsByteFiguresReachTheHostsFrameReport` - the five figures cross into `FrameReport::memory` and agree with `memoryStats()` on every one),
  `VkMemoryAllocatorTest.*` (adjacent merging; linear / optimal do not share a page; a resource above its heap or above the device's `maxMemoryAllocationSize` is
  refused without a driver call; a request AT the ceiling and one against an unstated ceiling still reach the driver; a block rounded to 64 KiB stays inside the
  ceiling; a buffer above the device's `maxBufferSize` or of zero bytes is refused before `vkCreateBuffer` and one AT the buffer ceiling is created; the buffer
  refusal reaches the sink with its requested/limit numbers; every refusal has its own clause and `Ok` has none;
  exact-fit / leading splits and whole-block release / reuse through the id index: `VkMemoryAllocatorTest.ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly`,
  `VkMemoryAllocatorTest.BlocksAreFoundByIdAfterGrowthAndRelease`,
  `VkMemoryAllocatorTest.PlacingManySlicesWalksFreeRunsNotLiveSlices` (512 sequential slices stay in one block with
  deterministic offsets and bounded free-run probes)), `VkMemoryFailureTest.AReadbackAboveTheBufferCeilingIsUnsupportedNotFailed`
  (the readback's mapping of the buffer ceiling is `Unsupported`, not `Failed`). A failure sink that must not be called
  under a caller's lock is deferred through `MemoryFailureBatch` / `deliverFailure`. Each live range carries a
  monotonic generation token written into `MemorySlice::token`, so releasing a stale copy after the pool reused its
  offset/size frees nothing (`VkMemoryAllocatorTest.AStaleCopyOfAReleasedSliceCannotFreeTheNextAllocation`).
- **Caveat**: `P7` (whether it can be mapped depends on the memory type; the pool opens before the first consumer of memory).

### 3.1.11 F11 Readback

- **Behaviour**: `ReadbackStaging` is one per call and **carries its own command pool and fence** (`C7`: readback borrows no session's frame machinery); a colour
  readback serves the attachment's own 8-bit format (one byte per channel), and a depth readback turns D16 / D32 / D32F into normalised floats; the answer is ONE VALUE -
  `ColorReadback` / `DepthReadback` (`ReadbackResult<T>`): the `ReadbackStatus` (`Ok` / `NotReady` / `Unsupported` / `Invalid` / `Failed`) together with
  the picture it classifies, `values` empty on every refusal (`BC-41`). Readback takes the body gate EXCLUSIVE (the device's "between frames")
  and **counts one** `deviceWaits()`; a refusal answerable before waiting (unknown / unbuilt target, out-of-range attachment, unsupported format,
  borrowed depth, no host-visible coherent memory type) does not stop the device; a read called back from inside a frame body answers `Failed` (`FrameBodyDepth`, never waiting for itself).
  Both verbs share ONE copy sequence (`Device::copyImageToHost`), so the barriers, the copy and the layout restore cannot drift between colour and depth (`BC-42`).
  Reopening a `ReadbackStaging` releases the previous copy's command pool, buffer and pool slice before opening the next (`T132`).
- **Which formats can be read is a classification, not a surprise**: pure depth formats (D16 / D32 / D32F, MSAA resolving its
  resolve image) are read, and D24 answers `Unsupported` through the SDK's `depthBytesPerTexel` (`Readback.hpp`) - "this device never will", the answer a
  host gates its feature on. A BORROWED depth answers `Invalid`, because the request names an image this target does not have - the caller reads
  the SOURCE target. The refusal follows the BUILT record (`TargetTable::Peek::borrowed_depth` / `TargetObjects::borrowsDepth`), not the host's live
  `RenderTarget::depthSource()` declaration, and a record without a picture answers `Unsupported`. The depth format always comes from the record
  (`TargetShape::depth_format`), never the host's current `RenderTarget::depthFormat()`.
- **Constraints**: `C1`, `R3`, `R28`.
- **Phase one reads values, not records** (A3-01): a refusal answerable before waiting takes a snapshot through `TargetTable::peek` under the map lock (`built` / `fresh` /
  the engine shape); the record itself is rebuilt in place by `ensure` and handed to the park by `release` to be destroyed outside the table, so reading its fields again
  through `lookup` has no synchronisation to point at (TSan once reported a real race here). The answer may be **one pass old**: `TargetObjects::fresh` is written by
  the frame body on the recording path (`C3` / `C5` forbid taking the lock), so it is an atomic bit; phase one uses it as a hint and phase two re-checks inside the gate.
- **Acceptance**: `VkMemoryPoolTest.AReadbackGivesItsStagingBytesBack`, `OffscreenClearTest`, `ContentTargetTest`, and `VkMultiSessionTest`'s three cases (interleaved
  readbacks each get their own last frame / a wait that counts / a refusal from inside a frame body).
- **Caveat**: `P9`, `P7` (readback is not in the frame budget).

### 3.1.12 F12 Pipeline cache

- **Behaviour**: one `VkPipelineCache` per session is passed to both `vkCreateGraphicsPipelines` sites; `shutdown()` writes the blob from `vkGetPipelineCacheData` into
  a device-keyed file (strictly validated, written atomically under a per-write temporary name); the next `initialize()` loads it through `pInitialData`;
  when the driver refuses it, the plugin **retries once without the data**. An `exists`/stat error is `Unreadable`, not a silent `Missing`.
- **Constraints**: `C9`, `N5`.
- **Acceptance**: `VkPipelineCacheFileTest.*` (8 cases, no device needed), `VkPipelineCacheSessionTest.*` (4 cases).
  The concurrent-writer, failed-replacement and unreadable-directory cases pin the unique temporary path, that an
  existing path survives a failed replacement (the previous valid cache is never deleted first), and the `Unreadable`
  classification.
- **Caveat**: `P9`, `P10`, `P11`.

### 3.1.13 F13 Device clock

- **Behaviour**: a pair of `VK_QUERY_TYPE_TIMESTAMP`s wraps a frame's command buffer, is read back after the fence and written into `FrameReport::timing`
  (`FrameTiming::gpu_micros`); **every pass has one boundary, written at `ALL_COMMANDS` after it** (so a pass' span is the time until ITS work finished,
  uploads and transitions included, and segment *i* is boundary *i* minus boundary *i-1*), read back into `FrameTiming::passes` (in execution order, named from
  `RenderPass::name`, so the host can hold it against the plan it read); it is sampled every 30 frames (measured, this pair costs ~0.8 ms per frame on lavapipe),
  and an unsampled frame is **absent** rather than repeating the previous value. The query pool holds `2 + passes` queries: the frame's start (the one boundary
  that takes no wait), its end, and one per pass.
- **Constraints**: `C7`, `C13`, `C14`.
- **Acceptance**: `VkDeviceClockTest.AFrameReportsItsDeviceTime`,
  `VkPassTimingTest.TheReportAttributesTheFrameToThePassesThatSpentIt` (two passes, two entries, the names match, and the sum of the segments does not exceed the
  whole frame), `VkPassTimingTest.AHeavyPassReportsMoreTimeThanACheapOne` (a 512x512 clear reports more time than a 4x4 one - the property a boundary that
  does not wait cannot state) and `VkPassTimingTest.ABorrowedDriverReportsItsOwnFrameTiming` (a borrowed driver gets its
  own query pool in `createScratch`, so it answers the advertised `GpuTimings` feature too).
- **Caveat**: `P12`.

### 3.1.14 F14 Reports and diagnostics

- **Behaviour**: `frameReport()` gathers one frame's counters, progress, uploads and timings, plus the pool's byte account (a now-fact, not a frame fact);
  `prepareFrame` answers a `PrepareReport`; driver messages and backend
  refusals take the same diagnostic route; every condition has one `ReportOnce`.
- **Frozen code spellings** (`BC-40`): the five `vk.content.screen_*` codes keep the word `screen` although the
  internal vocabulary says `Fullscreen` since `T57`. A code is what a HOST matches, so it keeps the spelling it
  shipped with; only the enumerator (`ContentRefusalCause::Fullscreen*`) is internal and renamable.
- **Two window codes, two facts** (`BC-40`): `vk.window.presenter_missing` means exactly "the pass named no presenter
  this device handed out"; an unready presenter has `vk.window.not_ready` (F3), so a host that matches a code is not
  sent to the wrong repair.
- **Constraints**: `R3`, `R4`.
- **Acceptance**: `BackendTest`, `ContentDrawTest`'s diagnostic-count assertions.
- **Caveat**: `P8` (a report field must not live in an object that gets destroyed).

### 3.1.15 F15 The exposure boundary

- **Behaviour**: `vkHandles()` in `support/Handles.hpp` hands out `Handles` (instance / physical / device / queue / family / validation); `Device::handles()` answers
  the same value inside the plugin; the frame path (`src/internal/`) does not include `support/`.
- **Constraints**: `C4`.
- **Acceptance**: `test_vk`'s `vk_exposure` (inside ctest).
- **Caveat**: none — the gate itself is the guard against drift.

### 3.1.16 F16 Batch content ABI and indirect runs

- **Behaviour**: `planBatchPacket` resolves each recipe once (program variant under `VN_BATCH_DRAW`, batch pipeline layout,
  material entry, resolved state), batches geometry admission by unique identity, and records only valid records/runs. The
  batch vertex stage reads `VineDrawRecords[gl_InstanceIndex]` (set 1 binding 0 std430, 128 B `VineDrawBlock` stride,
  bound as a dynamic-offset storage buffer) and the `VineBatchView` push; the fragment stages receive flat opacity at
  location 4 from the vertex stage. `FrameDriver` packs the per-record blocks and indirect commands into
  `FrameScratch::FrameBatchData`, pads the record region to whole dynamic chunks, and either writes the host-writable
  device buffer in place or copies a staging range to device memory with the `bufferBatchRead` barrier before the first
  pass. A run binds pipeline, content+batch descriptor sets with four dynamic offsets (including its chunk offset), push
  view, vertex/index buffers once and issues one indirect call;
  the descriptor bind is elided when the shadow already holds the same layout/sets/offsets (`RecordingNumbers::descriptor_binds`);
  a one-record recipe takes the legacy fallback, so it stages no record and issues no indirect draw.
  `RecordingNumbers` carries the witnesses.
- **Constraints**: `C4`, `C5`, `C11`; capability is `batchedDrawsSupported` from device facts; legacy fallback preserves
  order and `ContentDraw` re-pushes the batch view after a legacy fallback command. A one-record recipe uses the legacy
  fallback, and the batch admission pass skips it so its geometry is admitted once by the fallback command. A batch
  compile failure retries the legacy compile and falls back when it succeeds; a pre-grouped opaque list depending on
  default `TestAndWrite` depth is refused (`vk.content.batch_depth_policy`) under any other pass depth policy.
  `VineDrawRecords` and `VineBatchView` are checked by `scripts/check_vk_bindings.py` and the static assertions in
  `ShaderAbi.hpp` / `ContentAbi.hpp`.
- **Acceptance**: `VkBatchDrawTest.OneIndirectRunDrawsEveryRecordAndMatchesLegacyPixels`,
  `VkBatchDrawTest.MixedRecipesSplitIntoBatchesAndIndirectRuns`,
  `VkBatchDrawTest.FallbackAndBatchRecipesKeepTheirDerivedOrder`,
  `VkBatchDrawTest.HostProgramsWithoutTheBatchDeclarationsKeepTheLegacyFallbackPath`,
  `VkBatchDrawTest.BatchStagingBufferIsReusedAcrossFrames`,
  `VkBatchDrawTest.BatchBufferIsWrittenInPlaceWhenDeviceMemoryIsHostWritable`,
  `VkBatchDrawTest.ReflectionSeesTheBatchDrawRecordsBinding`,
  `VkBatchDrawTest.ABatchCompileFailureFallsBackToTheLegacyProgram`,
  `VkBatchDrawTest.PreGroupedOpaqueBatchesAreRefusedUnderAnotherDepthPolicy`,
  `VkBatchDrawTest.SingleRecordBatchUsesLegacyRecording`,
  `VkBatchDrawTest.DistinctStreamRunsReuseTheBoundDescriptorState`,
  `VkBatchDeviceFactsTest.BatchRecordChunksFitStorageRangeAndAlignment`.
- **Caveat**: batch data is frame scratch sized by demand; a future asynchronous frame path needs the staging range in its
  per-frame ring. Records are split into dynamic-offset chunks of `batchRecordBufferLayout` bytes instead of failing at
  `maxStorageBufferRange`; only staging allocation or a layout that cannot be represented (for example a chunk offset past
  the 32-bit dynamic-offset limit) reports `vk.frame.batch_failed`. The planner splits a run at `maxDrawIndirectCount`
  so one record run never crosses the device's indirect-count limit.

## 4. Public Interface

### 4.1 `Device` (the plugin's internal face)

| Interface | Contract | Notes |
|---|---|---|
| `initialize()` / `shutdown()` / `initialized()` | idempotent; `initialized()` is false after a loss | §2.2 |
| `executeFrame(frame, present_to)` | one submission + one wait; `Presented` / `Skipped` / `Lost` | §2.3 |
| `prepareFrame(frame, present_to)` | records content and transfers only, draws nothing and presents nothing; may submit one transfer-only batch | ADR-2026-11-14-prepare-may-submit-transfers |
| `readColorImage` / `readDepthImage` | readable as soon as it is drawn (guaranteed by `C1`) | F11 |
| `setRenderTarget` / `releaseRenderTarget` | targets are held by the device; a release gives the slices back | F4 / F10 |
| `releaseContent(...)` | leaves a hole by identity and fills it next frame | §2.5 |
| `createSurfaceTarget(handle)` | one `SurfaceTargetResult` (status + borrowed target); one live target per window | F3 |
| `capabilities()` | reports only what is actually enabled | §2.8 |
| `handles()` | the escape hatch's value (inside the plugin) | F15 |
| `contentPipelines()` / `contentCacheCounters()` | the cost model's witnesses (pipeline count, ring / set) | §2.4 |
| `recordingNumbers()` / `debugMarkers()` | the recording path's witnesses (dependencies, barriers, state commands, labels) and whether this session can label at all | §2.19 |
| `memoryStats()` / `pipelineCacheReport()` | the pool's and the cache's witnesses; the pool's five byte figures also reach the host in `FrameReport::memory` | F10 / F12 |
| `setMemoryBlockCreator(...)` / `refuseNextSubmit()` / `refuseNextCompletionFence()` / `refuseNextInitializeAfterInstance()` | the four TEST DOORS: make an allocation, the next queue submission, the next frame/warm-up completion-fence acquisition, or the next initialize() (after the instance and its surfaces exist) answer a failure the failure contracts are about (§6.16 / §6.19 / §6.14 / §2.21) | §2.12 / §2.21 / §6.14 |

The full signatures and per-parameter contracts are in `include/vine/backend_vk/internal/Device.hpp`.

### 4.2 `BackendFactory` / `Plugin`

| Interface | Contract | Notes |
|---|---|---|
| `BackendFactory::create(desc)` | builds the device (lazily); an empty `desc.cache_directory` takes the default directory | §2.9 |
| `BackendFactory::setDefaultCacheDirectory` | set by `Plugin::load` from `PluginLoadContext::ensureDataDirectory` | §2.9 |
| `Plugin::load` / `unload` | `load` registers the factory in `RenderBackendRegistry` (the registry keeps it for the process lifetime, checking the render-backend ABI revision first) and takes the plugin's data directory from `PluginLoadContext::ensureDataDirectory()` as the default cache directory; `unload` tears nothing down | `shell/Plugin.cpp` |

### 4.3 The internal units

| Unit | Responsibility | Key contract |
|---|---|---|
| `Device` | the `RenderBackend` facade: lifecycle (`initialize()` / `shutdown()` keep only the two SDK rules and the single failure exit), host verbs, surface targets, content release, readbacks and diagnostic/test accessors; forwards frame verbs to its own driver | §2.2 / 4.1 above |
| `DeviceCore` (`DeviceLifecycle.cpp`) | the device-level state shared by every driver and host verb: Vulkan handles, memory pool, content caches, target table, `DeviceWindows` window half, submission timeline + park queue, locks, report episodes, the driver pool; owns `open()` / `close()` (the session bring-up and shut-down order, in `DeviceLifecycle.cpp`), `runStaging()`, `reportDriverMessage()`, the timeline/queue/retirement verbs and the one memory/loss classification points; drivers are declared after every borrowed resource so reverse destruction releases them first | §2.2 / §2.11 / §2.12 |
| `FrameDriver` | one frame driver, a first-class unit borrowing `DeviceCore`: command pool / fence, `FrameClock`, `FrameScratch`, `ContentDraw`, `ContentPlanner`, durable `FrameBooks`, one `FrameWorkspace` holding `FrameHead` / `FrameRecording` / `TargetTable::Claims` / `FrameAdmissions` / `BarrierTally` / book staging, per-driver gate and one `ReportEpisodes<FrameCause>` set; owns its destructor teardown (`destroy()`), its frame read-set resolution (`resolveShadowSource`), content-total deltas and residency-report composition; one private `FrameRun` opens/releases the workspace obligations AND settles the upload batch exactly once for both `executeFrame` and `prepareFrame`; implements `executeFrame` / `prepareFrame` / `frameReport` | F2 / §2.11 / §2.20 / §2.21 |
| `FrameGate` | the frame gate: frame bodies share it, host verbs own it, a re-entrant caller gets an empty lease | `graphics-threading.md` C21 / §2.11 |
| `SubmissionTimeline` / `FrameTimeline` | the submission/completion watermark and the frame tokens: the driver id namespace and the device's completion evidence | §2.11 / §2.15 |
| `RetirementQueue` | the park queue for deferred destruction, dated against the submission watermark; `advance` reuses its due-list storage across frames | §2.15 |
| `TargetPlan` | the target rebuild/resize/repair decision (`planTarget` / `TargetDesc` / `TargetInstance`); depth readability is `TargetDesc::sampled_depth`, borrowing is `TargetTable` / `TargetObjects` | F4 / §2.6 |
| `DiagnosticDraft` | the refusal accumulator (one shape, first reason wins) behind `ContentRefusal` | §2.14 |
| `DrawState` | the pipeline-key identity vocabulary (`PipelineKey`, `DynamicState`, the compatibility types) and its audit table | §2.7 / `Topology.hpp` |
| `DeviceWindows` | the window half, borrowing `DeviceCore`: the `WindowSystem`, the Probe own window, the `WindowTarget` list, the presentation state (the one source of `capabilities().presentation`) and the window report episodes; `prepare` / `createSurfaces` / `attachSurfaces` / `createTarget` / `presenter` / `pump` / `close` | §2.11 / §2.28 |
| `FrameHead` | one frame's resolved values: pass / packet / plan slots and the frame-level `Material` entries (declaration, resolved slots, `texture_flags`) with the stand-in / sampler facts, all reused across frames; a plan references its material by `material_entry` | §2.16 / §2.20 |
| `FrameWorkspace` / `FrameRecording` | the driver's reusable per-frame values in one value opened by `FrameRun` (`FrameHead`, recording state, claims, admissions, barrier tally and transaction book staging); `FrameRecording` holds the frame's mutable state, cleared per frame with its capacity kept | §2.7 / §2.20 / §2.21 |
| `ContentCaches` | the device coordinator: one `ContentLock` (with its acquisition / wait counters), the three units `ContentPrograms` / `ContentGeometry` / `ContentImages`, the line-width limit and the uniform alignment; forwards release, `endFrame` (batch outcome then the three sweeps) and the numbers | §2.16 |
| `ContentLock` / `ContentPark.hpp` (`ContentParkFn`, `ContentRetirement`) | the caches' one non-recursive lock with its `Lock` proof guard and atomic counters; the park seam every cache hands released objects through, and its one cache-side holder spelling "park now or destroy at once" | §2.15 / §2.16 |
| `ContentPrograms` / `ProgramStore` / `PipelineStore` | `ContentPrograms` coordinates the two stores under one lock proof and retirement seam, holds the full-screen vertex stage and orders pipeline withdrawal before program modules; `ProgramStore` owns compilation/modules/compile refusals; `PipelineStore` owns layouts, cache, shared pipeline handles, creation feedback and pipeline refusals, delegating raw pipeline creation to `PipelineBuilder` | §2.16 / §2.22 |
| `PipelineBuilder` | one dynamic-rendering graphics-pipeline build from a complete `GraphicsPipelineBuild` (key, compiled stages, vertex input spans, layout); declares the core 1.3 + `VK_EXT_extended_dynamic_state3` dynamic-state list once, chains creation feedback, and returns the pipeline plus the cache-hit bit without touching the program/pipeline cache books | §2.22 |
| `ContentGeometry` | geometry entries (shared upload bindings, plus the remembered refusal sentence when a fill failed) and the `ResidencyClaims` table; binds the geometry entries' bindings to `StreamCache` uploads and re-points them copy-on-write when the stream cache reports a withdrawal; `ensureGeometry` / `releaseGeometry` / `releaseStreams` / `sweepUnheldGeometries` / `residency`, delegating stream verbs to `StreamCache` | §2.16 / §2.17 / §2.25 |
| `StreamCache` | the `(Buffer, revision)` uploaded-stream table (pending copies keyed by `StreamKey`, staging-buffer batches, park seam and retirement, incremental live totals), stream upload and publication, `releaseBuffer(s)` / `sweepUnheld` / `progress`, and the `WithdrawObserver` that reports doomed entries to the binding owner before erasure | §2.16 / §2.25 |
| `ContentBatch.hpp` (`ContentBatchId`) | the identity of one frame driver's upload batch, shared by `ContentImages` and `StreamCache` (through `ContentGeometry`): minted by `ContentUploadBatches::open()` through `ContentCaches::openUploadBatch()`, settled ONCE by `ContentCaches::endFrame` (through `FrameRun` for every frame and warm-up exit) and closed by its `ContentBatchHandle` / units' `closeBatch`; neither unit mints ids or includes the other | §2.16 / §2.21 |
| `ContentUploadBatch.hpp` (`detail::UploadBatch<Key, Entry, Hash>`) | one driver's recorded-but-unproven uploads: the pending map and staging-buffer ledger shared by `ContentImages` and `StreamCache`, with the one staging destroy/park helper pair | §2.21 / §2.23 |
| `DeviceReports.hpp` | the report values the device hands out (`ContentCacheCounters`, `RetirementNumbers`, `RecordingNumbers`, `PipelineCacheReport`), one definition shared by the owning unit (`DeviceCore` / `FrameDriver`) and the `Device` facade | §2.4 / §2.11 |
| `ContentPlanner` | the frame-head resolver: `planCommand` / `planFullscreen` / `resolveFrameTextures` / `resolveTextures` / `resolveImports` over one `ContentPlanner::ResolveContext` (lock proof, command buffer, batch, `FrameAdmissions`, tally), borrowing the three units; writes `FrameHead::DrawPlan` values and the frame head's `FrameHead::Material` entries (one per distinct material declaration, memoized per head with the program, pipeline and refused-geometry recipes in `EpochTable`s / `FrameAdmissions` retired or cleared by `FrameHead::frameSerial`); the pipeline memo key carries compatibility by value and `resolveImports` takes the source's free-binding capacity so only imports with a binding upload; resolves the frame-level texture facts once per head (`FrameHead::texture_facts_resolved`) and skips them for a full-screen packet whose recipe or source cannot record; `admitBatchGeometries` performs the per-packet batch admission scan and `programResolutions()` / `pipelineResolutions()` are the recipe-memo witnesses | §2.16 / §2.20 |
| `ContentDraw` | content / fullscreen recording commands over `FrameHead` plans, the ring material / draw / packet slice writes and set-cache lookups (per-frame material state indexed by `material_entry` shares one slice and one content-set lookup per shadow pair); `ensureMaterialSlice` / `ensureContentSet` serve both content loops, `bindVertexStreams` / `bindIndexStream` / `bindDescriptorSets` own the shadowed command-buffer bindings; `FullscreenSource::fromTarget` derives a target's picture set once and `samplerBindingCount()` states its occupied full-screen bindings once for both the head's import capacity and recording; `setupCall` is the shared per-call prologue of both record verbs | F5 / F6 / F8 / F9 / F12; the state, buffer-binding and descriptor-binding shadows (`stateCommands()` / `bufferBinds()` / `descriptorBinds()`), `materialPacks()` and `contentSetReuses()` are its witnesses; `DrawScope` is what one pass records with (§2.20) |
| `FrameAdmissions` | one frame's residency admissions: reusable `EpochTable` indexes for the resolved-geometry memo (entry or refusal sentence) and borrow set (`numbers()` exposes their probes), `Build` claims, `Copy` temporaries; `begin` / `clear` retire the indexed rows by epoch and reuse their storage across frames | §2.16 / §2.17 / §2.21 |
| `EpochTable.hpp` (`detail::EpochTable<Key, Value, Hash>`, `detail::PointerHash`, `detail::ContentRefHash`) | the reusable frame-scoped open-addressing index shared by `FrameAdmissions`' geometry memo / borrow set and `ContentPlanner`'s material, program and pipeline memos, with the shared pointer and content-identity hash functors; SplitMix64 key mixing, 70% growth checked after lookup, O(1) epoch retirement and probe totals; one owner, no lock | F8 / §2.16 / §2.21 |
| `DescriptorSetCache` | one driver's descriptor-set cache: the `FREE_DESCRIPTOR_SET` pool sized from `max_cached_sets`, content / full-screen sets keyed by views + samplers + image layouts + shadow pair + layout kind + ring buffer, the ring-generation per-draw set, sweep/eviction policy and `set_builds` / `sets_live` witnesses; `FrameScratch` owns one and passes the current ring buffer only for set builds | F9 / §2.16 |
| `ContentImages` | texture revisions (one resident row per `TextureId` via `resident_by_id`), the 2D/cube stand-ins (per-batch pending copies published on the first `batchCompleted`), the per-driver upload batch (pending copies keyed by `ContentRef`; incremental pending totals; consumes the coordinator's `ContentBatchId`; books persist across the driver's frames and `closeBatch()` drops them) and its two outcomes (`batchCompleted` / `batchAbandoned`); format-feature gate (`textureFormatFeatures` / `supportsTextureFormat`); table verbs take the `ContentLock` proof | F7 / §2.21 |
| `SamplerCache` | the device sampler cache borrowed by `ContentImages`: one `VkSampler` per distinct `Sampler` value in a hash table, the default stand-in sampler, the anisotropy / LOD-bias / count / mirror-clamp limits, the refusal-by-name validation and the `sampler_lookups` witness | F7 / §2.27 |
| `PassTarget` | WHERE one pass draws: an off-screen set or the window's acquired image, as one value with the facts and the verbs a pass needs, plus the record identity and multisampled flag the frame's write ledger uses | §2.7 / §2.20 |
| `TargetTable` / `TargetPolicy` | host target → object (map + shape + build / rebuild / repair) + claims + release/park + wait-free `peek`; `ensure` extracts a reusable `TargetRequest`, validates it purely through `evaluateTargetRequest` against `DeviceFacts`/lender facts into a plan or `TargetRefusal` (lazy sentence), applies it and owns the cause-indexed episodes | F4 / §2.18 / §2.27 |
| `TargetObjects` / `ColorAttachments` / `DepthAttachment` | an offscreen target's attachment set: one single-size-invariant colour value with zero-copy span columns and view tokens, one owned/borrowed depth value carrying the lender weak edge and picture token | F4 |
| `DynamicRendering` | one dynamic-rendering instance: the attachment transitions (through `BarrierBatch::order`), `vkCmdBeginRendering` / `vkCmdEndRendering`, the resolve fields, `resolveAttachmentOps` (the per-attachment load/store rule, one place; each attachment is downgraded to `DontCare` only when its own resolve view exists) and `loadOpOf` / `storeOpOf` (the neutral attachment op's Vulkan spelling) | F4 / §2.7 |
| `WindowSurface` | the pure surface-capability policy: `surfaceSwapchain` resolves `VkSurfaceCapabilitiesKHR` + the format list into `SurfaceSwapchain` (format pair, clamped extent, image count, composite mode, current transform), with `SurfaceRefusal` and `surfaceRefusalSentence` as the named refusal vocabulary; no Vulkan objects | F3 / §2.28 |
| `WindowTarget` / `WindowSystem` | the swap chain and the surface (per-image layout record, `beginPass` / `endPass`), and surface creation for a tagged handle (`NativeApi` picks xcb / xlib / win32) using `WindowSurface`'s resolved request | F3 / §2.28 |
| `ReportEpisodes.hpp` | one `ReportOnce` per value of a cause enum (`Count` sentinel), storage and `rearmAll()` derived from the enum; used by `DeviceCore`'s memory refusals, `TargetTable`'s `TargetRefusalCause`, `FrameDriver`'s `FrameCause` and `DeviceWindows::Reports`' two sets | §2.31 |
| `MemoryAllocator` | the device memory pool (blocks / slices / mapping; per-block ordered live/free maps, free-run-only first fit, O(log R) release with coalescing, cached free totals and a block-id index) and the two single-resource size ceilings it answers (`maxMemoryAllocationSize` at placement, `maxBufferSize` at creation) | F10 / §2.12 |
| `PipelineCacheFile` | the cache file format, validation, the atomic platform replacement that leaves an existing path alone on a failed write | F12 |
| `ReadbackStaging` | one readback's staging sequence (the copy states the caller's `transferReadState().layout`; the unit names no render-seam type) | F11 |
| `BarrierPlan.hpp` | the synchronisation vocabulary: the image rows (`stateOf` / `transferWriteState` / `transferReadState`) and the buffer rows (`BufferState` / `bufferVertexInputRead`), `barrierBetween` / `bufferBarrierBetween`, `transitionImage`, `recordBarriers` and `BarrierBatch` (`move` = transition + record, `order` = dependency only) - a pass' moves as ONE dependency, and the only file that spells a `VK_IMAGE_LAYOUT_*`; `BarrierTally` counts what the barrier recording spent | §2.7 / §2.19 |
| `StateMapping` | the SDK's render-state vocabulary (`compareOp` / `blendFactor` / `cullMode` / `frontFace` / `polygonMode` / `viewportDepth` / `topology` / `sampleCount`) becomes Vulkan's fixed-function spelling; a pure table, like `BarrierPlan.hpp` | `VkStateMappingTest` |
| `ShaderCompiler.hpp` | `compileStage` + `SpirvModule` (glslang); the variant's define names (the variant VALUE itself is the SDK's `ProgramVariant`) | F5 |
| `Handles` (`internal/` + `support/`) | the escape hatch | F15 |
| `ContentAbi.hpp` | the content block layout this backend packs (offsets are the SDK's ABI) AND the binding table every set layout / descriptor write / offset order reads; the GLSL side is checked against it (ctest `vk_bindings`) | F5 / F6 / §2.26, `graphics-material.md` |
| `HostBuffer.hpp` | the ONE buffer factory and destroyer: the two creation ceilings, the zero-size rule, the binding; a second `VkBufferCreateInfo` in code reddens ctest `vk_buffer_creation` | F10 / §2.12 |
| `ImageResource.hpp` | the ONE image / image-view factory and destroyer: shared birth rules, device-local slice binding, failure cleanup and the `ImageSpec` / `ImageViewSpec` values; a second `VkImageCreateInfo` / `VkImageViewCreateInfo` in code reddens ctest `vk_image_creation` | F3 / F4 / F7 / §2.32 |
| `SampleCounts.hpp` | which sample counts this device builds, and the refusal when one is asked for | F4, `ADR-2026-11-14` |
| `backend_vk_global.hpp` | the export macro and the namespace the plugin is built under | F15 |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1 One frame in flight**: the queue is idle when `executeFrame` returns; readback, release and ring growth all rest on that (§2.3).
- **C2 A submission is a wait**: every submission has its paired fence wait; `prepareFrame`'s transfer batch is the only exception, and it waits for itself.
- **C3 The plan does not change during recording**: `applyPlan` refuses while a frame is recording (the SDK's `PlanResult::Busy`); this backend caches no "this will change next frame" state.
- **C4 Boundary**: `Vk*` never appears in `shell/`; `internal/` is not depended on back by `support/`; the frame path does not use `vkHandles()`.
- **C5 Growth happens between frames**: the ring, pool blocks and pipeline-cache object are replaced or grown only while no command buffer references them.
- **C6 Binding offsets**: every `vkBind*Memory` offset satisfies the resource's alignment, and slices of different `MemoryTiling`s do not share one
  `bufferImageGranularity` page.
- **C7 Capability = actual**: every bit of `capabilities()` comes from a feature / limit actually enabled, not from "the device may support it".
- **C8 Two trees**: Debug and Release both build and both run `test_vk`; Release's device cases are the same set as Debug's.
- **C9 The cache trusts the same device only**: the cache file's key must match the current device; a mismatch is refused, never "used as far as possible".
- **C10 The low-level units do not depend on the seam**: `MemoryAllocator`, `PipelineCacheFile`, `WindowSystem`, `ReadbackStaging`, `HostBuffer`, `ImageResource`, `Handles` and
  `BarrierPlan` must not `#include <vine/graphics/...>`; `check_vk_exposure.py`'s E2 checks it (a new unit is added to the list explicitly, which is exactly the
  step that decides which half it belongs to).
- **C11 Allocation failure is classified in one place**: `MemoryAllocator` reports facts only (`MemoryRefusal` + `VkResult` + numbers), `DeviceCore::noteMemoryRefusal` is the
  only classification point, and no call site may classify a failure as "out of video memory" on its own (§2.12).
- **C12 Every report carries a stable code**: a newly written `reportDiagnostic` must carry a `code` (`check_diagnostic_formats.py` sets a ceiling with the baseline and
  goes red above it); once published, a `code` is never reworded or reused (`scripts/diagnostic_codes.txt`).
- **C13 Attribution is segmented, not the whole frame repeated**: a pass' time is the segment between its boundary and the previous one (including the uploads and
  transitions it asks for), so the segments sum to ≤ the whole frame; attributing the whole frame to every pass is wrong (`VkPassTimingTest` pins it).
- **C14 A boundary is a wait**: a timestamp answers "when did everything before it finish", so the frame's START takes no wait (`kFrameClockStartStage`, nothing  before it belongs to the frame) and every other boundary - each pass' end and the frame's end - waits for `ALL_COMMANDS` (`kPassClockBoundaryStage`). A boundary
  that does not wait measures when the command processor ARRIVED, not what the pass spent (see `P18`).
- **C15 A graphics pipeline states no stage without a module**: no `VkShaderModule` handed to
  `vkCreateGraphicsPipelines` is `VK_NULL_HANDLE` - `buildPipeline` refuses the pair and names the stage that is absent,
  and the refusal is reported as a program fault, never as a state the driver refused (§2.22).
- **C16 An upload is prepared before it is recorded**: a command that names an object is recorded only after every
  object it names exists. The prepare half may fail and answers what it built (no command names it, so it dies at
  once); the record half answers nothing at all. Nothing a recorded command names is destroyed before its submission -
  such an object is released through the batch's books or the park queue (§2.23).
- **C17 A frame's answer describes that frame**: a frame that owed the surface a picture and did not present answers
  `Lost` (`FrameRecording::unrunOutcome`), never `Skipped` - the give-back returns the image, not the promise; and a
  frame that did not measure its device time answers it ABSENT, never the previous frame's number (§2.24, `N7`).

### 5.2 Requirements (R#)

- **R1** The validation layer is silent: neither `test_vk` nor a real host produces a VUID - measured 2026-11-27 with
  `VK_LAYER_KHRONOS_validation` 1.4.341: `test_vk` 237/237 and **0** driver messages (warning or error) across the suite.
- **R2** The rendered region is read back and compared exactly: a frame's pixels are the ones the recorded commands promise (`Probe` cases), not "something was drawn".
- **R3** One report per episode: every "cannot" has one `ReportOnce`, and when the condition ends `rearm` happens where it ended.
- **R4** The witnesses are readable numbers: every conclusion about the cost model and the caches has a number on `Device`, and a test reads it instead of counting
  driver calls.
- **R5** Every gate green: `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs`, `check_doc_symbols`, `check_include_hygiene`, `check_api_style`,
  `check_public_docs`, `check_header_symbols`, `check_comment_blocks`, `check_export_annotations`, `check_vk_exposure`, `check_vk_layout_literals`, `check_vk_bindings`, `check_diagnostic_formats`, `check_vk_image_creation`.
- **R6** Mutations are load-bearing: every guard has a record that "remove it and the matching case goes red".

### 5.3 Invariants (N#)

- **N1** A descriptor set is emptied only when the ring changes generation or a miss at capacity evicts a set not used in the current frame; a steady frame builds and destroys nothing.
- **N2** A resize with an unchanged shape recompiles no pipeline (a pipeline is keyed by the shape alone and states no extent).
- **N3** A frame's command buffer is reset / released only after its `fence` has signalled; nothing is destroyed while it is still referenced.
- **N4** Pool slices: the ranges inside one block are ordered and alternate live / free; a release merges with its two neighbours only.
- **N5** A cache file is either read back whole (magic / version / key / length all match) or refused; there is no half parse.
- **N6** After a device loss `initialized()` is false, frames are skipped and one report is made — **`VK_ERROR_DEVICE_LOST` on the allocation path takes the same route as
  on the submission path** (`noteDeviceLost`, §2.12).
- **N7** A frame's `FrameReport.timing` either belongs to that frame or is absent; the previous frame's value is never
  reused - **by construction**: the books open disengaged at the frame's start and only a read of that frame's own
  timestamp pair engages them, so no exit has to remember to clear it (`VkDeviceClockTest.AFrameReportsItsDeviceTime`
  drives a refused submit between two frames; §2.24).
- **N8 One pass, one dependency**: a pass' entry states every attachment barrier in one `VkDependencyInfo`, so
  `RecordingNumbers::barrier_dependencies` grows by one per pass entry while `barriers` grows by the attachment count
  (`VkContentDrawTest.APassEntryIsOneDependencyWhateverItWrites`).
- **N9 A state command is issued only when the state changes**: within one frame, a draw that repeats the previous
  draw's pipeline, rectangle and raster state issues no state command
  (`VkContentDrawTest.ARepeatedStateIsNotARepeatedCommand`), and a draw that only changes the PIPELINE issues exactly one
  - the bind - because every pipeline declares the same dynamic set
  (`TwoAlternatingPipelinesRestateNoState`). The same shadow covers vertex and index buffer bindings
  (`RecordingNumbers::buffer_binds`, `VkContentDrawTest.ARepeatedBufferBindingIsNotIssuedTwice`): a command buffer keeps
  them across draws and pipelines, so a repeated stream set costs no second `vkCmdBindVertexBuffers` /
  `vkCmdBindIndexBuffer`. The descriptor-set shadow (`RecordingNumbers::descriptor_binds`,
  `VkBatchDrawTest.DistinctStreamRunsReuseTheBoundDescriptorState`) skips a repeated layout/set/offset bind; because
  the layout is part of its key, it survives a pipeline bind and rebinds only when the layout differs.
- **N10 A frame owns what it reads**: a pass' sampled sources and its shadow map are resolved where the frame claims the
  pass, and the pass slot keeps them - so a release announced after the claim parks the record instead of emptying the
  frame's answer, and the record loop of `FrameDriver::recordFrame` takes no lock
  (`VkMultiSessionTest.AReleaseBetweenTheClaimAndTheRecordStillDrawsTheSampledSource`,
  `AFrameKeepsTheSourceItReadsUntilTheFrameEnds`).
- **N11 A table entry names its key, and ends with it**: every cache table whose key is an object must stop answering for it once that object ended, and must never
  answer for a later object at the same address. An entry keyed by a value (`Buffer`, `GeometryDescription`, `ShaderProgramDescription`, `Texture`) holds a
  **`wptr`** of it, not an `sptr`: an `sptr` would keep the value alive for as long as the entry exists, so the host dropping it could never be observed (and a second
  device's entry would look like an outside holder). The key still carries `(address, revision)`, and every lookup AND the sweep ask the weak handle
  first (`C8`), so a row whose value ended is never served, even when a later object is allocated at the same address. The entry ends either on the host's
  announcement (`releaseContent`) or **at a frame's end once the weak handle has expired** (§2.25; `sweepUnheldGeometries` runs before `StreamCache::sweepUnheld`, so an upload
  whose last reader a withdrawal dropped leaves in the same frame end), and a stale binding - one naming a revision its buffer has moved past - is cleared there
  too, so an upload nobody may legitimately read leaves even when the geometry that bound it is never drawn again. A program entry carries the `ContentRef` its pipelines were keyed by, so withdrawal never
  reads the ended description. The property both arms protect is the same one: an entry is never left keyed by an address or an identity the caller may hand to a
  later object, and nothing resident outlives the content that asked for it
  (`VkBuiltinProgramTest.AnInstanceStreamNamesItsBufferAndEndsWhenItDies`, `ARecycledAddressDoesNotInheritThePreviousInstanceBytes`,
  `VkResidencyTest.ASupersededShapeLeavesTheResidencyItReplaced`, `ContentTheHostNoLongerHoldsLeavesResidencyBehind`,
  `ARecycledTextureAddressDoesNotServeThePreviousPixels`, `AnEditNoFrameDrawsLeavesTheSupersededUploadBehindAtOnce`). What the sweep does NOT cover: a sampler cached by VALUE has no holder to ask,
  and an upload is the WHOLE buffer, so a host that fills one segment of a large arena pays for the arena (`G8`: no slice-keyed variant before a host ships
  mostly-unused arenas).

## 6. Caveats and Traps

### 6.1 P1 A fullscreen call must have depth Disabled

- How it fails: the fullscreen triangle sits at z = 0 (the Reverse-Z far plane); inheriting the pass' `TestAndWrite` discards the whole block with **zero VUIDs**.
- How to detect it: the recorder says `recorded=1` per call but the picture is the clear colour; `readColorImage` equals the background everywhere.
- How to prevent it: `planFullscreen()` forces `DepthPolicy::Disabled`; the case `AFullscreenCopyIsDrawnWhateverThePassDepthPolicySays` pins it with a fixture of "default pass
  state + a target with depth" (the old fixture set Disabled explicitly, which is exactly why it did not catch this).

### 6.2 P2 The full-screen set must bind the shadow map the pass resolved

- How it fails: binding 7/8 existing ≠ binding the right map; a white stand-in + a zero block makes the deferred path "shaded in forward, unshaded in deferred", with no
  diagnostic.
- How to detect it: the forward / deferred pictures differ; `ShadowTest`'s sampling case reads a depth of 255 (the stand-in) instead of the map's value.
- How to prevent it: `recordFullscreen` takes a `ShadowSource` and binds the real depth + a per-call `VineShadowBlock` when there is a map, falling back to the stand-in +
  `params.x = 0` only when there is none.

### 6.3 P3 A plan row is unique by `(owner, name)`

- How it fails: declarations with the same name overwrite each other and only the last survives ("only the fourth preview shows").
- How to detect it: duplicate names in the frame table; `VN_FRAME_PLAN=1` shows them directly.
- How to prevent it: previews / declarations use unique names; after changing an object it must be **declared again** (the plan reads declarations, not objects).

### 6.4 P4 Depth is sampleable in three shapes only

- How it fails: MSAA depth, borrowed depth and a fresh target's depth can all be mistaken for a "sampleable image"; a borrowing target does not own the image itself.
- How to detect it: validation reports a layout / usage violation; or the picture is black.
- How to prevent it: `depthPicture()` / `depthPictureView()` are the only entry points; a borrowing target answers `VK_NULL_HANDLE` and the read goes to the lender.

### 6.5 P5 An upload may only be recorded before the rendering instance

- How it fails: `vkCmdCopyBufferToImage` and some barriers are illegal inside a rendering instance (and `vkCmdBeginRendering`)
  may not be followed by one).
- How to detect it: validation reports it directly; or the texture stays in TRANSFER_DST for ever.
- How to prevent it: the head records every upload before the first rendering instance begins (`ContentPlanner::resolveTextures`, called from `resolveFrameHead`); `ContentImages`' "not prepared" gives an explicit `why`.

### 6.6 P6 The ring grows only between frames

- How it fails: destroying the ring inside a frame steps on a buffer a recorded command buffer already names.
- How to detect it: validation's "destroyed while in use"; or a crash.
- How to prevent it: the frame states its material, draw and packet slice counts at `beginFrame` - one material slice
  per resolved `FrameHead::Material` entry, one draw slice per resolved content DrawItem and one packet slice per DrawPacket - so a
  frame that knows its draws never runs short; a shortage that still happens inside a frame (no stated count, or one
  short) records `demand` and skips that draw or packet (reporting once), and `beginFrame` grows it.

### 6.7 P7 Whether the pool can map is a property of the memory type

- How to fail: deciding mappability by "why the block was originally created"; on a device where device-local and host-visible share one type (lavapipe, ReBAR) a legal
  host-visible slice is refused and the device does not start (reporting only "no Vulkan device").
- How to detect it: `ensureRing` fails; `map()` returns null.
- How to prevent it: `map()` checks `memoryTypes[type].propertyFlags & HOST_VISIBLE`; the pool must open before **the first consumer of memory** (a window swap chain's
  depth image is created at `attach`).

### 6.8 P8 A cache report needs a snapshot, not a destroyed object

- How it fails: a report field lives in `ContentDraw`, and `shutdown()` calls `content.destroy()` before reading it — everything turns 0.
- How to detect it: the report reads 0 after shutdown although the file was written.
- How to prevent it: `PipelineCacheReport cache_books` (see `DeviceReports.hpp`) snapshots after `create()`; only cumulative counters (`cache_hits`) are read live while the session is up.

### 6.9 P9 A driver may validate nothing at all

- How to fail: lavapipe advertises `VK_EXT_pipeline_creation_feedback` yet **never reports a hit** and does **not validate** `pInitialData` (a blob with the vendor changed
  is accepted). Reading the driver's silence as "the cache is not working" is a misjudgement.
- How to detect it: `hits_measured == true` while `cache_hits` stays 0.
- How to prevent it: the backend declares only the half it can prove — `preload_handed` (the blob really reached `vkCreatePipelineCache`); hits are reported but not
  demanded; the case pins the hand-over, not the driver's silence.

### 6.10 P10 A cache file's key must belong to the device

- How it fails: handing another driver's / device's cache to `vkCreatePipelineCache` is **undefined behaviour**, not just slower.
- How to detect it: the symptoms are random (a driver-internal crash, wrong pipelines).
- How to prevent it: `PipelineCacheFile`'s key (vendor / device / driver / api / `pipelineCacheUUID`) + a strict read; a mismatched key is refused outright.

### 6.11 P11 The shutdown path must be able to write

- How it fails: a process killed by `SIGKILL` / `SIGTERM` never runs `shutdown()`, so the cache file never appears.
- How to detect it: a host run under `timeout` never has a cache file, while a test does.
- How to prevent it: "write the cache" lives in `shutdown()` and runs before the cache object is destroyed; a test uses the session semantics of an explicit `shutdown()`.

### 6.12 P12 The clock is not free

- How it fails: one timestamp pair per frame costs ~0.8 ms per frame on a software rasteriser (8.30 off / 9.01–9.20 on, three runs each).
- How to detect it: the steady-state median moves up noticeably once the clock is on.
- How to prevent it: sample every 30 frames; an unsampled frame answers absent.

### 6.13 P13 When a window test goes red, suspect the environment first

- How it fails: a leftover window covers the test window ⇒ X11 pixel reads return someone else's picture; several window tests in parallel fight over X.
- How to detect it: a single case run on its own is green; `read-error 8` (`BadMatch`).
- How to prevent it: `pgrep` for leftover processes first; run GUI tests serially; the last `[ RUN ]` line is not the crash point (gtest fully buffers its stdout when
  redirected — use `stdbuf -oL`).

### 6.14 P14 The shut-down order: a resource goes before what it borrows

- How it fails: `vkDestroyDevice` first and a resource's destructor afterwards — the destructor uses a stale `VkDevice` and device table, and the crash lands somewhere
  that looks unrelated; or `allocator.close()` before releasing a target, so returning slices writes into a freed block; or `vkDestroyInstance` before the
  surfaces created on it — a `VkSurfaceKHR` is a child of its instance (`VUID-vkDestroyInstance-instance-00629`), and destroying it afterwards hands the loader
  a destroyed instance handle and aborts; a debug-utils entry point resolved on that instance left non-null outlives its dispatch (`debugMarkers()` lies and a
  later session without the extension calls a dead pointer).
- How to detect it: a crash at shutdown / validation's "destroyed while in use"; a report field turning 0 after shutdown (another form of P8).
  `VkBackendTest.AFailedInitializationReleasesItsSurfacesBeforeTheInstance` stops `initialize()` through the test door after the instance and its surfaces exist
  and before any device does: with surfaces cleared after the instance, the layer reports `VUID-vkDestroyInstance-instance-00629` and the loader aborts on
  `vkDestroySurfaceKHR` with `VUID-vkDestroySurfaceKHR-instance-parameter`; with the order restored a fresh session comes up. `TheDeviceComesUpAndGoesDownCleanly`
  and the same failed-init case see `debugMarkers()` false once shutdown cleared the instance-resolved entry points.
- How to prevent it: `DeviceCore::close()` has a fixed order — `vkDeviceWaitIdle` → write the cache → content → targets → windows → **pool** → command pool / fence / query
  pool → device → messenger → instance; every step is idempotent and a failure in one does not skip the rest. The surfaces are cleared TWICE by design: inside the
  device path before `vkDestroyDevice` (their destructors destroy the swapchain/depth image and wait on the queue), and again before the messenger/instance in the
  no-device path (a failure between the instance and the device leaves surfaces whose parent is about to go). The instance's entry points
  (`debug_label_begin` / `debug_label_end` / `debug_object_name`) are cleared with it, never left over a destroyed dispatch.

### 6.15 P15 Dynamic rendering inserts no dependency, and states no layout

- How it fails: a render pass moved every attachment from `initialLayout` to the subpass layout and ordered the pass' accesses
  after what an earlier submission did. `vkCmdBeginRendering` does NEITHER: an image whose layout differs from the one its
  `VkRenderingAttachmentInfo` states is an invalid command (`VUID-vkCmdBeginRendering-pRenderingInfo-09592`), and two passes
  into one attachment have no execution dependency between them unless the recorder writes one.
- How to detect it: validation names 09592 at the pass' first draw (MEASURED: skipping `beginRendering`'s transitions turns
  seventeen `test_vk` cases red, each pointing at that VUID); a second pass that LOADs what the first wrote reads stale data
  with no message at all on a driver that does not hazard-check.
- How to prevent it: `DynamicRendering::beginRendering` records one barrier per attachment before the instance - including one
  between two identical states, which IS the dependency - and the LAYOUT it starts from is the record of THAT image
  (`TargetObjects::color_layouts` / `multisample_color_layouts` / `depth_layout` / `depth_picture_layout`, `WindowTarget`'s
  per-image record), written by whichever command moved it. A new caller must state its layouts instead of assuming a render pass
  would move them, and a new MOVER must write the record of the image it moved.
- Two IMAGES are not one layout: a multisampled target's depth ATTACHMENT and the picture it resolves into part company as soon
  as the picture is sampled - the sample buffer stays an attachment (it may not be sampled at all) and the picture moves to
  `SHADER_READ_ONLY_OPTIMAL`. One record for both states a layout an image never had. How to detect: a second frame over the same
  multisampled map reports `VUID-VkImageMemoryBarrier2-oldLayout-01211` (MEASURED; `VkShadowTest.AMultisampledMapDrawnAgainStatesBothDepthImages`
  is red without the split). AND ONE IMAGE CAN BE BOTH: on a single-sampled set the attachment is the picture, so a recorder
  that says "the attachment is never sampled" drops the SHADER_READ_ONLY -> depth attachment barrier, and the next frame reports
  `VUID-vkCmdBeginRendering-pRenderingInfo-09588` (MEASURED on the application's `open_demo`, 2026-11-24;
  `VkShadowTest.ASingleSampledMapDrawnAgainStatesItsDepthAgain` is red without it). The COLOUR HALF is the same rule on the other
  attachment: a picture a full-screen draw sampled must return to the attachment layout before the next pass writes it, and answering
  "colour attachment" for every picture reports `VUID-vkCmdBeginRendering-pRenderingInfo-09592` plus `vkCmdDraw-None-09600`
  (MEASURED; `VkDeferredTest.TheDeferredFrameIsDrawnAgainAfterItsGbufferWasSampled` is red, at one sample and at the device's
  maximum). One record per image is what makes both halves unrepresentable rather than fixed.
- A BORROWED depth is a dependency, not an exception: `shareDepth`'s image belongs to the lender, its layout does not move, and
  the barrier must still be recorded - it orders the lender's write before the borrower's LOAD and depth test. NOT measured: an
  ordered implementation shows no pixel difference and this environment's validation does not report the missing hazard, so the
  rule is pinned by `BarrierPlanTest.ASameStateBarrierStillCarriesTheDependency` (the table) and by the comment at the call
  site, not by a device case.

### 6.16 P16 An allocation failure classified across kinds

- How it fails: treating any `vkAllocateMemory` failure as "out of video memory" — a session whose device is lost keeps running, the host is told "the target cannot be
  built", it goes off to release content (uselessly), and it retries on a dead device until the process ends.
- How to detect it: `test_vk`'s `VkMemoryFailureTest.ALostDeviceDuringAnAllocationEndsTheSession` (inject `VK_ERROR_DEVICE_LOST`: `initialized()` must turn false) and
  `VkMemoryAllocatorTest.ARefusedBlockSaysWhichKindOfFailureItIs` (the four kinds are four values, and the driver's raw result travels with the report).
- How to prevent it: classification lives in one place (§2.12) and the pool reports facts only; `MemoryBlockCreator` is the failure path's injection point —
  `vkAllocateMemory` does not fail on a healthy machine, and without it these cases cannot be written. The one class that never reaches the driver is
  `BeyondAllocationLimit`: the heap and `maxMemoryAllocationSize` are device answers the pool holds, so a resource above them is refused from the facts
  (`VkMemoryAllocatorTest.AResourceLargerThanItsHeapIsRefusedWithoutAskingTheDriver`, `...DevicesAllocationCeilingIsRefusedEvenWithHeapRoom`, and
  `ABlockRoundedUpTo64KiBStaysInsideTheCeiling` for the rounding). The same doctrine covers buffer CREATION: `maxBufferSize` and the zero-size rule
  (`VUID-VkBufferCreateInfo-size-06409` / `-00912`) are refused by `acceptsBufferSize` before `vkCreateBuffer`, and the one factory (`HostBuffer.hpp`) plus the
  `vk_buffer_creation` gate make a second creation path - the way a rule gets missed - impossible to add silently.

### 6.17 P17 A frame that never reached the queue moved nothing
- How it fails: the layout records are written WHILE RECORDING (that is what lets the next pass state the right
  `oldLayout`), on the premise of `C1` - one submission per frame, one fence wait. A frame that dies between its first
  `beginPass` and its `vkQueueSubmit` (a command buffer that will not end, a submit the driver refuses) has advanced
  records for commands the GPU never executed, so the next frame states layouts no image was ever in (validation's
  `oldLayout` mismatch, or a picture nobody wrote read as if it had been). The window half has a second form: an ACQUIRED
  swapchain image was taken and its `image_available` semaphore signalled, and a frame that never presented leaves both
  behind - the next acquire may not even hand that signalled semaphore to the driver again.
- How to detect it: `vkQueueSubmit` does not fail on a healthy machine, so the witness is the code path itself -
  `FrameDriver::executeFrame` rewinds on EVERY return after the first pass was recorded
  (`rewindUnrunFrame()`), and gives the acquired image back on the paths that fail after the acquire
  (`giveBackWindowImage()`). The memory-failure injection (`MemoryBlockCreator`) and the two submission doors
  (`Device::refuseNextSubmit()` / `Device::refuseNextCompletionFence()`) are how to reach it on purpose; a fence that
  cannot be acquired reports `vk.frame.fence_failed` and takes the same rewind/give-back/refuse-batch exit
  (`T127`).
- How to prevent it: `TargetObjects::resetLayouts()` puts THIS frame's own attachment sets back to `Undefined` (content the
  GPU never wrote, so the next pass clears rather than loads); a **rewind log** (`MovedLayout`) puts a sampled source's or a
  shadow map's record back to the EXACT value it had, because those images may hold a picture an earlier frame wrote and
  nothing can reproduce (a wholesale reset there would discard a baked target); a borrowed depth's lender record is logged
  BEFORE the borrowing pass opens and restored from that log (reverse order, so sequential moves of one record unwind
  exactly), never cleared by the borrower's reset; and `WindowTarget::abandonFrame()` rebuilds
  the swapchain, which returns the acquired image and starts every window record at `Undefined`. The rewind restores
  the moved-layout log FIRST and resets this frame's own targets SECOND, so a target the frame wrote and later sampled
  ends at `Undefined` rather than the intermediate attachment layout its sample move logged as `previous`
  (`VkContentDrawTest.AFailedFrameThatSamplesItsOwnTargetLeavesItUndefined`). Only what THIS frame moved is touched, so
  another driver's targets are never rewritten.
- NOW COVERED, including the texture half: a recorded texture copy is PENDING in its batch and is promoted only by
  `ContentImages::batchCompleted` (the fence was waited) or parked by `batchAbandoned` - so a frame that never reached
  the queue publishes no image nobody filled (§2.21, §6.19).

### 6.18 P18 A boundary that does not wait measures arrival

- How it fails: a per-pass clock boundary written at `TOP_OF_PIPE` takes its timestamp when the command processor REACHES it, so a pass' span is queue latency
  rather than the pass' work. Two passes with the same command count then report the same near-zero time whatever each one drew, and a host optimising "the slowest
  pass" optimises nothing. The first version of F13 had exactly this shape, and the case that existed could not tell: its only quantitative assertion is "the
  segments do not exceed the frame", which a report of zeros satisfies.
- How to detect it: `VkPassTimingTest.AHeavyPassReportsMoreTimeThanACheapOne` - a 512x512 clear must report more time than a 4x4 one once the frame is long enough to
  divide. **NOT distinguishable on a software rasteriser**, which executes commands in order and makes the old stage look right; the mutation that reverts the
  boundary to `TOP_OF_PIPE` leaves every timing case green here. That is why the STAGE is pinned as a value:
  `VkPassTimingTest.APassClockBoundaryWaitsForEveryCommand` asserts `kPassClockBoundaryStage == ALL_COMMANDS` and
  `kFrameClockStartStage == TOP_OF_PIPE`, so the meaning does not depend on one device's execution model.
- How to prevent it: the two stages are named constants in `FrameDriver.hpp` (the unit that writes the timestamps), and no call site spells a stage of its own.

### 6.19 P19 A copy that never ran must not become resident

- How it fails: an image published at RECORD time is resident while still `UNDEFINED`. A later frame finds its revision,
  binds it (its descriptor names `SHADER_READ_ONLY_OPTIMAL`) and samples an image the driver never wrote: black pixels, a
  layout VUID, and no re-upload, because the revision matches. The second form is quieter: with two drivers, the other
  one's frame head finds the entry before its copy was even submitted.
- How to detect it: `ContentImages::Progress::live` must not move until the batch's fence was waited, and
  `Progress::pending` must be back to 0 once the verb that recorded it returned. A refusal the device honours
  (`Device::refuseNextSubmit` / `Device::refuseNextCompletionFence`, test doors) makes the failure reachable: the case
  then asserts that the NEXT frame uploads the texture itself and draws its colour, instead of binding the entry the
  failed batch left behind.
- How to prevent it: publish in `batchCompleted`, refuse an unsubmitted batch in `batchRefused` (settled once by
  `FrameRun::settleUploadBatch`, whose destructor settles an armed early exit as `Refused`; `batchAbandoned` remains the
  coordinator's teardown path for a book left open), and keep the pending entry in the batch's own book
  (`ContentImages`). A HOST-FILLED stream is the other kind and keeps the `FrameAdmissions` rule (§2.17): its bytes
  exist immediately, so only the claim/publish half applies to it.

### 6.20 P20 A program is a value, not a verdict

- How it fails: a program is editable to any stage list, so a description that is complete for a full-screen pass is
  incomplete for a content draw - and a refusal remembered on the PROGRAM then refuses the legal use too, for the rest of
  the session (the shape proposed, and the one this design rejects).
- How to detect it: a full-screen draw whose fragment-only program compiles fine draws nothing, and the diagnostic says
  the program is broken rather than the use.
- How to prevent it: the requirement lives in `buildPipeline` (the pipeline that states the stages), the refusal is per
  DRAW with `vk.content.program_stage_missing`, and nothing about stage completeness is cached on `ProgramEntry`
  (`VkContentDrawTest.AFragmentOnlyProgramIsAWholeFullScreenProgram`).

### 6.21 P21 A recorded command is a lifetime, not a step

- How it fails: an image destroyed while the command buffer that copies into it is still to be submitted. The call is
  legal to the API - the image is no longer in use by a SUBMITTED command buffer - and invalid to the submission: this
  is `VUID-vkDestroyImage-image-01000`, and a driver that does not check reads freed memory when the barrier and the
  copies execute. The shape: a staging allocation inside the recording loop, so the failure came AFTER
  the transition had been recorded, and the failure path destroyed the image that transition named.
- How to detect it: NOT by the validation layer, measured - with `VK_LAYER_KHRONOS_validation` 1.4.341 installed the
  `Z15` shape produces no message at all, because the destroy happens before the submission and the layer's in-use
  check sees only submitted references. The ordering is pinned by numbers instead: `Device::recordingNumbers()` across a
  frame whose upload is refused must spend exactly what a frame with no upload spends
  (`VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage`).
- How to prevent it: the two halves of §2.23 - prepare (fallible, records nothing) then record (records, fails nowhere) -
  and the rule that a destroy after a recorded command is a RELEASE through the batch's books or the park queue, never
  an immediate `vkDestroy*`. The failure has to be injected to be reached at all (`vkAllocateMemory` does not fail on a
  healthy machine): `Device::setMemoryBlockCreator` plus a texture whose staging exceeds the first host-visible block
  while its image still fits the first device-local one refuses the staging and nothing else.
- **This rule's own cost, which is not a second defect**: staging is one contiguous range now (§2.23), so a large upload
  needs one free run of its size - on a fragmented host-visible heap it is refused where per-layer requests would each
  have found a hole. The refusal says which case it was: `vk.memory.out_of_memory` names the bytes asked for and, when
  the pool still holds free bytes, "N free (largest run M)" beside the reserved/in-use totals - so "a large upload
  refused while small ones succeed" is this trade, and "nothing free at all" is a real shortage.
- **Retry is per revision, not per frame (T71, closed 2026-12-29)**: a refused texture upload was once retried on every
  frame the texture was bound (rebuilding image, device memory, view, staging buffer and the refused allocation each
  time). `ContentImages::Impl::FailedUpload` now remembers the refusal per `(id, revision)` with the sentence, so a
  later frame answers the same `why` with one map lookup and no device call. A newer revision, `releaseTexture` (the
  host's explicit retry door, named in the release contract) or the unheld sweep clears the row; the episode rule still
  keeps the diagnostic to one line.

### 6.22 P22 A give-back must not erase the answer

- How it fails: the acquisition is two facts stated in one flag. `window_acquired` answers "the presentation engine's
  image is still owed back" and, in the same bool, "this frame promised the surface a picture". A failure path MUST give
  the image back, so it clears the flag - and the answer that asks "did this frame promise a picture" then reads false
  on exactly the paths it exists for. Nothing crashes and no VUID fires: the frame answers `Skipped`, the host reads it
  as "nothing to present", and neither the size re-announcement nor the lost-picture line runs for a picture that really
  was lost.
- How to detect it: a real window frame whose submit is refused (`Device::refuseNextSubmit`) must answer `Lost`, and
  `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents` read `Skipped` for as long as the
  defect lived. The shape to watch for is a comment that states the intended answer directly above an assertion pinning
  the actual one; reading the branch shows nothing, because the branch is well formed and UNREACHABLE.
- How to prevent it: the fact that must survive an act is a field beside the one the act clears (`picture_owed` /
  `window_acquired`), the answer is one function every non-presenting exit calls (`unrunOutcome`), and the give-back is
  one method on the value that owns both facts - so no call site can return the image while dropping the promise.

### 6.23 P23 A fence is reset only after it signaled, and a child is destroyed before its parent

- How it fails: `vkResetFences` is called unconditionally after a wait, even when the wait failed (`VK_ERROR_DEVICE_LOST`) -
  the fence is then still associated with an incomplete queue command, which `VUID-vkResetFences-pFences-01123` forbids. The
  same ordering error destroys a `VkSurfaceKHR` after its instance (`VUID-vkDestroyInstance-instance-00629` /
  `VUID-vkDestroySurfaceKHR-instance-parameter`), and an instance-resolved function pointer outlives the instance's dispatch.
  None show on a healthy run: a refused submit leaves the fence unsignaled and unassociated, so resetting is merely useless
  there; only a device loss or a failed bring-up reaches the forbidden case.
- How to detect it: the one submit verb (`DeviceCore::submitAndWait()`) resets the fence only inside `if (completed)`,
  and `ReadbackStaging::run` resets inside the wait-success branch; the failed-init test above catches the
  surface/instance order with the validation layer and the loader, and the `debugMarkers()` assertions catch the stale
  entry points.
- How to prevent it: `completed` is the one proof the wait returned success, so the reset is guarded by the same value
  the completion is (never by the fact that a submission number exists); object destruction follows the Vulkan parent
  relation (`surface -> swapchain -> image -> view -> instance`), and every pointer resolved from an instance is cleared
  when that instance is destroyed.

### 6.24 P24 A multisampled sample buffer does not cross a frame

- How it fails: each frame's last writer of a multisampled target resolves the sample buffers into the picture and stores
  the sample buffers `DontCare` (`resolvesSampleBuffers`, `beginRendering`). A later frame's first pass has no samples to
  keep, but a load rule that asks the set's frame-spanning `fresh` flag (`holdsPicture()`) answers Load and blends onto
  bytes the previous frame discarded - undefined on a tiler, while an immediate-mode driver usually keeps the bytes and
  hides it.
- How to detect it: `VkMsaaTest.AFirstPassOfAFrameDoesNotLoadSamplesAnEarlierFrameDiscarded` draws red into a
  multisampled target in frame one, then frame two's first pass states `depthOnly` (keep the colour) with a black clear
  value: the fixed backend clears black because `Load` on a set with no this-frame picture becomes Clear, while a
  frame-spanning `fresh` flag keeps the old red. `VkMsaaTest.ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew`
  stays the other half - a second pass of the SAME frame still loads what the first stored.
- How to prevent it: `FrameRecording` keeps the off-screen write ledger (`targetWritten` / `noteTargetWritten`, keyed by
  the `TargetObjects` record `PassTarget::targetRecord` names), and `FrameDriver::recordPass` uses it for a multisampled
  set's `preserve` input to `resolveAttachmentOps` instead of the target-spanning `fresh` flag; a non-multisampled set
  keeps asking `holdsPicture()` so its picture still persists across frames.

## 7. Rejected Options

| # | Option | Reason | ADR |
|---|---|---|---|
| D1 | using `VMA` for memory | `G8`: today's consumers (targets, textures, streams, the ring, staging) are covered by the hand-written pool; a new dependency has to be paid for by someone | — |
| D2 | one `vkAllocateMemory` per resource | `G10`: allocations grow with the scene, and `maxMemoryAllocationCount`'s failure shape is "it looks like out of video memory" | — (changed, see F10) |
| D3 | compiling SPIR-V inside the plugin (a backend-local `ShaderCompiler`) | `G2`: that would point a dependency at a plugin that is not the compiler's owner; glslang is supplied centrally by `cmake/VineGlslang.cmake` | — |
| D4 | synchronization2 / dynamic rendering "later" | `G8` said the target was API 1.2; the 1.3 floor and the retirement's ordered batch made both the floor move and the legacy path go - D4 is LANDED as steps 1/1b/`T11` (2026-11-23) | `../decisions/ADR-2026-11-23-retiring-the-reference-backend.md` |
| D5 | putting the cache file format into the SDK | `G1`: the SDK does not know Vulkan; the right seam is "the host gives the location, the backend the format" (§2.9) | — |
| D6 | implementing several frames in flight directly | `G4`: changing the "read when drawn" contract needs a decision document first; the measured ceiling is about 10% (the device is 90%) | `../decisions/ADR-2026-11-15-vk-keeps-one-frame-in-flight.md` |
| D7 | splitting the device and the session objects right away | `G8`: the contract is one frame in flight, one at a time, and a split would only add a layer of forwarding; because concurrent frames are clearly wanted it lands in **two steps** (the gate + the contract first, then the split) rather than in one go | `../decisions/ADR-2026-11-15-device-is-a-pool-sessions-own-frames.md` |
| D8 | an attachment-set base class for `TargetObjects` / `WindowTarget` | `G10` / `G12`: a vtable in a value type, and one header that would have to know both; a `PassTarget` VALUE (owner pointer + four answers) gives the frame body one shape without either cost (§2.20) | — |
| D9 | giving `Buffer` a unique id, or a weak handle, so an entry can outlive its key's address | `G10` / `G1`: a `wptr` would make every cache entry a holder of the primitive every content value already shares, for one table's liveness question; an id neither ends the entry nor answers the multi-session case (two caches would hold it for ever) - `wptr` is the non-owning answer the table already uses | `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` (option E, rejected) / `ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end.md` |
| D10 | ending an unheld entry by a TTL, an LRU or a byte cap | `G1`: the SDK states the opposite rule (`graphics-content-lifecycle.md` 2.3: no cap, no LRU, no pressure eviction), and "the host stopped holding it" is already observable exactly - the cache's share is the last one | `ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end.md` |
| D11 | retrying a refused instance upload every frame (the report saved by the episode rule) | `G11` / `G10`: the message was deduplicated but the allocation, the copy and the refusal were not - a broken stream would ask the pool for a block every frame. `Z13` closed it with the flag the other two fills already carry | — |
| D12 | reporting an unready presenter as `vk.window.presenter_missing` | `G4`: a code is an identity a host matches, and the second condition is not the first fact - the window's own state was never said. `Z14` split the codes and made the window answer `presentationState()` | — |
| D13 | PARKING a texture entry whose upload was refused, instead of removing the failure from the recording phase | `G1` / `G3`: the interleaving was the defect. Parking keeps a reader of `recordUpload` believing it may fail halfway, and leaves the batch's staging describing a copy whose destination nobody publishes - two answers for "what this batch recorded". One staging buffer per upload plus a prepare/record split removes the state instead (§2.23) | `../decisions/ADR-2026-11-27-an-upload-is-prepared-then-recorded.md` |
| D14 | answering `Lost` from a local captured at the failure site, or resetting `books.timing` on the failure path | `G1` / `G3`: a local in `executeFrame` is not reachable from `claimPasses`, which is where the walk gives the image back, so the two answers would drift apart again; and "reset the device time where the frame failed" is one more exit to remember - the exit that was forgotten IS `Z20`. One field beside the hold, one answer function, and one reset before any exit can return (§2.24) | — |
| D15 | carrying the retired backend's scissored depth clear (`vkCmdClearAttachments` at the pass' viewport) into this backend | `G8` / `G1`: dynamic rendering's load op covers the whole attachment and no consumer needs a rectangle-scoped reset; the SDK states the alternative (write depth there - `PassDesc::clear_depth`). The window is one rendering instance PER PASS, so a later pass' colour clear is a load op like any other: honoured, never refused (§2.7 `T24`) | — |
| D16 | repairing a `ContentRef` a host reports twice (comparing the geometry row's declaration and offset/count, then re-shaping the row) | `G1` / `G4` / `G10`: the repair cannot cover the VALUE half - a buffer's contents and a program's text are compared nowhere, so a byte rewrite under a rolled-back revision still draws the first value - while it makes one contract answered two ways across five tables, at one live read per binding per frame. The SDK now refuses a backwards report at `setRevision` (`Geometry` / `Buffer` / `Shape` throw `std::invalid_argument`); a table must not guess or repair | `../decisions/ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md` |
| D17 | naming every episode field and writing `rearmAll` by hand | `G1` / `G6` / `G11`: a new cause compiled without its re-arm line, reported once and stayed silent for the session; the cause enum now indexes and re-arms the set (§2.31). The cost is a cause enum ending in `Count` and a `ReportEpisodes` template, bought once for three owners | — |
| D18 | one generic `Content*` table template over programs / streams+geometry / images | `G8` / `G1`: the shared protocols already have helpers (`ContentUploadBatch`, `ResidencyClaims`, `ContentBatch`, `ContentPark`); pipeline publication (compile → per-key refusal → variant index) is not upload publication, so a common base would either flatten those differences or become a pass-through layer. Revisit when a fourth content kind repeats the same pending → promote pair | — |
| D19 | making `DeviceCore` a PImpl or splitting its header per subsystem to shrink the include fan-out | `G1` / `G14`: the shared device state (pool, caches, targets, timeline, windows, locks) is one owner by design; the layers that matter are already separate (`Device` facade, `DeviceCore` shared state, `FrameDriver` per-session machinery). The fan-out is compile-time only, while hiding the fields behind accessors would add forwarding on every frame and hide the lock pairing the class exists to state; revisit only if a second device type reuses part of it | — |
| D20 | letting each owner keep its own image creation sequence, or wrapping images in a generic RAII `VkImage` / `VkImageView` handle template | `G8` / `G10`: the owners already state their destruction order (views before images, batch/park before destroy), and a handle template would hide the borrowed device/allocator pair and duplicate the owners' lifetime policy; free functions in `ImageResource.hpp` keep the birth rules and cleanup in one low-level place without adding a second lifetime layer (§2.32) | — |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
|---|---|---|
| T1 | the whole behaviour | `build/bin/test_vk` (443 cases / 62 suites on 2026-12-31; excluding `HostWindowReadTest.*` 440 cases / 61 suites, 438 passed / 2 environment skips in the recorded run - the allocator did not hand the withdrawn texture's address back; `scripts/measure_graphics_claims.py`); `ctest -R test_vk` |
| T2 | the rendered region is exactly what the commands promise | the `Probe` cases in `test_vk` (`VkContentDrawTest`, `VkContentTargetTest`, `VkShadowTest` compare read-back pixels) |
| T3 | the exposure boundary and the seam-free low level | `ctest -R vk_exposure` (V2 / V4 / V5 / V6 / E1 / E2, `scripts/check_vk_exposure.py`) |
| T4 | the cost model does not regress | `VkUniformRingTest.*`, `VkMemoryPoolTest.ASteadyFrameAllocatesNothing` (turning the cache off must go red) |
| T5 | validation is silent | in those runs `diagnosticCount(InitFailed)` is 0, and with the layer installed the whole suite produces **0** driver messages (warning or error) - measured 2026-11-27, `VK_LAYER_KHRONOS_validation` 1.4.341 |
| T6 | a real host | `VN_BENCH_WARMUP=1 VN_BENCH_FRAMES=48 ./vntest --open demo`: median ≈ 8.2 ms, 11 passes / 10 draws, no `vk:` diagnostic |
| T7 | documentation and gates | `python3 scripts/check_ai_docs.py --strict` + §5.2 R5's scripts |
| T8 | mutations are load-bearing | recorded in `../memory/graphics.md`: the ring / set, pool and cache-file mutations each turn only their own cases red |
| T9 | readback | `OffscreenClearTest`, `ContentTargetTest`, `VkMemoryPoolTest.AReadbackGivesItsStagingBytesBack` |
| T10 | content is resident only when its fill is proven | `VkPrepareUploadTest.APrepareWhoseSubmitFailsPublishesNothingAndTheNextFrameUploadsAgain` (a refused submit through `Device::refuseNextSubmit`; the mutation that publishes at record time turns it red - §2.21, §6.19) |
| T11 | a table entry names its key and ends when nobody can ask for it any more | `VkBuiltinProgramTest.AnInstanceStreamNamesItsBufferAndEndsWhenItDies` (the entry holds no share - `useCount` shows only the test's own reference - and the stream leaves at a frame end with no announcement), `ARecycledAddressDoesNotInheritThePreviousInstanceBytes` (the picture is the fresh buffer's; the stale row is withdrawn at the lookup, before any sweep - verified by reverting the lease check in `ensureStream`) and `VkResidencyTest.AnInstanceBufferEditedEveryFrameLeavesOneUpload` (five revisions of one host-held instance buffer leave ONE upload - verified by dropping the revision half of `sourceIsStale`, which turns the count red) |
| T12 | a pipeline never states a stage without a module, and an incomplete program is reported as a program fault (never as a state the driver refused) | `VkContentDrawTest.AProgramWithNoVertexStageIsRefusedAsAProgramFault` (the code, the sentence naming the stage, the clear picture), `AComputeStageIsRefusedRatherThanDropped`, `AFragmentOnlyProgramIsAWholeFullScreenProgram` (the same program is complete for a full-screen pass - §2.22) |
| T13 | a refused fill is not retried | `VkResidenceWireTest.ARefusedInstanceUploadIsRememberedInsteadOfRetriedEveryFrame` (with block creation refused, the second frame does not reach `vkAllocateMemory`, and a new revision retries), `VkContentImagesTest.ARefusedUploadIsRememberedUntilReleaseOrNewRevision` (a refused texture revision keeps its sentence and pays no allocation on the next lookup; a new revision or `releaseTexture` retries) and `VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage` (repeated frames on the refused revision do not reach the block creator; `releaseContent` restores the retry) |
| T14 | an unready presenter names its own cause | `VkWindowPresentTest.ADetachedPresenterAnswersItsOwnReasonInsteadOfAccusingTheHost` (`presentationState() == Detached`; the frame reports `vk.window.not_ready`, never `presenter_missing`) |
| T15 | an upload records nothing when it is refused, and everything it names outlives the recording | `VkResidencyTest.ARefusedTextureUploadRecordsNothingSoTheFrameNamesNoDestroyedImage` (a staging block refused through `Device::setMemoryBlockCreator`: the frame spends exactly what an upload-free frame spends - `Device::recordingNumbers()` - the picture is the stand-in; a repeat frame on the refused revision pays no allocation, and after `releaseContent(texture)` the next frame uploads and samples the texture; the mutation that records the transition before the allocation turns those numbers red - §2.23, §6.21, §2.21) |
| T16 | a frame that did not run answers for itself: `Lost` when it owed the surface a picture, and no device time | `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents` (a refused submit through `Device::refuseNextSubmit` on a real window: `Lost`, the image given back, and the NEXT frame presents - the mutation that answers from `window_acquired` again turns it red) and `VkDeviceClockTest.AFrameReportsItsDeviceTime` (a refused submit between two frames answers DISENGAGED, not the sampled frame's number; the mutation that puts the timing resets back inside `if (completed)` turns it red - §2.24, §6.22, `N7`) |
| T17 | a frame end beside a recording driver keeps what that body names, and ends the entry once it is gone | `VkMultiSessionTest.AFrameEndBesideARecordingDriverKeepsTheContentThatDriverNames` (driver B is held inside its record by a refused packet while the host drops the shape and driver A's frame ends run the sweep: the geometry row stays at 2 live during the recording, and the next frame end after B finished takes it to 0 with its bytes; withdrawing regardless of the share reddens the keeping half, skipping the geometry sweep reddens the ending half - §2.25) |
| T18 | a sampler's LOD range reaches the device, so a mip chain is read at the level the host names | `VkContentDrawTest.ASamplerReadsTheMipLevelItsLodClampNames` (a 2-level image: level 1 green, base red; `min_lod = max_lod = 1` reads green and the control sampler with both clamps at 0 reads red; dropping the range from `samplerFor` reddens the first assertion - §3.1.7 F7) |
| T19 | a layout is stated once: every device-facing consumer reads the barrier table's row, and a pass' entry is one batch | `ctest -R vk_layout_literals` (`scripts/check_vk_layout_literals.py`: no `VK_IMAGE_LAYOUT_*` outside `BarrierPlan.{hpp,cpp}`, and the table still states all seven rows) and `BarrierPlanTest.ABatchOrdersASameStateBarrierButOnlyMovesAChangedOne` (the batch's two verbs: `order` appends a same-state dependency, `move` refuses it and writes no record when full) - §2.7 |
| T20 | the binding numbers have one C++ home and the shader texts agree with it | `ctest -R vk_bindings` (`scripts/check_vk_bindings.py`: `vine_params.glsl`'s blocks, the slot samplers in `TextureSlot` order and `BuiltinShaders.cpp`'s `shadowBindings(...)` call against `ContentAbi.hpp`; moving the lights or the shadow map in either text reddens it) - §2.26 |

| T21 | a declaration above the device's extent ceiling is refused with both numbers, and the ceiling itself is at least Vulkan's floor | `VkContentTargetTest.ATargetAboveTheReportedExtentLimitIsRefusedNotDrawn` (request = reported ceiling + 1; one `vk.target.extent_above_limit` with `requested` / `supported`, readback NotReady) and `BackendTest`'s `max_target_extent >= 4096` - §2.27 |
| T22 | a surface's answers become one request, the answers no desktop gives are pinned, and every refusal carries its own sentence | `VkWindowSurfaceTest.*` (11 synthetic cases: the surface's own extent, the free-surface clamp, the image-count cap, the format rank (an 8-bit sRGB pair beats an earlier wider sRGB one, an sRGB space beats a non-sRGB first entry, the earlier entry wins within a rank), the `VK_FORMAT_UNDEFINED` sentinel, the composite fallback, the `NoColorUsage` / `ZeroExtent` / `NoFormats` refusals, and each refusal's sentence being non-empty and distinct) - §2.28 |
| T23 | the clock and `GpuTimings` read the CHOSEN family's timestamp bits (and the period), and the advertised feature always has a report behind it | `VkDeviceChoiceTest.TheFamilysZeroBitsAnswerNoClockWhateverTheDeviceReports` / `TheFamilysLowestLegalAnswerIsAUsableClock` / `ABitCountVulkanDoesNotDefineIsNotAClock` / `ATickWithoutAPeriodIsNotAClock` (fabricated answers; the `>= 36` → `> 0` mutation reddens exactly the 20-bit case) and `VkPassTimingTest` (with the pool disabled while the feature stays on, both cases redden) - §2.29 |
| T24 | a window frame's passes load and clear by ONE rule, and the first pass' clear cannot be kept | `VkWindowPresentTest.ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy` (three blocks: a later depth-only pass keeps the drawn picture; a later pass' stated colour clear wipes it - white over the triangle; a FIRST pass that states keep-the-colour still clears it, read after every swapchain image holds the previous picture - `preserve` forced false reddens the first block, forced true reddens the third, and dropping the group colour clear reddens the second - §2.7) |
| T25 | a texture above the device's extent ceiling is refused by name, and the failed slot's presence bit stays clear | `VkContentDrawTest.ATextureAboveTheDevicesCeilingIsRefusedAndItsSlotFlagStaysClear` (a 1x1 control sets the bit; a ceiling+1 x 1 texture reports one `vk.content.material_texture_skipped` naming both numbers and the probe draws the factor, not the stand-in; forcing every slot's bit set reddens the refusal half, dropping the numbers reddens the message half) and `BackendTest`'s `max_texture_extent >= 4096` - §2.27 |
| T26 | a draw that announces more typed lights than the block carries reports it once per episode, and the draw still runs | `VkContentDrawTest.ALightOverflowIsReportedOncePerEpisode` (ten directional lights plus an ambient: ONE `ChannelIgnored` / `vk.content.lights_ignored` whose sentence names "8 of the 10" and the capacity; the next frame none; a fitting frame ends the episode; the next overflow reports again; `ContentSkipped` stays 0, so the draw was not refused) and `LightBlockTest.OnlyEightLightsGetSlots` (the SDK side of the arithmetic: ten announced, eight represented) - §2.14 |
| T27 | a LOD bias above the device's answer is CLAMPED before `vkCreateSampler`, never handed over and never refused | `VkContentDrawTest.ALodBiasAboveTheReportedCeilingIsClampedNotRefused` (the bias is the REPORTED `max_sampler_lod_bias` + 1: the validation layer is the oracle - an unclamped value reports `VUID-VkSamplerCreateInfo-mipLodBias-01069` through this device's route, verified by letting `samplerFor` pass the raw field), the picture still samples the texture, and `ContentSkipped` stays 0 - §2.27 |
| T28 | a sampler state no driver can be handed is refused by name and the slot keeps the default sampler | `VkContentDrawTest.AnInvertedLodRangeIsRefusedAndTheSlotKeepsTheDefaultSampler` (`min_lod = 2`, `max_lod = 1`: one `vk.content.sampler_skipped`, no driver message, and the 2 x 2 texel quad reads grey - the default LINEAR state - instead of the authored NEAREST white; removing the pair check reddens both halves) - §2.27 |
| T29 | a sampler state past the device's count is refused instead of created | `VkContentDrawTest.TheSamplerCeilingRefusesTheNextStateInsteadOfCreatingIt` (the test door lowers the cache to the two states the backend itself creates - default and shadow - so the first authored state is the one past it: one `vk.content.sampler_skipped`, no driver message, and the slot reads with the default LINEAR sampler; dropping the count check reddens the picture half) and `BackendTest`'s `max_sampler_count >= 4000` - §2.27 |
| T30 | a release names the value the object has CACHED and builds nothing; a superseded revision ends at the frame end that finds its value ended | `VkResidencyTest.AReleaseReadsTheCachedValueAndNeverDescribesTheContent` (a never-drawn geometry answers "nothing resident" and its `cachedDescription()` is still null afterwards, so the read did not build; then release-edited-then-release) and `AReleaseOfAnEditedShapeLeavesTheSupersededEntryToTheFrameEnd` (edit + announce + release: the superseded row stays, the next frame's describe lets the old value end and the same frame end takes its streams; with `description()` in the verb the first case reddens - §2.5) |
| T31 | an instance slice is a DRAW argument, and a primitive's slice is the shape's | `VkBuiltinProgramTest.TwoDrawsOfOneRevisionPlaceTheirOwnInstances` (two commands of ONE revision with different buffers: each triangle lands where its own matrix places it - an entry that kept the slice would place the second with the first's), `VkResidencyTest.ReleasingAGeometryLeavesTheInstanceStreamToItsBuffer` (a geometry release drops the vertex and index uploads and keeps the command's instance upload, which then leaves on its own announcement) and `ReleasingAGeometryNamesTheInstanceSliceItsPrimitivesDeclare` (`T97`: a slice the SHAPE declares leaves with it - red without that arm) |
| T32 | two devices end their OWN entry for one shared value, with no shared accounting | `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` (two backends cache one geometry and one program; the host's last reference is dropped on a THIRD thread while both device threads frame, both residency rows read 0 live with their retired counts moved, and both still draw a fresh value afterwards - an entry that holds the value again reddens BOTH devices' rows, because a share anywhere keeps the description alive for every weak handle - §2.25) |
| T33 | a texture revision superseded without being drawn ends at the frame end; the current revision uploads once and reads back | `VkResidencyTest.AnEditNoFrameDrawsLeavesTheSupersededTextureBehindAtOnce` (draw, then `Texture::setImage` bumps `ref()`, then a frame that draws nothing else: the textures row reads 0 live / 0 bytes; the next draw uploads once and reads the new pixel - removing the key comparison reddens both readings - §2.5 / §2.25) |
| T34 | a failed initialization clears its surfaces before the instance, clears the instance's entry points with it, and leaves a re-initializable device | `VkBackendTest.AFailedInitializationReleasesItsSurfacesBeforeTheInstance` (the test door fails the next `initialize()` after the instance and surfaces exist: with surfaces cleared after the instance the loader aborts on `VUID-vkDestroyInstance-instance-00629` / `VUID-vkDestroySurfaceKHR-instance-parameter`; leaving entry points non-null reddens `debugMarkers()` after shutdown in this case and `TheDeviceComesUpAndGoesDownCleanly` - §6.14 / §6.23) |
| T35 | every refusal cause has one episode, and `rearmAll` is the cause-enum walk rather than a hand-kept list | `CoreReportEpisodesTest.EveryCauseHasOneEpisodeAndRearmAllCoversTheWholeSet`, `CoreReportEpisodesTest.WindowCreationAndWindowEpisodesRearmApart` (`test_vk`, device-free: each cause reports once and `rearmAll` ends them all; `rearmCreation` ends only the creation causes) - §2.31 |
| T36 | every image and view is created by the one factory, and a refused allocation leaves no image or slice behind | `ctest -R vk_image_creation` (`scripts/check_vk_image_creation.py`: no `VkImageCreateInfo` / `vkCreateImage` / `VkImageViewCreateInfo` / `vkCreateImageView` outside `ImageResource.hpp`, and the factory still names all four); `VkImageResourceTest.ImageFactoryBindsASliceAndCleansUpARefusedAllocation` (success binds a view and slice; an injected pool refusal returns `MemoryRefused` with null image, invalid slice and zero live allocations) - §2.32 |
| T37 | a multisampled set does not load samples an earlier frame discarded, while a later pass of the same frame still keeps what it drew | `VkMsaaTest.AFirstPassOfAFrameDoesNotLoadSamplesAnEarlierFrameDiscarded` (red frame one, `depthOnly` frame two clears black; reverting `preserve` to `holdsPicture()` turns it red) and `VkMsaaTest.ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew` - §2.7 / P24 |
| T38 | programs and pipelines resolve once per frame head per recipe (including full-screen and refused recipes), not once per command, across distinct chunk geometries | `VkUniformRingTest.AManyDrawsOfOneMaterialShareOneMaterialSlice` (1000 draws: `program_resolutions` / `pipeline_resolutions` deltas 1), `VkUniformRingTest.ManyDistinctChunkGeometriesResolveOneProgramAndPipeline` (64 distinct chunk geometries: the same deltas, plus one material pack and 63 content-set reuses), `VkUniformRingTest.DistinctTopologiesResolveSeparatePipelinesInOneHead` (two topologies resolve two pipelines while sharing one program and material), `VkUniformRingTest.AlternatingVertexLayoutsResolveOnePipelineEachPerHead` (eight commands alternating two layouts resolve two pipelines, not eight), `VkContentDrawTest.AFullscreenRecipeIsMemoizedOncePerHead` (two packets: two programs + one pipeline) and `VkContentDrawTest.AFailedProgramAndPipelineRecipeAreResolvedOncePerHead` (failed program and stage-missing recipe each resolve once per head) - §2.16 |
| T39 | a failed frame rewinds its own written-then-sampled target to `Undefined` | `VkContentDrawTest.AFailedFrameThatSamplesItsOwnTargetLeavesItUndefined` (warm-up, then `Device::refuseNextSubmit`: the written-then-sampled source reads `fresh == true` and every colour/depth layout `Undefined`, and the next frame draws normally; restoring the moved log after the target reset reddens the layout assertions) - §6.17, P17 |
| T40 | each driver's upload batch book survives its frames and is dropped only when the driver closes it | `VkContentImagesTest.ABatchBookIsReusedAcrossFramesAndDroppedByCloseBatch` and `VkResidencyTest.AStreamBatchBookIsReusedAcrossFramesAndDroppedByCloseBatch` (`batch_books` stays one across two completed frames of one batch and becomes two after `closeBatch` and a new batch; erasing the book at `batchCompleted` reddens the second reading) - §2.21 |
| T41 | a refused geometry fill keeps its cause across frames and is a per-head refusal memo | `VkResidencyTest.AFailedRepublishDoesNotLeaveTheGeometryKeyResident` (`remembered_why == refusal` on the next frame and on a second command of the same head, and the second command asks no residency claim) - §2.5 / §2.16 |
| T42 | one vertex-layout recipe feeds both the per-head pipeline memo key and the persistent pipeline key | `VkContentProgramsTest.TheVertexLayoutRecipeCarriesGeometryChannelsAndInstanceColumns` (channel slots then the four instance columns; refilling clears the reusable layout) plus `VkUniformRingTest.AlternatingVertexLayoutsResolveOnePipelineEachPerHead` / `VkVertexInputTest.*` - §2.16 / F5 |
| T43 | a refused full-screen recipe uploads neither frame stand-ins nor declared imported textures | `VkContentDrawTest.AFailedFullscreenRecipeUploadsNoImportsOrStandIns` (a failing fragment program with one imported texture: `uploads.texture_uploads == 0`, `texture_bytes == 0`, one compile-side diagnostic) - §2.16 / F6 |
| T44 | an unparked target table destroys a released record at once instead of leaking its images and slices | `VkContentDrawTest.AnUnparkedTargetTableDestroysAReleasedRecordAtOnce` (the pool's `used_bytes` returns to its pre-build figure after `release` on a table opened with no park seam) - §2.18 / F4 |
| T45 | pipeline memo identity is the target compatibility value, not a target record's address | `VkUniformRingTest.TwoTargetsWithOneShapeShareOnePipelineMemoEntry` (two targets of one shape: one program, one pipeline, one material pack and one set reuse; both targets read the drawn picture) - §2.16 |
| T46 | a full-screen source that cannot record or fills its bindings uploads no imports for them | `VkContentDrawTest.AFullscreenDrawWithoutABuiltSourceUploadsNoImports` (unbuilt source, zero texture uploads) and `VkContentDrawTest.AFullscreenImportTheSourceLeavesNoBindingForUploadsNothing` (four colours + readable depth, zero uploads, one `vk.content.screen_import_skipped`) - §2.16 / F6 |
| T47 | a failed cache-file replacement never removes the path it could not replace | `VkPipelineCacheFileTest.AFailedReplacementLeavesTheExistingPathAlone` (a directory at the cache path survives a refused write, with no temporary file left) - F12 |
| T48 | a descriptor-set cache key names the complete descriptor value, including layout and ring | `VkFrameScratchTest.ASetKeyIncludesTheImageLayout` (same views/samplers with another layout builds a second set and reuses each by its own layout) - F9 |
| T49 | only an attachment with an actual resolve view may drop its sample store | `AttachmentOpsTest.AColourWithoutAResolveViewKeepsItsStore` and `AttachmentOpsTest.ADepthWithoutAResolveViewKeepsItsStore` (per-attachment `DontCare` vs `Store` in the captured rendering info) - §2.7 / F4 |
| T50 | every frame driver, including a borrowed one, measures the timing the device advertises | `VkPassTimingTest.ABorrowedDriverReportsItsOwnFrameTiming` (a driver from `createFrameDriver` reports its two named passes when `GpuTimings` is advertised) - F13 |
| T51 | a persistent target build failure is reported once per episode and re-armed by a successful build | `VkMemoryFailureTest.ARepeatedTargetBuildFailureReportsOncePerEpisode` (two failed ensures, one `vk.target.build_failed`; recovery, then a second failure reports again) - §2.18 / F4 |
| T52 | a target another live target borrows its depth from cannot rebuild without its own attachable depth picture | `VkContentTargetTest.ALenderWithALiveBorrowerCannotBecomeABorrower` (borrowing in turn is refused, one `vk.target.borrow_source_in_use` episode re-arms after the borrower is released, then the lender borrows its source) and `ALiveBorrowerKeepsItsLendersOwnedDepthPicture` (a multisampled unread rebuild that would drop the lent picture is refused, then succeeds after release) - §2.18 / F4 |
| T53 | a batch handle outliving its coordinator is inert and safe to destroy | `VkContentUploadBatchesTest.AHandleClosesItsBatchOnceAndSurvivesAnEarlierDestroyedCoordinator` (a live handle closes its batch once on move/destruction, then a handle whose coordinator was destroyed first reports empty and destroys without touching freed state) - §2.21 |
| T61 | the upload-batch coordinator is the sole batch-id authority; the content units consume the id they are given | `VkContentUploadBatchesTest.AHandleClosesItsBatchOnceAndSurvivesAnEarlierDestroyedCoordinator` (the coordinator's first id is 1 and a second open advances it) and `VkContentImagesTest.TwoTexturesInOneBatchAreBothPendingAndPublished` (an arbitrary id 41 is accepted; `ContentImages` mints no id of its own) - §2.21 / §4.3 |
| T62 | a refused zero-extent target leaves no record and cannot be released | `TargetTableTest.ARefusedZeroExtentTargetLeavesNoRecord` (`ensure` returns null, `lookup` null, `release` false, `peek` unbuilt) - §2.18 |
| T63 | coordinator teardown under the content lock closes every open batch before running quarantined staging cleanup | `VkContentUploadBatchesTest.DestroyUnderTheLockClosesOpenBatchesBeforeQuarantine` (two open batches close once each, cleanup runs last, later handle destruction closes nothing) - §2.21 |
| T127 | a frame or warm-up whose completion fence cannot be acquired settles its batch, rewinds its layouts, gives back a window image and reports its own cause | `VkPrepareUploadTest.AFrameWhoseCompletionFenceFailsPublishesNothingAndTheNextFrameUploadsAgain` (one `vk.frame.fence_failed`, no `did_not_complete`, target fresh/Undefined, next frame re-uploads 2 streams + 1 texture and paints the texel), `VkPrepareUploadTest.APrepareWhoseCompletionFenceFailsReportsAndTheNextFrameUploadsAgain` (warm-up, same refusals, no `prepare.batch_not_run`) and `VkWindowPresentTest.AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents`'s fence arm (`Lost`, `vk.frame.fence_failed`, next frame presents) - §2.21 / §6.17 / P17 |
| T128 | a full-screen source with no picture or too many colours resolves no stand-ins or imports, and its refusal outranks a missing stand-in | `VkContentDrawTest.AFullscreenDrawWithoutABuiltSourceUploadsNoImports` (`memoryStats().allocations` unchanged, zero uploads), `VkDeferredTest.AFullscreenSourceWithMoreColoursThanTheAbiIsRefused` (`allocations` unchanged after a warmed writer frame, `vk.content.screen_source_too_wide` once, no `screen_import_skipped`) and `VkContentDrawTest.ATooWideFullscreenSourceIsRefusedBeforeTheStandInCheck` (direct recorder with null stand-in reports `screen_source_too_wide`) - §2.16 / F6 |
| T129 | a rebuilt session reports its first frame refusal again instead of inheriting the previous session's episode | `VkContentDrawTest.ASessionRestartReportsItsFirstRefusalAgain` (two frames in session one yield one `vk.content.screen_no_source`; after `shutdown()` + `initialize()` the next frame yields the second) - §2.16 / §2.20 |
| T130 | the frame-head growth witness counts only a genuine capacity expansion, including the pass source-slot vector | `VkFrameHeadTest.TheGrowthWitnessCountsOnlyStorageBeyondTheRetainedCapacity` (`beginFrame(4)` counts one reservation; filling four passes inside it adds nothing; a fifth pass adds one) and `VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames` (steady reuse stays flat) - §2.16 / §2.20 |
| T131 | an empty swapchain states no extent instead of a fabricated default | `VkWindowSurfaceTest.AnEmptySwapchainStatesNoExtentInsteadOfAFabricatedDefault` (extent 0x0 before and after destroy) - F3 |
| T132 | reopening a readback staging releases the previous copy before opening the next | `VkMemoryAllocatorTest.ReopeningAReadbackStagingReleasesThePreviousPoolAndBuffer` (used bytes flat, one allocation and one release per reopen) - F11 |
| T133 | retained units own their device-facts snapshot instead of borrowing a pointer, including when opened with a temporary value | `TargetTableTest.TheTableKeepsTheFactsItWasOpenedWith`, `VkContentImagesTest.TheCacheKeepsTheFactsItWasCreatedWith`, `VkMemoryAllocatorTest.ThePoolKeepsTheDeviceFactsItWasOpenedWith` and `VkContentDrawTest.ContentCachesKeepTheFactsTheyWereCreatedWith` (each opens with a temporary `DeviceFacts` and exercises the later answer under ASan) - §2.34 |
| T134 | the window target's presentation state and device binding are one state machine, and a failed move detaches while keeping the device binding | `VkProbeTest.AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain` and `VkWindowPresentTest.AWindowFrameIsDrawnAndPresented` (attach, detach, re-announce, present; `presentationState()` answers Detached / Ready) - §2.34 / F3 |

| T135 | a same-recipe batch packet issues one indirect run and draws the legacy picture | `VkBatchDrawTest.OneIndirectRunDrawsEveryRecordAndMatchesLegacyPixels` and `VkBatchDrawTest.MixedRecipesSplitIntoBatchesAndIndirectRuns` (`RecordingNumbers` batch_runs/indirect_draws/records plus pixel equality; one recipe -> one run, two recipes -> two runs) - §2.35 / F16 |
| T136 | mixed host and built-in recipes keep derived order, and host programs without the batch declarations use the legacy fallback with its own counter | `VkBatchDrawTest.FallbackAndBatchRecipesKeepTheirDerivedOrder` and `VkBatchDrawTest.HostProgramsWithoutTheBatchDeclarationsKeepTheLegacyFallbackPath` (fallback/paint order plus `fallback_draws` counter) - §2.35 |
| T137 | batch staging is retained and grows with frame demand; a batch geometry admission resolves every unique identity and remembers a refusal; the capability requires both indirect features and the record range; reflection reads the batch binding from the vertex SPIR-V | `VkBatchDrawTest.BatchStagingBufferIsReusedAcrossFrames`, `VkResidencyTest.AGeometryBatchAdmitsEveryIdentityAndRemembersARefusedOne`, `ResidencyClaimsTest.AdmitManyAnswersInOrderAndMatchesTheSingleKeyProtocol`, `TargetPolicyTest.BatchedDrawsRequiresBothIndirectFeaturesAndStorageRange`, `VkBatchDrawTest.ReflectionSeesTheBatchDrawRecordsBinding` - §2.35 / F16 |
| T138 | record chunks stay within the device storage range and alignment; a pre-grouped opaque batch list relying on default `TestAndWrite` depth is refused under another policy; a batch compile failure falls back to the legacy program | `VkBatchDeviceFactsTest.BatchRecordChunksFitStorageRangeAndAlignment` (aligned chunk computation, rounded-down non-multiple range, too-small refusal), `VkBatchDrawTest.PreGroupedOpaqueBatchesAreRefusedUnderAnotherDepthPolicy` (`vk.content.batch_depth_policy`, zero batch/fallback/indirect records), `VkBatchDrawTest.ABatchCompileFailureFallsBackToTheLegacyProgram` (legacy pixels and `fallback_draws`) - §2.35 / F16 |
| T139 | a one-record recipe records through the legacy path without batch staging, and distinct-stream batch runs bind their descriptor state once | `VkBatchDrawTest.SingleRecordBatchUsesLegacyRecording` (pixels, zero `batch_runs`/`indirect_draws`/`batch_buffer_bytes`, one `fallback_draws`) and `VkBatchDrawTest.DistinctStreamRunsReuseTheBoundDescriptorState` (four runs, one `descriptor_binds`) - §2.19 / §2.35 / F16 |
| T140 | batch data is written in place when device-local memory is host-writable, otherwise staged with one barrier; packet planning reuses geometry plans and description pointers | `VkBatchDrawTest.BatchBufferIsWrittenInPlaceWhenDeviceMemoryIsHostWritable` (buffers compared against the legacy frame, `batch_buffer_direct` selects whether the copy barrier is expected; `RecordingNumbers::batch_buffer_direct`) - §2.35 / F16 |
| T141 | batch records sharing one geometry resolve its admission answer and head plan once per packet, not per record | `VkBatchDrawTest.BatchRecordsShareOneGeometryResolutionLookup` (32 records of one geometry; `RecordingNumbers::geometry_memo_probes` delta bounded by the unique geometry count) - §2.35 / F16 |

## 9. Status and Evolution

### 9.1 Current status

- Audit items F1 / F2 / F4 / F7 / F8 / F9 / F10 / F12 are landed (F9 / F10 as of the 1.3 floor and `T11`); F5 / F11 / F13 are kept as
  follow-up per §1.3. The 2026-12-29 structural refactor (§2.33) landed the connection/queue/presentation ownership,
  `DeviceFacts`, upload-batch handle, stream/staging arenas, resource tokens, dynamic-state contract, target view tokens
  and `FrameClock`, then completed the residual store/value/workspace extraction: `ProgramStore` / `PipelineStore`,
  `TargetRequest` / `TargetPolicy`, `ColorAttachments` / `DepthAttachment`, `FrameWorkspace` and one
  `ReportEpisodes<FrameCause>` set. Several drivers are entirely landed, with the shape in §2.11 and `graphics-sessions.md`; **today's three TSan
  readings are in `graphics-threading.md` R18.**
- `test_vk` **443 cases / 62 suites** (2026-12-31; excluding `HostWindowReadTest.*` 440 cases / 61 suites, 438 passed / 2 environment skips in the recorded run), `test_graphics` **934 / 94** (2026-12-31, `scripts/measure_graphics_claims.py`). The target map, the shapes and the claims are one
  `TargetTable` (`TargetTableTest`); the frame head has a storage witness, and the light vector is not one copy per pass. The batch path (§2.35 / F16) is landed: recipe/record/run planning, staged batch data, `VineBatchView`/`VineDrawRecords`, dense geometry table + batch admission, and legacy fallback with order preservation.
- **One build lesson**: after a change to an SDK vtable the **dynamic plugin must be rebuilt too** — an old `.so` loads, then fails inside the first virtual call,
  and only a rebuild tells that apart from a regression (backlog `T65`, `ADR-2026-11-23` D5).
- **The validation layer runs here since 2026-11-27** (`vulkan-validationlayers` 1.4.341, installed user-locally under
  `~/.local/share/vulkan`): `validation=on`, `test_vk` 237/237 with the `VK_EXT_debug_utils` case no longer skipping, and
  **0 driver messages** (warning or error) across the suite - which is `R1` / `T5` measured rather than asserted. What it
  found was a FIXTURE defect, not a backend one: `VkShadowTest`'s map passes built their `PassDraw` without
  `PassDraw::program_override_description`, so a depth-only pass drew the content's colour-writing program (23 layer warnings, one
  per draw). The product states the override (`BuiltinPipelineBuilder::buildShadowPass`); the fixture now does too, through one
  helper (`ShadowTest::useDepthProgram`), and the case that collects driver messages asserts none arrive instead of
  tolerating warnings.
- Measured (lavapipe, a real host): 11 passes / 10 draws, steady-state median **8.24 ms**, GPU **7.15–7.74 ms**; the ring + set cache change is −10% (9.03–9.23 →
  8.16–8.30 ms).
- **Host allocations, measured once and kept apart** (2026-11-18, Debug + lavapipe, `operator new` counted for one measurement): the backend's
  `executeFrame` asks for **85 allocations / 10.6 KB per steady frame with one draw packet** and **133 / 12.4 KB with four** - stable frame to frame, so it is churn,
  not growth; that is ≈**16 per further draw packet** and **69 fixed** (mostly small vectors: the pipeline key's channel/binding/attribute lists and the plan's
  per-draw scratch). The recorder's two per-command VERTEX-BIND vectors were removed afterwards (they are the recorder's, allocated once), so the
  per-packet share is now an upper bound - the figure is kept as measured and dated rather than restated without a run. The **whole chain frame** (engine + backend, the demo's deferred path: 10 passes / 10 draws with shadows, sky and HUD) is ≈**1966 allocations /
  ≈2.6 MB per frame** (`VN_BENCH_FRAMES` 8 vs 120 on one build, 2026-11-18). The two numbers answer different questions and are not interchangeable: the smaller one is
  the backend's own recording window, the larger one is what a host's frame costs. GPU-side builds and uploads are **0** in steady state (`VkResidencyTest`), so none
  of this is device memory.

### 9.2 Known gaps / backlog

- **Audit F5 (several frames in flight)**: **decided to keep one frame in flight** (`../decisions/ADR-2026-11-15-vk-keeps-one-frame-in-flight.md`), with the trigger
  conditions written in the ADR (device time under half the wall clock, an artefact shape that must overlap the GPU, or a second backend needing the same semantics).
- **Audit F9 / F10**: LANDED. `vkCmdPipelineBarrier2` (step 1b, `BC-38`) and dynamic rendering (`T11`, `BC-39`) are the only
  spellings now - no `VkRenderPass`, no `VkFramebuffer`, no 1.0 `vkCmdPipelineBarrier` or `vkCmdBeginRenderPass` in the
  backend. The 1.3 floor with the `synchronization2` and `dynamicRendering` features is the device requirement.
- **Backlog `T35` (becoming the default backend)**'s gate (`../decisions/ADR-2026-11-14-vk-becomes-the-default-target.md`): `releaseRenderTarget` really frees the
  attachments, `readDepthImage` and the device-loss report are landed; `releasePass` is a documented default no-op (`RenderDevice.hpp`), and the user page is
  `docs/guides/graphics-backends.md`; the Win32 branch is implemented and its presented pixels are asserted there (`../memory/graphics.md` 2026-11-23: `test_vk`
  174/174, no skips, the window cases reading the compositor); **still missing** are the Wayland answer (T13: serve it, or
  record "a Wayland-only host runs off-screen" and pin it with a case that needs no X - see 1.3) and a performance reading
  the gate accepts.
- **Backlog `T12` / `T13`**: `T12` landed 2026-11-23 (the Win32 pixel read through `PrintWindow`); `T13` is the Wayland
  question - there is no Wayland branch in this backend (`instanceExtensions()` is xcb + xlib on Linux), so what a Wayland-only
  host gets is the off-screen session (1.3), measured 2026-11-28.
- **`T60` (the retirement) landed 2026-11-23**: this backend is the one the retirement leaves in place. The floor is Vulkan 1.3 with `synchronization2` +
  `dynamicRendering`, the pipeline key has no state half, and the backend has no render-pass or framebuffer object left; the retired plugin's codes and the comparison
  documents went with it ([ADR-2026-11-23](../decisions/ADR-2026-11-23-retiring-the-reference-backend.md)).
- **Design findings still open are backlog items**: `T68` - the shader-variant RULE has no SDK owner until a second API family starts; `T69` - the
  descriptor-set cache's ceiling is combinatorial and its trigger is unstated - **landed 2026-12-23**: the capacity is one
  `FrameScratch::create` parameter that sizes the pool and triggers eviction, and a miss at capacity evicts the least-recently-used set not used in the current
  frame (never one the current command buffer already named); the cache lookup is a hash probe (`VkFrameScratchTest.AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame`).
  (`T67`, device-local content streams, landed 2026-12-21: §2.30.) `T17`'s text now
  names the cross-driver stall a cold build causes under the device-wide cache lock (`K5`), and `K4`'s one build-admission vocabulary rides with that batch.

### 9.3 Compatibility / migration

- **SDK**: `DeviceDesc` gains `cache_directory` (it has a default, so the old two-argument aggregate initialisation is unchanged).
- **SDK (W2)**: `DeviceDesc::native_handle` and `WindowPresentTarget::setWindowHandle` / `nativeHandle()` carry a `windowing::NativeWindowHandle` (value + `NativeApi`), so a host states which library owns its window; an aggregate that passed a bare `void*` states the tag once. A `Probe` device no longer creates a window: it asks `windowing::createWindow()` and pumps it at each presenting frame's start (`../design/windowing-design.md` 2.6).
- **Plugin ABI**: only `RenderBackend` / `RenderBackendFactory` face the host; the internal headers (`internal/`) promise no stability.
  `VN_RENDER_BACKEND_ABI_VERSION` is **42u**: the additive batch seam (`DrawBatch.hpp`, `DrawPacket::batches`,
  `DrawListSource::collectDrawBatches`, `Features::Feature::BatchedDraws`, `VineBatchView`) and the root-scoped `Node`
  change-observer subscription moved the SDK record; `scripts/backend_abi_baseline.txt` records the 42u digest.
- **Residency, not ABI**: a host that drops its last reference to a `Buffer` without announcing a release now sees that stream leave
  residency at the next frame end (§2.5), where it previously stayed for the session. Nothing about the API changed, and a host that
  keeps the buffer and calls `releaseContent` sees exactly what it saw before.
- **Cache file**: format version `1`; a mismatched version is refused (no migration, no guessing).
- **Texture uploads are internal**: `ContentImages::viewFor` / `ensureStandIns` and `ContentPlanner::resolveTextures` take
  an optional `BarrierTally*` so a refused upload is observable as a number (§2.23). The headers are `internal/`, which
  promises no stability; nothing a host sees changed, and the sentence a refused staging reports is the one it reported
  before.
- **Codes**: `vk.content.program_stage_missing` and `vk.frame.fence_failed` are new (`74` -> `75` codes). No code was
  renamed or reused: a program whose stage list cannot fill a graphics pipeline keeps its own cause, the pipeline codes
  keep meaning "the driver refused this state", and a frame whose completion fence cannot be acquired names that cause
  instead of a did-not-complete submit.
- **Device requirements**: a Vulkan **1.3** device (step 2 of `T60`'s batch, `ADR-2026-11-23` D4) with the
  `synchronization2` and `dynamicRendering` FEATURES enabled - a 1.3 device that does not offer them is refused with
  `vk.init.device_features_missing`, and an older one with `vk.init.api_version_low` - PLUS
  `VK_EXT_extended_dynamic_state3` with the polygon-mode and colour-blend features (`T54`); a device without that
  extension is refused with `vk.init.dynamic_state_missing`. Multisample depth resolve is one attachment field of dynamic
  rendering (the 1.3 floor guarantees it), and creation feedback is core 1.3, so neither needs an extension or a version
  check any more.
- **Platforms**: Linux/X11 (two surface APIs: xcb for a host's xcb window, Xlib for a `windowing`-created one) and Win32 both have a `WindowSystem` implementation and both are measured with a pixel instrument; a `Probe` device's window comes from `windowing::createWindow()` (the backend creates none). Wayland is **not served** (backlog `T13`): a Wayland-only host gets `UnsupportedSurface` and the session runs off-screen.

## 10. References

### 10.1 Code

- `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/**`: every contract (`Device`, `ContentDraw`, `TargetObjects`, `ContentImages`, `WindowTarget`,
  `MemoryAllocator`, `PipelineCacheFile`, `ReadbackStaging`, `BarrierPlan`, `DynamicRendering`, `StateMapping`, `Handles`).
- `src/plugins/gfx_backend_vk/src/shell/**`: `Plugin`, `BackendFactory`.
- `tests/test_vk/**`: behaviour; `tests/test_vk/FrameRecordTest.cpp`: the five frame-shape facts the retired parity
  suite had no successor for (the other ten already had a `test_vk` case; see `ADR-2026-11-23` D4 step 4).
- `scripts/check_vk_exposure.py`: the exposure-boundary gate.
- `scripts/check_vk_layout_literals.py`: the layout-spelling gate (§2.7, ctest `vk_layout_literals`).
- `scripts/check_vk_bindings.py`: the binding-table gate (§2.26, ctest `vk_bindings`).
- `scripts/check_vk_dynamic_states.py`: the dynamic-state list parity gate (`graphics-rendering.md` 2.8, ctest
  `vk_dynamic_states`: every `vkCmdSet*` the recorder issues is declared by `PipelineBuilder`'s `buildGraphicsPipeline`, and
  every declared state is written).

### 10.2 Documents and ADRs

- `graphics-architecture.md`, `graphics-rendering.md`, `graphics-frame-pipeline.md`, `graphics-content-lifecycle.md`: the SDK's concepts and one frame.
- `../decisions/ADR-2026-11-14-vk-becomes-the-default-target.md`: the gate for becoming the default backend.
- `../decisions/ADR-2026-11-14-prepare-may-submit-transfers.md`: why `prepareFrame` may submit one transfer batch.
- `../decisions/ADR-2026-11-14-sample-count-refused-not-lowered.md`: sample counts are "refused, not lowered".
- `../decisions/ADR-2026-11-10-gpu-residency-pinned-by-content.md`: residency is pinned by content.
- `../decisions/ADR-2026-11-14-vk-becomes-the-default-target.md`: the exposure boundary (V1–V4) and the switch gate.
- `../decisions/ADR-2026-11-23-retiring-the-reference-backend.md`: the seam's promise rule and the retirement's terms
  (which is what makes this backend the only implementation).

### 10.3 External material

- the Vulkan specification: *Memory Allocation* (`bufferImageGranularity`, `maxMemoryAllocationCount`), *Synchronization and Cache Control* (the barrier rules inside
  and outside a render pass), *Pipeline Cache* (`pInitialData` must come from the same implementation), *Pipelines* (`VkPipelineCreationFeedback`).
- the Vulkan Validation Layers' VUID text: this backend's "zero VUIDs" goal is checked against it.
- the Vulkan Memory Allocator's design notes (a reference for "blocks + suballocation + alignment + free lists" only; not taken as a dependency).
