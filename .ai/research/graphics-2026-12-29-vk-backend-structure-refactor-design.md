# vk backend structural refactor — design proposal

> **Status**: draft, non-authoritative — a proposal; the code does not implement it yet.
> **Last verified**: 2026-12-29
> **Scope**: the proposed internal structure and migration of `gfx_backend_vk`: queue/presentation ownership and device synchronization, one `DeviceFacts` value, frame transaction/workspace/clock, target attachment validation, cache recipe/resource identity, program/pipeline separation and content upload-batch ownership, plus the cross-layer large-scene B-rep scaling companions (stream arena/recipes, shared derived geometry caches and line picking, large-assembly tessellation/cache and highlight scaling). It does not change public SDK APIs, plugin ABI, public value-type layouts, the Vulkan 1.3 floor or the one-frame-in-flight contract.
> **Sources**: `src/plugins/gfx_backend_vk/**`, `tests/test_vk/**`, `src/plugins/gfx_backend_vk/src/internal/WindowTarget.cpp`, `WindowSystem.cpp`, `DeviceWindows.cpp`, `DeviceCore.hpp`, `DeviceLifecycle.cpp`, `ReadbackStaging.cpp`, `FrameDriver.cpp`, `TargetTable.cpp`, `TargetObjects.hpp`, `ContentPrograms.cpp`, `ContentPlanner.hpp`, `ContentGeometry.cpp`, `ContentImages.cpp`, `StreamCache.cpp`, `MemoryAllocator.cpp`, `DescriptorSetCache.cpp`, `SamplerCache.hpp`, `FrameScratch.hpp`, `FrameHead.hpp`, `ContentDraw.cpp`, `PipelineBuilder.cpp`, `src/viz/graphics/src/Geometry.cpp`, `SceneBuild.cpp`, `RayIntersection.cpp`, `src/base/brep/src/Tessellation.cpp`, `FaceSanitizer.hpp`, `TopologyMap.cpp`, `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`, `BrepHighlight.hpp`, `scripts/check_vk_*.py`.
> **Backlog**: `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and Background

The backend's behaviour is settled by `vk-backend.md` and the recent review batches, but structural
boundaries still make one fact live in more than one place or cross an ownership line:

- **Presentation and readback cross device synchronization and platform lifetime.** `WindowTarget` owns the
  surface, swapchain, images, depth, semaphores and layout records, and calls `vkDeviceWaitIdle`,
  `vkAcquireNextImageKHR` and `vkQueuePresentKHR` directly. `ReadbackStaging` also issues `vkQueueSubmit` (the
  1.0 call) directly with a raw mutex passed in, while `DeviceCore::submitAndWait` is a third queue path and
  `FrameDriver` reaches into `DeviceWindows::reports()` to mutate window episodes. A host call on a
  `WindowPresentTarget` has no device gate or queue-lock path, while `WindowSystem::Impl::openXcb()` closes and
  reloads a connection that live `VkSurfaceKHR`s still name. These are the open `T125` and `T126` defects plus
  the queue-policy split behind them.
- **Device facts are copied from a report back into enforcement.** The bring-up builds `Capabilities`, then
  `DeviceCore` copies limits back into `ContentCaches` through seven setters (`setLineWidthLimit`,
  `setMaxAnisotropy`, ...), into `TargetTable::Limits` through another view, into `MemoryAllocator` through
  `open` arguments, and keeps feature/sample/timestamp fields beside them. One limit has several homes, and a
  future field can be advertised, enforced and clamped by different numbers.
- **Target build policy is mixed with table/record mutation.** `TargetTable::ensureLocked` builds a request,
  checks limits and borrow facts, mutates the map, runs `planTarget`, builds/resizes attachments and drives
  diagnostic episodes in one long function. `TargetObjects` expresses one depth state through a flag, a weak
  lender edge, a view snapshot and nullable image/view/layout fields, and its colour attachments are parallel
  vectors whose indices must agree.
- **Frame-owned state is distributed across the driver and its obligations across two places.** `FrameDriver`
  owns durable resources (command pool, buffer, fence, scratch, recorder, planner) beside per-frame mutable
  state (`FrameHead`, `FrameRecording`, claims, admissions, layout rewind, barrier tally), timestamp state
  (query pool, sampling cadence, sample buffer, query count) and four loose `ReportOnce` fields; a fifth
  prepare-target episode lives on `DeviceCore` yet is read and re-armed by `FrameDriver`. `executeFrame` and
  `prepareFrame` duplicate the frame-gate/body-gate/reentry preamble around the existing `FrameRun` (in
  different orders), so a frame's obligations are split between local leases and the run guard.
- **Cache identity is duplicated between frame-head memos and persistent caches, and descriptor keys name raw
  handles without resource identity.** `ContentPlanner` declares `PipelineLookupKey` and `PipelineLookupHash`
  beside the persistent `PipelineKey` and `PipelineKeyHash` in `DrawState.hpp`; `ProgramLookupKey` beside
  `ContentPrograms`' private `ProgramKey`. The duplication hides an identity asymmetry: `PipelineLookupKey` has
  `instanced`, while `PipelineKey` does not, although the instance-matrix columns decide the pipeline's vertex
  input rate and geometry-channel split when it is built. `DescriptorSetCache::SetKey` names `VkImageView` /
  `VkSampler` / `VkBuffer` handles only, so a destroyed resource whose Vulkan handle value is recycled can
  collide with a stale cached set. `PipelineBuilder` and `ContentDraw` also spell the dynamic-state list/
  recorder contract in two files, and `ContentBatchId` is minted by `ContentImages` while its lifecycle is
  forwarded by `ContentCaches` into geometry/stream books.
- **Large-scene B-rep cost multiplies by streams, placements, faces and edges.** `StreamCache::upload` creates
  one device-local `VkBuffer` plus one staging `VkBuffer` and records a pre/post barrier pair for every source
  buffer, so an assembly's chunk streams pay object and barrier counts on open; repeated part placements each
  own a backend geometry row and a per-plan vertex-stream vector even when they read the same streams; cloned
  `Geometry` leaves recompute bounds and lazy pick trees per placement; edge picking linearly walks every
  segment of every reached edge chunk; face tessellation sanitizes every face twice and allocates a validity
  vector per face while copying triangulation through a per-face scratch; the default 64-body tessellation
  cache retessellates unrelated bodies on a large assembly edit; and highlight creates one material identity
  per highlighted leaf. These are measured/structural costs, not missing product features.

Audit of the first verbal proposal changed these points that this document records as decisions:

1. `PresentationPort` is **not** a virtual interface. There is one consumer and one implementation; a concrete
   `DeviceQueue` / `PresentationDevice` service owned by `DeviceCore` is enough (`G8`).
2. `FrameDriver` is **not** split into per-phase classes that share mutable frame state. The only splits are
   the independently owned `FrameClock`, the named `FrameWorkspace` and the `FrameTransaction` that owns both
   gate leases and the frame obligations in one RAII value.
3. Cache work is **not** a new recipe layer: it de-duplicates the existing key types, makes one canonical key
   per resource family, encodes vertex input rate in the layout and gives descriptor keys resource generations.
4. `T125` and `T126` are not one bug: one is synchronization ownership, the other is connection lifetime. They
   share a boundary refactor, but each gets its own invariant and witness.
5. The second audit folded further ownership defects into this proposal rather than creating a second plan:
   queue access (including readback), window report mutation, `DeviceFacts`, `FrameTransaction` obligations,
   descriptor resource generations, the dynamic-state contract and content upload batch ownership.
6. Attachment storage cannot be an array-of-structs if `DynamicRendering::PassRole` and full-screen bindings
   keep contiguous zero-copy spans; `ColorAttachments` owns parallel columns with one size invariant instead.
7. The third audit closed the remaining cross-owner mutations and identity gaps in the same proposal:
   `DeviceCore::prepare_target_report` moved to the driver cause set; device extension flags left `DeviceWindows`
   for `DeviceFacts`; `DeviceQueue` became the transient-fence owner and queue-result classifier routing loss
   to `DeviceCore`'s one recorder (refined in item 8); one device-scoped token source prevents cross-owner
   handle-reuse collisions; `Capabilities` is derived from the published facts instead of stored beside them; a
   surface-lost transition invalidates the binding so the same handle can be announced again; and
   `ContentUploadBatches` returns an RAII batch handle for the driver.
8. The fourth, industry-standard audit folded the remaining presentation, loss and lifetime edges into the same
   plan: presentation results are an operation-specific action matrix (acquire, present, chain create and surface
   queries differ for `VK_SUBOPTIMAL_KHR`, `VK_TIMEOUT`, `VK_ERROR_OUT_OF_DATE_KHR`, `VK_ERROR_SURFACE_LOST_KHR`
   and `VK_ERROR_DEVICE_LOST`), an abandoned acquire invalidates its chain, and the target's rebuild obligation is
   an explicit state rather than a bool; `DeviceCore` remains the one session-loss recorder for every used call
   that can return `VK_ERROR_DEVICE_LOST` (including `vkGetQueryPoolResults`) while `DeviceQueue` classifies
   queue/acquire/present outcomes and mints submission sequence/proof; `DeviceFacts` has a guarded publication
   lifetime for concurrent `capabilities()` reads; and a `ContentBatchHandle` borrows its coordinator under a
   stated teardown order.
9. The large-scene B-rep audit folded into the same plan: stream bytes move from one `VkBuffer` per source buffer
   to arena slices and one staging arena per driver/batch with a batched memory barrier (`F9`); repeated
   assembly placements share a complete `GeometryRecipe` and one frame `GeometryPlan` instead of rebuilding
   geometry rows and per-plan vertex-stream vectors per placement (`F10`); shared placements share local bounds
   and lazy triangle/segment BVHs and line picking gets a tolerance-aware lazy segment tree (`F11`); and the
   B-rep side sanitizes each face once with reusable scratch, fills chunk buffers directly, sizes the
   tessellation cache to the assembly, shares view-owned highlight bindings per base material, and tunes chunk
   budgets from the fixed 200k-face/200k-edge benchmark (`F12`). No backend auto-merge, instancing rewrite or
   GPU ID-buffer picking is introduced; placement identity, picking ordinals and the picture stay unchanged.
10. The final bug audit tightened the implementation contracts without changing the structure: the queue-submit
    lock is no longer held across a fence wait, acquire timeout or host report; fence reset/acquire/wait-idle
    ownership and typed surface-query outcomes are explicit; upload outcomes distinguish refused from
    accepted-but-unproven submits and quarantine the latter outside driver lifetime; stream uploads preserve the
    host-visible direct-write path, align from facts and cover multi-block batches with one barrier command;
    `VertexLayoutKey` carries complete binding/attribute state including the grouped instance matrix;
    `DeviceFacts` includes sampled-format and alignment facts; derived/geometry/tessellation caches validate
    source leases and stable revision keys (no recycled-address hits); segment-tree tolerance is evaluated in
    the placement metric; and highlight rebinding preserves full base material state across every scene the
    split view mutates.

### 1.2 Goals

1. Put ownership and lifetime in types: a connection outlives every surface created on it; a frame's mutable
   state exists only for its frame run; a target attachment has one value per attachment.
2. Keep one home per fact: one canonical cache key per recipe, one owner of queue/device synchronization, one
   owner of target validation/refusal.
3. Make invalid states hard to express: no connection lease vs. surface mismatch, no borrowed depth without an
   owned attachable picture, no parallel attachment arrays with independent lengths.
4. Preserve behaviour and hot-path cost: no new allocation, lock, dispatch or hash on a steady frame or a
   passing target `ensure`; the only behaviour changes are the explicitly fixed presentation edges.
5. Land in independently green waves, deleting each replaced path in the same wave.
6. Keep large-scene and B-rep cost proportional to distinct visible streams, changed geometry and actual
   selection, not to face/edge count or repeated-placement multiplication; every gain has a structural counter
   and the fixed large-B-rep benchmark as its witness.

### 1.3 Non-goals

- No new product capability: asynchronous upload/compile (`T17`), SPIR-V input (`T81`), descriptor indexing
  (`T69`), multiple frames in flight, a transfer queue, Wayland or another platform branch.
- No public SDK API or `RenderBackend`/plugin ABI change and no public value-type layout change. Backend work
  stays inside `gfx_backend_vk/internal/`; large-scene companion work stays in internal/private
  `graphics`, `brep` and `BrepStudio` implementation (pimpl/private hooks, existing public signatures).
- No backend automatic geometry/draw merge, no geometry subclass, no GPU ID-buffer picking and no LOD/octree
  layer: those change product identity or the pick/render contract; the large-scene work keeps one placement
  identity and reduces the work around it.
- No `TopologyMap` public record-storage contract change: absolute `ElementSpan::entry` stays the public
  contract, so cache-hit record copies are removed from the lock/duplicated work but not turned into a
  public API break.
- No generic `ContentCache<T>` template, no generic RAII Vulkan handle layer and no `DeviceCore` PImpl split
  (`vk-backend.md` D18, D19, D20).
- No file split by line count and no whole-plugin rename.
- No second implementation kept beside a refactored one after its wave lands.

### 1.4 One-paragraph Conclusion

The refactor keeps the existing behaviour contract and hot-path discipline, and redraws the internal
boundaries: one device queue service owns queue/device synchronization, submission numbering/proof and
queue-result classification, while `DeviceCore` keeps the session's one loss recorder; one immutable
device-facts value under a guarded publication owns limits and derives the capability report; presentation uses
leased platform connections and value-shaped swapchain images with operation-specific outcome actions; frame
execution is one transaction over durable driver resources,
a reusable workspace, an independent clock and one cause-indexed episode set per owner; targets are validated
requests over column-owned attachments; content caches use one complete key per recipe (with device-scoped
resource generation tokens), shared vertex/dynamic-state recipes, separate program/pipeline stores and one
upload-batch owner with a driver-held RAII batch handle. The large-scene B-rep track sits beside that
structure: arena slices and batched upload staging, shared stream recipes and frame geometry plans, shared
per-stream derived bounds/BVH with lazy segment picking, and once-per-face/once-per-change B-rep tessellation,
cache and highlight work. The order is window/queue first, device facts second, content
identity/stores/batches/streams third, target values fourth, the frame transaction fifth, then shared derived
geometry and the large-assembly B-rep path, each with the fixed benchmark and structural counters driving
acceptance.

## 2. Design Points

### 2.1 One queue/device service, presentation ownership and leased platform connections

- **What it is**: `DeviceQueue` is the concrete `DeviceCore`-owned service for every queue/device synchronization
  call and its external-synchronization policy: 1.3 submit, transient submit, fence wait/reset (including the
  transient fence the queue owns), wait-idle, acquire, present and swapchain create/destroy. The queue-submit
  lock guards only the Vulkan queue driver calls (`vkQueueSubmit2`, `vkQueuePresentKHR`) and the submission
  sequence minted immediately before its submit; the blocking fence wait stays outside that lock so two
  drivers' device work still overlaps, and the completion proof, completed-fence reset and loss classification
  run after the wait returns. The shared transient fence is serialized by its own ownership guard, never by
  holding the queue-submit lock across a wait, and is reused only after a proved wait and reset. `acquire` does
  not take the queue-submit lock (Vulkan gives it no queue parameter; the target's frame/body gate serializes
  its semaphore and its finite timeout must not stall other drivers' submits), while `wait-idle` takes the queue
  lock and requires the caller's already-held gate proof rather than re-entering a gate. A failed wait after an
  accepted submit leaves the proof pending; `vkResetFences` failure leaves the fence unusable until recreated
  rather than being silently ignored. `DeviceQueue` classifies those results per operation and routes
  `VK_ERROR_DEVICE_LOST` to `DeviceCore`, which remains the session's one loss recorder for every used Vulkan
  call that can return it (including `FrameClock`'s query-result read and the memory sink). Callers receive an
  operation outcome instead of reinterpreting a `VkResult` or naming the Vulkan call again. `PresentationDevice`
  is its window-facing facet and maps acquire, present, surface-query and chain-create results through the
  operation-specific action matrix (see F2); `ReadbackStaging` uses the transient path and owns no fence or queue
  lock (`DeviceQueue` owns and waits the transient fence on its behalf). `WindowConnection` owns a platform
  library reference and connection where the platform has one (X11; Win32 has no connection), `WindowSurface`
  owns the `VkSurfaceKHR` and a lease of that connection, `Swapchain` owns `SwapchainImage` values, the acquire
  semaphore and the shared depth, and only `PresentationDevice` destroys a swapchain after `DeviceQueue` proves
  wait-idle (or on the lost-device shutdown path). `WindowTarget` is the SDK adapter and typed presentation
  state machine (`Ready`/`NeedsSwapchain`/`SurfaceLost`/`Detached`/`NotAttached`) with no direct queue/device
  call, no `needs_recreate` bool and no device-lost mirror; the raw `WindowDevice` aggregate is retired, so it
  borrows `PresentationDevice` and receives the recording table only through the pass verb, like
  `TargetObjects`; `DeviceWindows` owns policy, the Probe window, target registry and window episodes with no
  mutable `reports()` accessor; `WindowSystem` is the connection factory and the only producer of `WindowSurface`
  values.
- **Why**: `T125` is synchronization ownership, `T126` is connection lifetime, and queue/device policy is split
  across `WindowTarget`, `ReadbackStaging`, `WindowTarget`'s destructor and `DeviceCore`'s wait-idle/fence paths;
  lost-device reports are spelled at four call sites, and a surface-lost transition can leave a binding that
  looks reusable. One concrete queue service, one operation action per presentation result, one session loss
  recorder and one owner per presentation state make these impossible without special-case guards (`G1`, `G4`,
  `G10`, `G14`).
- **Boundary**: `DeviceQueue`/`PresentationDevice` know queue/device operations, their locks, submission
  identity/proof and operation outcomes, not window policy, diagnostics or host reporting. `DeviceCore` owns
  the one loss recorder and the facts publication guard. `WindowSurface` owns the instance child surface, holds
  its connection lease, and returns a typed queue-support query outcome (a `VK_ERROR_SURFACE_LOST_KHR` from the
  support query is not flattened into a boolean refusal); `Swapchain` queries surface capabilities/formats and
  owns chain resources through typed query/create outcomes; `PresentationDevice`, not either value, classifies
  those outcomes and applies the surface-lost/device-lost actions. `WindowTarget` knows presentation state, not
  raw queue/device/surface calls. `WindowConnection` knows the platform library and connection, not Vulkan
  surfaces. `ReadbackStaging` owns its command buffer, buffer and copy mechanics, not synchronization or
  lost-device classification.

### 2.2 A frame is one transaction over durable resources, reusable workspace and an independent clock

- **What it is**: `FrameClock` owns the timestamp query pool, query growth, sampling cadence and frame/pass
  readback. Its query-result read is a non-sync device call whose `VK_ERROR_DEVICE_LOST` routes through
  `DeviceCore`'s one session-loss recorder. `FrameWorkspace` holds the reusable per-frame values (`FrameHead`,
  `FrameRecording`, `TargetTable::Claims`, `FrameAdmissions`, `BarrierTally`, book staging); its storage stays
  in `FrameDriver` and is opened only during a transaction. `FrameTransaction` is the one RAII entry path for
  both frame verbs: it takes the driver frame gate and the device body gate (shared for prepare and off-screen
  record, exclusive for a presenting record), pumps the Probe window only for a presenting record, checks
  device-up/reentry, resolves the presenter, opens the frame token, admissions and workspace, and records the
  `DeviceQueue` submission outcome; it unwinds in reverse. `prepareFrame` resolves a presenter read-only,
  acquires/presents/pumps nothing, and its optional transfer-only submission uses the driver's durable command
  buffer/fence through `DeviceQueue`'s numbered protocol. `FrameDriver` keeps durable per-driver resources and
  orchestration phases; its refusal episodes are
  one `ReportEpisodes<FrameCause>` set (`FrameReentry`, `NoRunnablePass`, `Content`, `LightsDropped`,
  `PrepareForeignTarget`) instead of loose `ReportOnce` fields, including the prepare-target episode that
  `DeviceCore` holds today and `FrameDriver` mutates.
- **Why**: per-frame state must not look like durable driver state; teardown order is a contract, not an
  accident of member order. `executeFrame` and `prepareFrame` currently duplicate gate/body/reentry checks in
  different orders (one resolves the presenter before the run opens, the other after), and one driver episode
  lives on another owner. `FrameClock` is an independent subject with its own failure facts (`G3`, `G14`).
  Keeping phase methods in `FrameDriver` avoids splitting one frame's two writers across collaborators (`G1`,
  `G5`).
- **Boundary**: `FrameWorkspace` never outlives its `FrameTransaction` and is never read by another driver or
  host thread; the transaction owns both gate leases, the mode-specific entry, the frame token close and the
  reverse order. `FrameClock` knows no passes beyond the query count. `FrameDriver` still owns scratch,
  recorder, planner and the device reference.

### 2.3 Target build is request → validation → application over column-owned attachments

- **What it is**: `TargetRequest` is the value extracted from a `RenderTarget`; `TargetPolicy` validates it
  against the immutable `DeviceFacts`, lender facts and the live-borrower question and answers either a plan or
  a `TargetRefusal` (`TargetRefusalCause`, optional limit, no prebuilt sentence). The borrowed state names the
  lender's picture token and is revalidated against the lender's current picture token on every `ensure`; a
  lender that replaces its picture while keeping one is detected by the token difference and rebuilds its
  borrower before the borrower attaches the new image/view or names its layout. `TargetTable` holds the
  map/claims/episodes and applies the plan. `TargetObjects` holds one `ColorAttachments` value — parallel
  picture/sample columns with one size invariant, span views for zero-copy handle spans and a parallel
  view-token column — plus one `DepthAttachment` value (`Owned` or `Borrowed`, never partially-null fields; a
  borrowed edge names the lender's picture token, not a copied view handle).
- **Why**: target invariants are spread over validation branches and record fields. A borrow edge is a
  single-depth graph rule: while a live target borrows from this record, it must own an attachable depth
  picture; a rebuild that would stop lending is refused. Column-owned attachments keep the zero-copy spans
  `DynamicRendering::PassRole` and full-screen source binding require, while removing independent vector
  lengths and partially-null depth combinations. A raw `borrowed_depth_view` snapshot cannot distinguish a
  rebuilt view that recycled its handle from the old one, and a second `TargetTable::Limits` copy beside
  `DeviceFacts` can drift (`G1`, `G4`, `G10`, `G12`).
- **Boundary**: validation is pure over values and never touches live Vulkan handles, locks, reports or the
  map; only `TargetTable` mutates the map and record and only it owns episodes and the diagnostic sink. The
  live-borrower question is answered from the existing `depth_lender` edges under the map lock; no second
  reverse table is kept (`G1`). A passing validation allocates nothing and builds no sentence (`G10`).

### 2.4 One canonical, complete key per cache recipe and resource generation

- **What it is**: one internal value type per identity family, used by both the per-head memo and the
  persistent cache. `PipelineKey` in `DrawState.hpp` becomes the one pipeline recipe key (the duplicate
  `PipelineLookupKey`/`PipelineLookupHash` disappear); `VertexLayoutKey` carries the complete vertex-input
  binding and attribute state (binding index, stride, input rate, attribute location/format/components and byte
  offset), so the four instance-matrix columns sharing one stride-64 binding and its column offsets are part of
  the key and the pipeline builder consumes the key without an out-of-key `instanced` argument; `ProgramKey`
  becomes one shared program key. One device-scoped monotonic source mints a `ResourceToken` for every created view, sampler and
  ring buffer, and resolved values copy the token beside the handle (`TextureView`, `SlotBinding`,
  `ShadowSource`, `FullscreenSource`, target view columns, `FrameScratch`'s ring identity). The descriptor-set
  value key keeps the complete descriptor value and a token array beside every view/sampler/shadow/ring handle,
  so recycled Vulkan handles cannot hit a stale set. The descriptor-set API takes fixed-size `SampledBinding`
  values (handle, token, layout) and builds both its key and the descriptor writes from them. Each key has one
  equality and one hash defined over exactly its fields, and its fields include every input that changes the
  generated Vulkan object.
- **Why**: a cache hit is only safe when the key is the complete identity of the generation, and a memo key that
  is a different type from the persistent key can drift. The reviews found missing fields in descriptor-set and
  pipeline memo keys; the `instanced` asymmetry and raw-handle collision are the next consequences. Per-owner
  token counters are not enough because a view handle recycled between a texture view and a target view would
  carry the same local number, so the token must come from one device-wide source (`G1`, `G4`, `G6`, `G10`).
- **Boundary**: keys contain identity values only; they do not point at target records, caches or mutable
  storage. The `ResourceTokens` source is owned by `DeviceCore` and borrowed by resource owners; tokens are POD
  values minted atomically only when a Vulkan object is created, copied without allocation or lock on the
  steady path, and never retain the resource. `PipelineKey` is shared by the planner and `PipelineStore`, but
  `PipelineStore` alone creates and destroys pipelines.

### 2.5 Program compilation, pipeline creation and the dynamic-state contract have separate owners

- **What it is**: `ProgramStore` compiles program descriptions into `ProgramEntry` values (modules, entry
  points, vertex input locations, program compile refusal) under `ProgramKey`. `PipelineStore` owns
  `PipelineKey` → `PipelineHandle` and `PipelineRefusal`, the `VkPipelineCache`, the descriptor/pipeline
  layouts and creation feedback. `DynamicStateContract` is one internal declaration shared by
  `PipelineBuilder` (the `VkPipelineDynamicStateCreateInfo` list) and `ContentDraw` (the recorder's state
  table), so the declared set and the written set are two uses of one source. `ContentPrograms` coordinates the
  stores under one lock proof and one retirement seam, and destroys pipelines before program modules.
- **Why**: a program is a value, not a verdict, and a pipeline refusal belongs to a recipe, not to the shader
  text: a compile failure must not make a valid program unusable for another recipe and a pipeline failure must
  never mutate the program entry. The pipeline's declared dynamic states and the recorder's state commands
  currently agree only by a comment; one shared contract makes a new item fail to compile until both sides
  cover it (`G1`, `G5`, `G6`, `G12`).
- **Boundary**: sharing remains at `ContentCaches` (`ContentLock` and `ContentRetirement`); the stores are not
  generic cache templates and do not duplicate the lock or park seam. `ProgramStore` never creates graphics
  pipelines; `PipelineStore` never compiles shaders; `DynamicStateContract` states Vulkan dynamic-state
  mappings only, not host policy.

### 2.6 A refusal is a typed cause reported through one episode path per owner

- **What it is**: each refusal family has a cause enum and one exhaustive code/category/severity table (the
  target and window families follow `ContentRefusalCause`'s shape). A refusal value carries the cause, limit and
  subject facts; its sentence is built only when the owning episode reports it. A condition's episode re-arms
  where the condition ends. An episode has one owning unit; another unit asks it to report or re-arm through a
  method, never through a mutable episode set or a field owned by a different unit.
- **Why**: refusal sites currently spell code literals, message construction and episode checks separately;
  adding a cause must fail to compile until the table names its code and message. Lazy sentence construction
  keeps a repeated refusal on a hot path free, and one owner per episode prevents one driver or subsystem from
  silently consuming another's re-arm (`G4`, `G11`, `G12`).
- **Boundary**: each owner (`TargetTable`, `DeviceWindows`, `ContentPlanner`/store, `FrameDriver`) owns its
  episodes and its cause table; there is no global diagnostics framework or virtual report abstraction.

### 2.7 One immutable `DeviceFacts` value feeds capabilities, enforcement and caches

- **What it is**: `DeviceFacts` is assembled once per session from the loader, instance, chosen physical device
  and the exact feature/extension set the logical device enables. It carries the enabled instance/device
  extensions (including surface and swapchain availability), feature bits, every reported limit, the
  sample-count intersection, depth-resolve/creation-feedback/mirror-clamp answers, timestamp policy, memory
  properties/ceilings/granularity, uniform alignment, buildable colour formats, the sampled/texture format
  feature masks used by image uploads and sampler creation, the buffer-copy and vertex/index-binding alignment
  facts used by stream uploads, and the cache-key identity.
  Pre-device probe values stay local to `SessionOpen`; the finished immutable value is published whole under
  `DeviceCore`'s facts-publication guard only after the logical device exists. Units borrow a const view of it
  for their session state and clear the view before it is released. `Capabilities` is not stored beside it:
  `DeviceCore::capabilities()` reads the published facts under that guard and derives the whole report from
  them plus `DeviceWindows::presenting()`, so a host read concurrent with shutdown sees either complete session
  facts or the closed state, never partial or freed state. `close()` clears unit borrows first, then clears the
  facts under the guard. `DeviceWindows` keeps no surface/swapchain extension flags or setter; `TargetPolicy`
  reads the facts directly rather than a second `TargetTable::Limits` copy. A named test knob remains local to
  the owner it overrides (`limitSamplerCountForTest` becomes an explicit owner-local override, not a production
  setter).
- **Why**: one limit can currently be advertised in `Capabilities`, enforced in `TargetTable::Limits`, clamped
  in a `ContentCaches` setter and read again in `MemoryAllocator`; even device extension flags live in the
  window half and are written by bring-up. Adding a limit requires edits in several places and can report a
  number another owner does not enforce. One immutable value, one publication point and a derived report make
  "reported equals enforced" structural (`G1`, `G4`, `G10`, `G14`).
- **Boundary**: `DeviceFacts` holds facts only, not policy: target validation, sampler clamping, memory
  placement and pipeline creation stay with their units. `DeviceWindows::presenting` is runtime state and is
  not part of the immutable facts; presentation capability is merged when `Capabilities` is answered. The
  facts value carries no live device handles and no policy switches.

### 2.8 One content upload batch owner

- **What it is**: `ContentUploadBatches` is owned by `ContentCaches` and owns the monotonic `ContentBatchId`,
  each driver's batch lifetime (`open`, `hasPending`, `finish`, `close`) and the fan-out of one batch verdict
  to the upload participants (`ContentImages` and the stream/geometry pair). The verdict distinguishes
  `Completed`, `Refused` (the queue accepted nothing) and `Unproven` (the queue accepted the submit but its
  fence wait did not prove completion); `abandon` is the pre-submit path and `Unproven` is a separate result,
  because staging ranges of an unproven accepted submit may still be read by the GPU. `open` returns a
  move-only `ContentBatchHandle`; the driver holds it beside its scratch, so destroying the scratch closes the
  batch and abandons pending work without a manual call to remember. Participants keep their own pending
  entries, staging buffers and publication rules; they no longer mint a shared ID or carry a parallel
  batch-lifecycle API. Staging storage that an unproven accepted submit may still read is owned (or quarantined)
  by the coordinator/device, not by the driver handle, so driver or scratch destruction cannot free it; only a
  completed proof returns it to reuse, and device teardown is the final release point. `ContentCaches::endFrame`
  finishes the batch through this coordinator and then runs the ownership sweeps in their stated order. The
  handle borrows its coordinator (it never owns or extends `ContentCaches`), `close` is idempotent, and device
  teardown destroys every driver/scratch/handle before closing the caches/coordinator.
- **Why**: `ContentBatchId` is a driver-level identity shared by the image and stream caches but minted by
  `ContentImages`; `ContentCaches` forwards four lifecycle verbs to both units by hand. Adding a third upload
  kind edits every switch and can leave one unit's book unclosed; a raw id held in a frame driver can also be
  forgotten on a failed scratch creation. One owner and one RAII handle make publication/abandon a single
  outcome while each unit still owns what it publishes (`G1`, `G6`, `G10`).
- **Boundary**: the coordinator knows no image, stream, staging buffer, retirement seam or entry rule; it
  forwards a batch verdict and owns only ID/lifetime bookkeeping. Participants keep their own entry maps and
  publication rules; batch operations are driver lifecycle events, not per-draw work, and no virtual call is
  added to the recording path.

### 2.9 Large-source streams are arena-allocated, batch-uploaded and shared by stream shape

- **What it is**: `StreamCache` owns a device-local `StreamArena` whose `VkBuffer` blocks hold many streams as
  `StreamSlice { buffer, offset, size }`; `StreamEntry` owns a slice, not a `VkBuffer`. Each stream upload
  writes directly into the slice when its `MemoryPurpose::Stream` memory is host-visible/coherent (integrated or
  ReBAR keeps today's no-copy path); otherwise the batch reserves a range in a device-owned host-visible
  coherent staging arena, writes bytes there and records one `vkCmdCopyBuffer` per stream with
  source/destination offsets. Every frame-head copy in a batch is made visible to vertex and index input by one
  batch barrier command after the copies; when the batch spans several arena blocks that command carries one
  buffer-memory-barrier entry per touched block (or one global barrier), so no block is missed. `ContentCaches`
  records the barrier in `finishFrameHeadUploads` at the end of `resolveFrameHead` in both `executeFrame` and
  `prepareFrame`, before any draw is recorded, so a warm-up's copies are visible to the following frame as well
  as to its own. A `GeometryRecipe` keyed by the complete stream shape (channels, component widths/bindings,
  `StreamKey`s and slices, primitive index slices) is shared by every placement whose streams are identical;
  `FrameHead` resolves one `GeometryPlan` per recipe per frame and `DrawPlan` carries its index plus the
  per-draw facts, not a private copy of the vertex-stream vector. Bindings carry arena slice offsets,
  including the index bind offset.
- **Why**: a large B-rep assembly has many chunk streams; one `VkBuffer` plus one staging `VkBuffer` and two
  barriers per source buffer makes first-frame upload scale with streams in driver objects and barrier calls,
  and repeated part placements duplicate geometry rows and plan vectors even though the streams are one upload.
  The arena and staging belt are the standard mesh-stream shape (few buffers, offsets per draw, one transfer
  barrier per batch), and recipe/frame-plan sharing removes the placement multiplier from the backend's
  per-frame cost (`G1`, `G6`, `G10`, `G14`).
- **Boundary**: `StreamArena` owns buffer blocks and slice reuse, not source identity, residency or upload
  policy; `StreamCache` still owns `(Buffer, revision)` keys, pending/complete/abandon and retirement;
  `ContentGeometry` owns the recipe shape and `FrameHead` owns only frame-plan sharing. Staging ranges and
  blocks of an unproven accepted submit live in the coordinator/device quarantine until device teardown, not
  in the driver handle; slices (including pending slices discarded on abandon/release) return to the arena
  only after the same completion proof that guards retirement, and source bytes stay immutable per key. Every
  slice and bind offset is aligned from `DeviceFacts` for its copy and vertex/index purposes.

### 2.10 Derived geometry state is shared per immutable stream, and edge picking has a lazy segment tree

- **What it is**: the graphics internal `DerivedStreamCache` (owned behind the scene publisher's pimpl) keys
  local bounds, lazy triangle BVHs and lazy segment BVHs by the exact stream identity: a non-reused buffer
  identity (or validated source lease) plus buffer revision, slice/offset/count/components, primitive
  topology/index slice and geometry revision. An entry is valid only while its source lease is alive and its
  revision/identity still matches, so a recycled `Buffer` address with a reset revision cannot hit old
  geometry state. Scene traversal/bake/pick queries consult the shared cache through an internal scene context
  (or a private non-ABI hook) so cloned placements of one model entry share one local-bounds scan and one lazy
  triangle/segment tree; public `Geometry::localBounds`/`bvh` behavior and layout stay unchanged for direct
  callers. The scene cache builds only on first need, never a whole-model tree at open. Line primitives above
  the lazy threshold use a tolerance-aware segment BVH query whose conservative node test is evaluated in the
  placement's metric (conformal scale converts the world tolerance at the node's farthest ray distance into
  local units; non-conformal placements fall back to the exact world-space walk or an equally conservative
  world-space node test), never rejects a true hit, and keeps the exact segment distance test for the hit and
  ordinal. `BrepHighlight` keeps one view-owned highlight `MaterialBinding` per complete base source material
  binding (including instance overrides and base revision) rather than one `MaterialInstance` per highlighted
  leaf; the binding clones the base shading state before applying the highlight override.
- **Why**: `sceneFromModel` shares buffers across placements but each cloned `Geometry` owns its bounds cache
  and lazy tree; a repeated assembly scans bounds and builds identical trees once per placement (`T123`), and
  an edge click currently walks every segment of every reached edge chunk (hundreds of thousands of segment
  tests for a 200k-edge model). Sharing immutable derived state and lazily indexing segments keeps picking
  logarithmic in segments without changing hit semantics; sharing the highlight binding keeps material
  entries and ring slices bounded by base materials instead of selected placements (`G1`, `G10`, `G11`).
- **Boundary**: the generic cache holds geometry-derived values only, has no B-rep vocabulary and no
  process-global state; invalid keys/lapsed source leases/edits drop entries, and nothing is built at open. The
  segment tree is a picker cache, not content; the exact hit and ordinal remain the contract. Highlight
  bindings remain view-private and keyed by the complete base binding (identity/revision/override state),
  preserving the base material's shading/culling/alpha and per-view isolation; the view mutates its highlight
  batches across both the face scene and the split edge scene when both exist, so no partial highlight
  publication is visible.

### 2.11 Large-assembly B-rep open, edit and highlight work is proportional to changed elements

- **What it is**: face triangulation is sanitized once per face after the mesher (the fill pass trusts the
  sanitized triangulation under the same body lock), the sanitizer's `valid` scratch is reused per extraction
  task, and chunk fill writes positions, indices and normals directly into pre-sized chunk arrays at their
  `FacePlacement` offsets instead of copying through a per-face intermediate block. `BrepDocument` sizes its
  `TessellationCache` to the installed assembly's body count within a measured record budget and keys entries
  by stable `(part, body id)` plus revision/options, replacing that body's superseded revision and purging
  entries with obsolete options instead of adding a second key beside them, so one body's edit or an option
  change cannot evict and retessellate unrelated bodies beyond the fixed 64 default; cache lookup takes only a
  shared immutable entry under the cache mutex and copies records outside it. `AssemblyTopology::matchesModel` checks body
  membership through a membership table rather than a linear `std::find` per element. The
  `kFaceChunkTriangleBudget` / `kEdgeChunkSegmentBudget` constants remain internal policy and are chosen from
  the fixed 200k-face/200k-edge benchmark sweep (locality, culling, BVH/line-pick cost and draw count), not
  from an unmeasured default. Highlight application brackets its material rebinding in every scene edit batch
  the view owns that the highlight mutates (face scene and split edge scene together) so one publication
  follows the whole selection change rather than exposing a half-rebound picture.
- **Why**: `sanitizeFaceTriangulation` allocates a per-face validity vector and runs a full surface check in
  both the sizing and the fill pass; `extractFaceInto` copies every face's triangulation into scratch and then
  into the chunk; the default 64-body cache evicts most of a large assembly on every edit; and highlight
  creates one material identity per selected leaf. These multiply the open/edit/select cost of a large B-rep
  without changing its picture (`G1`, `G10`, `G11`).
- **Boundary**: `brep` still owns tessellation/extraction/cache policy; `BrepStudio` still owns document
  history and view-owned highlighting; `models`, `graphics` and the backend learn no B-rep vocabulary. Chunk
  budgets are internal policy values, never public ABI; `TopologyMap` absolute-entry contract stays; cache
  records are copied explicitly where the contract requires absolute entries, never aliased through a public
  layout change.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Connection lease, surface and swapchain values | platform lifetime cannot be cut under a surface; one value per swapchain image; explicit rebuild state; surface loss invalidates the binding | landed |
| F2 | Device queue service and presentation | every queue/device synchronization operation takes the device locks, mints submission proof, maps per-operation outcomes and routes device loss to the one session recorder | landed |
| F3 | Frame transaction, workspace and clock | both gate leases, mode-specific entry and per-frame obligations share one transaction; timestamp ownership is independent and a query read's device loss reaches the session recorder | partial: `FrameRun` transaction, `FrameClock`, moved foreign-target episode; workspace/episode set pending (T129) |
| F4 | Target request, validation and attachment values | validation/refusal is one value path over `DeviceFacts`; attachments and depth ownership are value-shaped | partial: target view tokens and borrowed-token revalidation landed; value wrappers/TargetPolicy pending (T127) |
| F5 | Canonical cache recipe keys | memo and persistent caches share one complete key, vertex input rate and atomically minted device-scoped resource generations | landed |
| F6 | Program and pipeline stores | compile/refusal/lifetime separated from pipeline creation/caching and one dynamic-state contract | partial: `DynamicStateContract` landed, pipeline release order already pipelines-before-modules; store split pending (T128) |
| F7 | One device facts value | capabilities, enforcement and caches read one guarded immutable facts value published whole | landed |
| F8 | One content upload batch owner | batch ID, three-valued outcome, quarantine and close are owned once across image/stream upload books through a borrowing RAII handle | landed |
| F9 | Stream arena and batched upload | streams are arena slices; direct-write path preserved on host-visible memory; one device-owned staging arena per batch with one barrier command covering all touched blocks; no per-stream `VkBuffer`/staging buffer | landed |
| F10 | Shared stream recipe and frame geometry plan | repeated placements share one complete geometry recipe and one frame geometry plan; recipe source leases/revisions are validated; no per-placement plan vectors | landed |
| F11 | Shared derived geometry caches and edge pick | local bounds and lazy triangle/segment BVHs are shared per validated stream identity; highlight binds per complete base material; line picking is tree-accelerated in the placement metric and lazy | landed |
| F12 | Large-assembly B-rep open/edit and highlight | one face sanitize and direct chunk fill; stable body-revision cache sized to the assembly; linear validation; measured chunk budgets; batched highlight publication across face/edge scenes | landed (chunk budgets unchanged pending benchmark) |

### 3.1.1 F1 Connection lease, surface and swapchain values

- **Behaviour**: a `WindowConnection` cannot be closed or unloaded while any `WindowSurface` holds its lease. A
  dead X11 connection is replaced on the next surface creation; old connections remain alive for their live
  surfaces and are destroyed when the last lease drops. Win32 has no platform connection (the HWND is
  host-owned), so `WindowSurface` holds no connection lease there; the native-window-before-surface order is
  still enforced by `DeviceWindows`. A `Swapchain` owns its `SwapchainImage` values (image, view, layout,
  per-image render-finished semaphore), the acquire semaphore and the shared depth attachment; its create
  path has one cleanup on failure, and only `PresentationDevice` destroys it after `DeviceQueue` proves
  wait-idle (or on the lost-device shutdown path). `WindowSurface` returns a typed queue-support query outcome
  and `Swapchain` returns typed surface-capability/format/chain-create outcomes; `PresentationDevice` maps all
  of them, so a surface-lost query result is never flattened into "this window cannot present". Destroy order
  is swapchain, then surface, then connection lease/window. `WindowTarget` uses a typed presentation state
  (`Ready`/`NeedsSwapchain`/`SurfaceLost`/`Detached`/`NotAttached`) with no boolean combinations and no
  device-lost mirror; `NeedsSwapchain` means a surface is bound and a fresh chain is owed before the next
  acquire (after `Suboptimal`, `OutOfDate`, an unknown presentation failure, a failed build or an abandoned
  acquire). A surface-lost transition drops the surface/swapchain binding; acquire on that target refuses until
  a handle is announced, and a later announcement of the same handle creates a fresh surface instead of being
  refused by handle equality; a frame whose requested window loses its surface answers `PresentOutcome::Lost`
  so the host re-attaches instead of seeing a silent skip. An abandoned acquire invalidates its chain because
  the acquire semaphore may remain signaled; the next acquire destroys the old chain after idle rather than
  reusing it.
- **Constraints**: `C1`, `C5`, `C6`; no new platform dependency and no macOS window branch.
- **Requirements**: `R1`, `R2`, `R3`.
- **Acceptance**: `T1`, `T2`, `T3`.
- **Caveats**: `P1`, `P2`, `P20`, `P21`.

### 3.1.2 F2 Device queue service and presentation

- **Behaviour**: `DeviceQueue` is the only code that issues `vkQueueSubmit2` (the 1.0 `vkQueueSubmit` form is
  deleted), fence wait/reset, `vkDeviceWaitIdle`, `vkAcquireNextImageKHR`, `vkQueuePresentKHR` and swapchain
  create/destroy; it owns the queue-submit lock, a single transient fence for readback/transient work (with its
  own ownership guard, so only one transient user may wait on it), the host/frame gate entry policy, and the
  submission protocol. The queue-submit lock is held for the driver call only (`vkQueueSubmit2` and
  `vkQueuePresentKHR`), and the submission sequence is minted inside it; the blocking fence wait runs outside
  that lock, after which `DeviceQueue` reports completion proof, resets a completed fence and classifies loss.
  A failed wait after an accepted submit leaves proof pending; a failed fence reset leaves the fence unusable
  and refuses its reuse until recreated. `vkAcquireNextImageKHR` does not hold the queue-submit lock across its
  finite wait (it has no queue parameter; the target's frame/body gate serializes its semaphore), and
  `vkDeviceWaitIdle` takes the queue lock only with the caller's already-held gate proof, never re-entering a
  gate. Every submission, including transient/readback work, follows the numbered protocol; the transient
  fence is never reused before a proved wait and reset. `DeviceCore` remains the session's one loss recorder:
  every used Vulkan call that can return `VK_ERROR_DEVICE_LOST` (queue submit/wait, wait-idle, acquire/present,
  swapchain create, surface query, query result read, memory allocation) routes that result there; no unit
  keeps its own loss mirror or turns it into an ordinary refusal or timing gap. `PresentationDevice` exposes
  acquire, present, swapchain create/destroy and wait-idle to `WindowTarget`; `Swapchain` owns typed
  surface-capability/format queries and `WindowSurface` owns the surface lifetime and typed queue-support
  query; both return outcomes to `PresentationDevice` instead of flattening surface loss. Presentation results
  are classified per operation and mapped to actions, not flattened into one transition:
  - acquire `Success` yields an image and proceeds; `Suboptimal` yields a valid image, proceeds with the frame
    and marks the chain `NeedsSwapchain` after present; `Timeout` leaves the chain and semaphore intact and
    skips the frame; `OutOfDate` yields no image and triggers a bounded rebuild before retrying acquire;
    `SurfaceLost` drops the surface/chain binding into `SurfaceLost` and yields `PresentOutcome::Lost` for that
    frame; `DeviceLost` ends the session, never rebuilds and yields `PresentOutcome::Lost`; any other failure is
    reported and marks `NeedsSwapchain` because the acquire semaphore is not known reusable.
  - present `Success`/`Suboptimal` count as presented (`PresentOutcome::Presented`), the latter marking
    `NeedsSwapchain`; `OutOfDate` leaves the frame unpresented, marks `NeedsSwapchain` and answers
    `PresentOutcome::Outdated`; `SurfaceLost` drops the binding and answers `PresentOutcome::Lost`; `DeviceLost`
    ends the session and answers `PresentOutcome::Lost`; any other failure marks `NeedsSwapchain` and answers
    `PresentOutcome::Lost`.
  - surface query `SurfaceLost` drops the binding (a chain query failure is not a generic build refusal);
    `DeviceLost` ends the session; other refusals leave the target in `NeedsSwapchain` for a later retry.
  - chain create `SurfaceLost` drops the binding, `DeviceLost` ends the session, and other refusals leave the
    target in `NeedsSwapchain` for a later retry; an abandoned acquire marks the chain `NeedsSwapchain`.
  `PresentationDevice` destroys a chain only after `DeviceQueue` proves wait-idle, or on the lost-device
  shutdown path; a refused wait-idle leaves the chain owned and not destroyed until a later proof or teardown.
  `ReadbackStaging` submits through the transient path and owns no fence or mutex of its own; `DeviceQueue`
  owns and waits the transient fence for it. `DeviceWindows` owns and mutates all window report episodes;
  `FrameDriver` reports/re-arms through its methods, never through a mutable `reports()` accessor.
  `WindowTarget` stores no device-lost flag.
- **Constraints**: `C2`, `C5`, `C7`; `C4` for refusal construction.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T3`, `T8`.
- **Caveats**: `P3`, `P4`, `P21`, `P22`, `P29`.

### 3.1.3 F3 Frame transaction, workspace and clock

- **Behaviour**: `FrameDriver` retains only durable resources and orchestration verbs. `FrameClock` owns
  timestamp pool creation/growth, sampling cadence and readback; its query-result read routes
  `VK_ERROR_DEVICE_LOST` to `DeviceCore`'s one recorder instead of treating it as "no timing".
  `FrameWorkspace` holds reusable per-frame values while its storage remains on the driver. `FrameTransaction`
  is the one RAII entry path for both verbs: it acquires the driver frame gate and device body gate (shared for
  prepare and off-screen record, exclusive for a presenting record), performs the mode-specific
  pump/presenter resolution and state/reentry checks once, opens the token, admissions, head/recording and
  claims, records the `DeviceQueue` submission outcome, and unwinds in reverse. The transaction hands the upload
  coordinator the three-valued verdict (`Completed`, `Refused`, `Unproven`) rather than a boolean, so staging of
  an accepted-but-unproven submit enters quarantine instead of being freed with a refused submit.
  `prepareFrame` never acquires,
  presents or pumps and resolves a presenter read-only; its optional transfer-only submission uses the driver's
  durable command buffer/fence through `DeviceQueue`'s numbered protocol. The driver's refusal episodes are one
  `ReportEpisodes<FrameCause>` set, including `PrepareForeignTarget` moved off `DeviceCore`; per-target claim
  conflicts keep one bounded table cleared at the frame's clean end.
- **Constraints**: `C2`, `C3`, `C5`; `C4` is not weakened by moving fields.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T4`, `T8`.
- **Caveats**: `P5`, `P6`, `P19`, `P22`.

### 3.1.4 F4 Target request, validation and attachment values

- **Behaviour**: `TargetRequest` is extracted once per `ensure` using the existing reusable scratch storage;
  `TargetPolicy` validates it against the immutable `DeviceFacts` and answers a plan or a lazy `TargetRefusal`;
  `TargetTable` applies it and reports through the episode path. `TargetObjects` holds one `ColorAttachments`
  value owning the parallel picture/sample columns with a single size invariant, zero-copy span accessors and
  a parallel view-token column, plus one `DepthAttachment` (`Owned` or `Borrowed`) value whose borrowed state
  names the lender's weak edge and last-seen picture token. Every `ensure` compares that token with the
  lender's current picture token; a lender that rebuilt its depth picture while still owning one forces the
  borrower to rebuild before it can attach or record the lender's layout. The live-borrower rule is checked
  only when a rebuild would stop the target lending its own depth picture.
- **Constraints**: `C3`, `C4`, `C7`, `C8`.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T5`, `T8`.
- **Caveats**: `P7`, `P8`, `P13`.

### 3.1.5 F5 Canonical cache recipe keys

- **Behaviour**: `PipelineKey` is the single pipeline recipe key used by the frame-head memo and
  `PipelineStore`; `VertexLayoutKey` carries the complete vertex-input state (binding index, stride, input
  rate, attribute location/format/components and byte offset), so the four instance-matrix columns sharing one
  stride-64 binding and its column offsets are encoded in the key itself and `PipelineStore`'s builder derives
  every `VkVertexInputBindingDescription`/`VkVertexInputAttributeDescription` from the key with no separate
  `instanced` boolean. `ProgramKey` is shared by the planner memo and `ProgramStore`. One device-scoped
  monotonic `ResourceTokens` source mints non-zero tokens atomically (no frame-path lock) for every view,
  sampler and ring buffer; resolved values carry the token beside the handle, and the descriptor-set value key
  covers views, samplers, layouts, ring buffer, shadow pair and the token for each identity. No cache key is
  satisfied by a raw handle value alone; a recycled Vulkan handle carries a new token. The key audit table
  records these fields.
- **Constraints**: `C1`, `C3`, `C7`; `C8` keeps the work to real identity, not a new framework.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T6`, `T8`.
- **Caveats**: `P9`, `P10`, `P14`.

### 3.1.6 F6 Program and pipeline stores

- **Behaviour**: `ProgramStore` owns program compilation, compiled modules/entries, program compile refusals
  and program release. `PipelineStore` owns pipeline handles, pipeline cache, layouts, creation feedback,
  pipeline refusals and the program→pipeline release index. A compiled program and a pipeline refusal are
  separate values; a compile refusal does not poison another recipe and a pipeline failure never mutates the
  program entry. Pipeline creation reads the full `VertexLayoutKey` from `PipelineKey` (including the
  instance-matrix binding grouping) and takes no out-of-key `instanced` flag that could disagree with the key.
  A shared `DynamicStateContract` declares the pipeline's dynamic-state list and the recorder's state
  fields/commands from one table. `ContentPrograms` coordinates the stores under one `ContentLock` proof and
  one retirement seam, destroying pipelines before program modules.
- **Constraints**: `C1`, `C3`, `C5`, `C7`; `C8` rejects a generic cache template.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T7`, `T8`.
- **Caveats**: `P11`, `P12`, `P15`.

### 3.1.7 F7 One device facts value

- **Behaviour**: `SessionOpen` builds one `DeviceFacts` value from the loader, instance, physical device and
  the exact feature/extension set the logical device enables: enabled surface/swapchain extensions, feature
  bits, sample-count intersection, depth-resolve/creation-feedback/mirror-clamp answers, timestamp policy,
  memory properties/ceilings/granularity, uniform alignment, buildable colour formats, the sampled/texture
  format feature masks used by image uploads and sampler creation, the buffer-copy and vertex/index binding
  alignment facts used by stream uploads, target/texture/sampler/line-width limits and the cache key identity.
  `ContentImages` reads the format masks from `DeviceFacts` instead of querying the physical device during
  uploads, and `StreamCache` derives its slice/range alignments from the same facts. Pre-device surface and
  swapchain flags remain local to `SessionOpen` until the published facts replace them. It is published whole
  under `DeviceCore`'s facts-publication
  guard after the logical device exists; `DeviceCore::capabilities()` reads it under that guard and derives its
  report from the facts plus `DeviceWindows::presenting()`, with no second stored capabilities struct. A
  concurrent host read during shutdown sees complete session facts or the closed state, never partial/freed
  state. `MemoryAllocator`, `ContentCaches`, `TargetTable`/`TargetPolicy`, `FrameDriver`/`FrameScratch` and the
  pipeline-cache file borrow the facts for their session state and clear the borrow before facts release;
  `close()` clears the unit borrows first, then the facts under the guard. The post-create
  `ContentCaches::set*` limit propagation, the
  `DeviceWindows` surface/swapchain flags and setter, and the scattered `DeviceCore` limit fields are deleted;
  `TargetTable::Limits` is removed in favour of reading facts directly. Named test knobs stay on their owning
  unit as explicit overrides and are never reported as device capabilities.
- **Constraints**: `C1`, `C2`, `C3`, `C4`, `C5`, `C7`, `C8`, `C9`.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T9`, `T8`.
- **Caveats**: `P16`, `P18`.

### 3.1.8 F8 One content upload batch owner

- **Behaviour**: `ContentUploadBatches` (owned by `ContentCaches`) mints `ContentBatchId`, tracks each
  driver's batch from `open` to `close`, answers `hasPending`, and fans each batch verdict
  (`Completed`/`Refused`/`Unproven`) or pre-submit `abandon` to all registered upload participants exactly
  once. `Completed` proves GPU work and releases staging for reuse; `Refused` means the queue admitted
  nothing and is also safe to free; `Unproven` means the queue accepted the submit but its wait did not prove
  completion, so staging blocks/ranges remain quarantined under the coordinator/device and are never reallocated
  or destroyed with the driver handle. `open` returns a move-only `ContentBatchHandle` held by `FrameDriver`
  beside its scratch; destroying the handle closes the batch and abandons unsubmitted pending work, but moves
  any `Unproven` staging ownership to the quarantine first. The image cache and the stream/geometry side keep
  their pending entry maps, staging-buffer ledgers and publication rules, but no longer mint a shared id or own
  a parallel lifecycle path. The handle borrows its coordinator and never outlives `ContentCaches`; `close` is
  idempotent, and device teardown destroys every driver/scratch/handle before closing the caches. Adding an
  upload kind is one registration; `ContentCaches::endFrame` calls `finish` then the ownership sweeps in order.
- **Constraints**: `C1`, `C3`, `C5`, `C7`, `C8`.
- **Requirements**: `R1`, `R2`, `R3`, `R6`.
- **Acceptance**: `T1`, `T10`, `T8`.
- **Caveats**: `P17`, `P30`.

### 3.1.9 F9 Stream arena and batched upload

- **Behaviour**: `StreamCache` owns a device-local `StreamArena` of `VkBuffer` blocks created with vertex,
  index and transfer usage and backed by `MemoryPurpose::Stream` slices of the device pool. Every uploaded
  stream is a `StreamSlice { buffer, offset, size, block }` suballocated from one block with copy and
  vertex/index bind offsets aligned from `DeviceFacts`; `StreamEntry` holds that slice instead of a `VkBuffer`.
  When the stream memory itself is host-visible/coherent (integrated/ReBAR) `upload` maps the slice and writes
  bytes directly, preserving today's zero-copy/no-barrier path; otherwise the batch reserves a range in a
  device-owned host-visible coherent staging arena, copies bytes there, and records one `vkCmdCopyBuffer` from
  that range to the device-local slice. Every frame-head copy in a batch is made visible to vertex and index
  input by one batch barrier command after the copies (one buffer-memory-barrier entry per touched arena block,
  or one global memory barrier), not a pre/post barrier pair per stream; `ContentCaches` records that barrier
  in `finishFrameHeadUploads` at the end of `resolveFrameHead` in both `executeFrame` and `prepareFrame`, before
  any pass records a draw, so a warm-up's copies are covered for the following frame as well. Index plans
  carry the slice's base offset as well as `first_index`; vertex plans carry their existing channel offset plus
  the slice base. Released slices return to the arena only after the same completion proof that retires their
  `StreamEntry`, including pending slices discarded on release/abandon; a staging range is reused only after
  the batch's `Completed`/`Refused` verdict, while `Unproven` staging stays quarantined until device teardown.
  Blocks live until device close (destroyed after idle), so a stream never owns a block. Counters expose arena
  blocks/slices, staging blocks, copies and copy barriers; `stream_builds`/`stream_bytes` keep their existing
  meaning.
- **Constraints**: `C1`, `C3`, `C5`, `C10`, `C11`.
- **Requirements**: `R1`, `R2`, `R3`, `R6`, `R7`.
- **Acceptance**: `T1`, `T11`, `T12`.
- **Caveats**: `P23`, `P30`.

### 3.1.10 F10 Shared stream recipe and frame geometry plan

- **Behaviour**: `ContentGeometry` separates a geometry identity row (`ContentRef` source lease, refusal and
  failure state) from an immutable `GeometryRecipe` keyed by `GeometryRecipeKey`, the complete stream shape:
  channel order/location/component count and format, each channel's `StreamKey` and slice offset/count, and
  each primitive's index `StreamKey`, slice and topology/count. Every recipe lookup validates that its named
  `StreamEntry` source leases are alive and revisions/identities still match (a raw `StreamKey` address/revision
  hit is not enough after buffer reuse), and the recipe invalidates on observer withdrawal or stale source
  without mutating a row another frame borrowed. All placements whose streams are identical share one recipe
  and its uploaded stream shares; a buffer revision, slice or shape change is a new key and a new recipe.
  `FrameHead` owns a per-frame `GeometryPlan` table keyed by recipe identity (lifetime identity, not only its
  key value so a new recipe after invalidation cannot reuse an old plan); `planCommand` resolves the recipe
  once per frame, and each `DrawPlan` stores a plan index plus its per-command material/state/pipeline/instance
  facts instead of copying a `vertex_streams` vector. The frame plan borrows the recipe through `FrameAdmissions`;
  releasing one geometry ref still drops that ref's row and withdraws its named buffers through `StreamCache`
  as today, so other placements sharing those buffers become holes and re-upload from any remaining live
  reader instead of reading freed bytes. Counters separate geometry rows, recipe builds/reuses and frame-plan
  builds/reuses.
- **Constraints**: `C1`, `C3`, `C5`, `C8`, `C10`.
- **Requirements**: `R1`, `R2`, `R3`, `R6`, `R7`.
- **Acceptance**: `T1`, `T6`, `T11`, `T12`.
- **Caveats**: `P24`.

### 3.1.11 F11 Shared derived geometry caches and edge pick

- **Behaviour**: a graphics-internal `DerivedStreamCache` behind the scene publisher's pimpl holds immutable
  derived values keyed by exact stream identity: a non-reused buffer identity/source lease plus revision,
  slice/offset/count/components, primitive topology/index slice and geometry revision. Entries are validated
  against the live source lease/revision on lookup, so recycled addresses with restarted revisions cannot hit
  stale bounds or trees. `sceneFromModel` computes local bounds once per model entry and seeds the scene-owned
  cache; scene traversal, bounds bake and scene picks consult the cache through an internal scene context (or a
  private non-ABI hook), so N placements of one chunk scan bounds once and build one tree before sharing it
  while public `Geometry` layout/signatures remain unchanged. Triangle and line pickers consult the cache for
  scene picks, keep the lazy-until-ray-reaches-bounds rule, and never build a whole-model tree at open. Line
  primitives at or above the lazy threshold use a segment BVH whose conservative node query is evaluated with
  the placement metric (conformal scale converts the world tolerance at the node's farthest distance into local
  units; non-conformal placements fall back to exact world-space walking or an equally conservative world-space
  node test), so it cannot reject a true hit; the exact segment distance test still selects the hit and
  reports the same segment ordinal. `BrepHighlight` caches one view-owned highlight `MaterialBinding` per
  complete base source material binding (asset or instance identity, revision and override state), shared by
  every highlighted leaf of that base material in that view; the binding clones the base shading/culling/alpha
  state before overriding highlight values. Highlight rebindings are bracketed in every scene edit batch the
  view owns that the pass mutates — both the face scene and the split edge scene when both exist — so one
  publication follows the whole selection change.
- **Constraints**: `C1`, `C3`, `C10`, `C11`.
- **Requirements**: `R1`, `R3`, `R4`, `R7`.
- **Acceptance**: `T1`, `T11`, `T12`.
- **Caveats**: `P25`, `P27`, `P31`, `P32`.

### 3.1.12 F12 Large-assembly B-rep open/edit and highlight

- **Behaviour**: `sanitizeFaceTriangulation` runs once per face after the mesher in the chunk path (the fill
  pass trusts the sanitized face under the body lock; the direct mesh path still sanitizes once) and reuses a
  per-task validity scratch vector instead of allocating one per face. Face chunk fill writes positions,
  indices and normals directly into the pre-sized chunk arrays at each `FacePlacement` offset; only normal
  accumulation/validity scratch remains, and the planning pass's face bounds are reused. A planned/actual
  node/triangle count mismatch in direct fill fails that body's extraction instead of leaving zero-filled
  triangles in a chunk. `BrepDocument` sizes its `TessellationCache` to the installed assembly's body count
  within a measured record budget and keys entries by stable `(part, body id)` plus revision/options, replacing
  that body's superseded revision and purging obsolete-options entries instead of adding a second key beside
  them, so one body's edit or an option change does not evict and retessellate unrelated bodies beyond the
  fixed 64 cache entry default; cache lookup takes a shared immutable entry under the cache mutex and copies
  records outside it. `AssemblyTopology`
  validation checks body membership in O(1) per record instead of scanning the body's entry list. Chunk budgets
  remain internal policy values and are selected from the fixed 200,000-face + 200,000-edge benchmark sweep
  (open, upload, frame, cull, pick and memory Pareto), with the chosen numbers recorded in the design doc and
  tests asserting behavior/locality witnesses rather than the old constants. Highlight material sharing from
  F11 and one publication per highlight change across every scene the view mutates (face and split edge)
  complete the product path.
- **Constraints**: `C1`, `C10`, `C11`.
- **Requirements**: `R1`, `R3`, `R4`, `R7`.
- **Acceptance**: `T1`, `T11`, `T12`.
- **Caveats**: `P26`, `P28`, `P33`.

## 4. Public Interface

### 4.1 Internal headers (proposed)

| Interface | Contract | Notes |
|---|---|---|
| `WindowConnection` / `WindowSurface` | a surface holds the connection lease wherever the platform has one (X11); Win32 has no connection; surface creation/destruction is the only consumer of a connection handle; queue-support query returns a typed outcome rather than a bool | full contract in target headers; not exposed in `shell/`; surface loss from either query or create reaches `PresentationDevice` |
| `Swapchain` / `SwapchainImage` | owns chain resources, the acquire semaphore, depth, and per-image layout/view/present-semaphore values; no direct queue calls; returns typed surface-query/create outcomes; explicit destroy only after `PresentationDevice` proves wait-idle (or on the lost-device shutdown path) | rebuilt wholesale on resize/out-of-date; one cleanup path on failed build; a refused wait-idle keeps the chain owned; destroyed before its surface |
| `DeviceQueue` / `PresentationDevice` | concrete device service for all queue/device synchronization calls and swapchain create/destroy (1.3 and transient submit, queue-owned transient fence, wait-idle, acquire, present, readback boundary); owns lock policy, submission sequence/proof, fence evidence and per-operation outcome actions; routes `VK_ERROR_DEVICE_LOST` to `DeviceCore`, the one session-loss recorder | one implementation owned by `DeviceCore`; queue-submit lock is held for driver calls only and fence waits run outside it; acquire is not queued under that lock; transient fence has its own ownership guard; `WindowTarget`, `ReadbackStaging` and `FrameDriver` never call queue entry points, mint submission numbers, wait/reset fences or record loss; `PresentationDevice` owns the acquire/present/query/create action matrix and public `PresentOutcome` mapping |
| `WindowTarget` | SDK `WindowPresentTarget` adapter and typed presentation state (`Ready`/`NeedsSwapchain`/`SurfaceLost`/`Detached`/`NotAttached`) | borrows `PresentationDevice`, not a raw queue/device aggregate; no `needs_recreate` bool and no device-lost mirror; `DeviceWindows` owns window report episodes |
| `FrameClock` | timestamp query pool, sampling cadence, growth and readback; query-result `VK_ERROR_DEVICE_LOST` goes to `DeviceCore` | independent of pass recording |
| `FrameWorkspace` / `FrameTransaction` | workspace is per-frame state with storage on the driver; transaction is the one entry for both verbs, owning gates (shared for prepare/off-screen, exclusive for presenting record), mode-specific setup, token, head/recording/claims/admissions, submission outcome and order | no separate gate/body/reentry/presenter preamble in the frame verbs; prepare's transfer submission goes through `DeviceQueue` |
| `FrameCause` / `ReportEpisodes<FrameCause>` | driver-wide refusal episodes indexed by cause instead of loose flags; includes `PrepareForeignTarget` moved off `DeviceCore` | per-target claim conflicts stay a bounded separate table |
| `TargetRequest` / `TargetRefusalCause` / `TargetPolicy` | pure request and validation values reading `DeviceFacts`; no live Vulkan handles, locks, reports or map mutation | refusal sentence is lazy, built only on report; no `TargetTable::Limits` copy |
| `TargetObjects` | `ColorAttachments` (parallel picture/sample columns with one size invariant, span views and view tokens) + `DepthAttachment` (`Owned`/`Borrowed` by lender picture token) | plain resource record with explicit build/destroy helpers |
| `VertexLayoutKey` / `PipelineKey` / `ProgramKey` | one canonical key per identity family; complete vertex-input binding/attribute state (binding, stride, input rate, location/format/components, byte offset) in the layout; value equality/hash over all generated-resource inputs | shared by planner memo and persistent store; pipeline builder derives Vulkan binding/attribute state from the key with no out-of-key `instanced` argument |
| `ResourceTokens` / `ResourceToken` / descriptor-set value key | one device-scoped, atomic monotonic minter; tokens travel beside handles in resolved values and descriptor keys; keys never rely on raw handles alone | minted only on object creation; no frame-path lock; descriptor cache holds no resource share |
| `SampledBinding` / descriptor-set value key | resolved view/sampler/layout plus token values used both to build the key and to write descriptors | fixed-size values; no per-frame allocation |
| `DynamicStateContract` | one declaration of pipeline dynamic states and recorder state commands, with exhaustive use at both sites | shared by `PipelineBuilder` and `ContentDraw` |
| `ProgramStore` / `PipelineStore` | separate compilation and pipeline creation/lifetime owners; program compile refusals and pipeline refusals are separate values | coordinated by `ContentPrograms` under the existing lock proof |
| `DeviceFacts` | immutable per-session extensions/features/limits/memory/timestamp/cache-key facts plus sampled/texture format feature masks and buffer-copy/vertex-index binding alignment facts; published whole under `DeviceCore`'s facts guard after the logical device exists; `Capabilities` derives on call under that guard, not stored beside it | one value borrowed by session-scoped units until cleared before facts release; concurrent host reads never see partial/freed facts; no post-create limit setters, flags or policy; pre-device surface/swapchain flags stay local to `SessionOpen` |
| `ContentUploadBatches` / `ContentBatchHandle` | one owner of `ContentBatchId`, open/close/finish/abandon/hasPending across upload participants; finish carries `Completed`/`Refused`/`Unproven`; `open` returns a move-only RAII handle that borrows the coordinator | participants keep entry maps, staging and publication rules; `Unproven` staging is quarantined by the coordinator/device beyond driver-handle teardown; handle closes before coordinator teardown; `close` idempotent |
| `StreamArena` / `StreamSlice` / `StreamBatch` staging | device-local stream blocks sliced per stream with device-valid copy/bind alignment; direct map/write for host-visible stream memory, otherwise one device-owned host-visible staging arena and one batch barrier command covering every touched block; slice reuse only after retirement proof | no per-stream `VkBuffer`/per-stream staging `VkBuffer`; direct-write fast path preserved on integrated/ReBAR; `Unproven` staging quarantined; counters for blocks, slices, staging, copies and barriers |
| `GeometryRecipeKey` / `GeometryRecipe` / `GeometryRefRow` / `FrameHead::GeometryPlan` | complete stream-shape key (channel order/location/components/format, stream keys and slices, primitive index slices/topology/count) shared across placements; entry validates source leases/revisions; per-`ContentRef` row keeps release/refusal semantics; one frame geometry plan per recipe lifetime | `DrawPlan` holds a plan index, not a vertex-stream vector; recipe invalidation is copy-on-write; stale/recycled-address key misses |
| `DerivedStreamCache` / segment BVH (graphics internal) | shared local bounds and lazy triangle/segment trees keyed by validated source lease plus revision/slice/topology/primitive/geometry revision, owned behind the scene publisher; scene traversal/pick consults it through an internal context or private non-ABI hook; placement-metric tolerance-aware segment query with exact hit test | no public SDK API/layout change; no eager whole-model tree; non-conformal placement stays exact; line hits/ordinals unchanged |
| `TessellationCache` / `BrepHighlight` (companion internal) | document-sized cache capacity within a record budget keyed by stable `(part, body id)` plus revision/options (superseded revision/options replaced), shared-entry lookup with record copy outside the lock, single face sanitize, direct chunk fill, shared per-base-material highlight binding cloning base shading | existing public signatures unchanged; highlight edits batched on every scene the view mutates; chunk budgets measured internal policy |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** No public SDK API, plugin ABI, public header, public value-type layout or `shell/` surface changes.
  Backend work stays inside `gfx_backend_vk/internal/`; large-scene companion work stays in private
  `graphics`/`brep`/`BrepStudio` implementation (an internal private hook may be added behind an unchanged
  public signature/layout, never a new public field, method or exported symbol).
- **C2** Keep the Vulkan 1.3 floor, the one-frame-in-flight contract and the frame execution semantics of
  `vk-backend.md` §2.3/§2.4.
- **C3** Steady-frame and passing-`ensure` paths add no allocation, lock acquisition or extra driver call;
  reusable storage keeps its capacity across frames.
- **C4** A diagnostic sentence is built only when its episode reports; a suppressed or repeated refusal builds
  no string and does no table lookup beyond the episode gate.
- **C5** Lock order and ownership remain: frame gate (host vs frame), queue-submit lock, content lock, target
  map lock, timeline lock, facts publication guard and report lock keep their stated contracts; no implicit
  nested lock is introduced. The queue-submit lock is held for Vulkan queue calls only (never across a blocking
  fence wait, an acquire timeout or a host sink callback); transient-fence ownership is a separate guard, and
  wait-idle never re-enters a gate the caller already holds.
- **C6** Platform isolation stays: Win32/X11 code remains behind the connection/surface layer; no new library
  dependency; no Wayland branch is added.
- **C7** Every refusal cause has a stable diagnostic code in `scripts/diagnostic_codes.txt` and one exhaustive
  cause-to-code/category/severity mapping; the existing diagnostic gates stay green.
- **C8** New abstractions must own a distinct lifetime or question; no generic cache/RAII/diagnostics framework
  is added for symmetry.
- **C9** Device facts and reported capability limits are immutable for a session; the number reported to the
  host is the number enforced by every owner. `Capabilities` is derived under the facts guard from the
  published facts, not kept as a second value; close clears unit borrows before facts. Only explicitly named,
  owner-local test overrides may change an enforced number.
- **C10** Large-scene per-frame and per-pick cost scales with distinct visible stream recipes, triggered
  work and selected elements, not with placement count, face/edge count or face triangulation count; every
  optimization carries a structural counter witness (arena blocks/slices/copies/barriers, recipe/plan
  builds/reuses, bounds scans, tree builds, segment tests, material bindings, sanitize calls).
- **C11** Large-scene changes preserve pictures, pick hits/ordinals, selection/highlight behavior and public
  contracts; chunk budgets and thresholds are measured values recorded with the fixed-machine benchmark and
  the environment, never guessed constants.

### 5.2 Requirements (R#)

- **R1** Each wave preserves externally observable behaviour except the explicitly repaired `T125`/`T126`
  presentation edges; characterization tests exist before migration.
- **R2** Each wave is independently landable: new boundary first, callers migrated, old path deleted in the
  same wave; no permanent dual path.
- **R3** Every invariant has a witness: a pure unit test where the type is device-free and a device case where
  behaviour depends on Vulkan state; the witness fails if the old duplicate/unsafe path returns.
- **R4** Update `.ai/design/vk-backend.md`, memory/research records and all static gates in the same change;
  this proposal stays non-normative until its waves land.
- **R5** Internal headers may change layout and signatures; `check_backend_abi.py`, `check_export_annotations.py`
  and the public-doc gates must report no new finding.
- **R6** Before and after each wave record/check the steady-frame witnesses (`set_builds`, `ring_builds`,
  barrier dependencies, frame-head storage grows, target/hot-path allocations); no regression is accepted.
- **R7** A fixed 200,000-face + 200,000-edge B-rep fixture and a repeated-assembly placement fixture are run
  before/after the large-scene waves: stream arena/staging/barrier counts, recipe/plan reuse, bounds scans,
  BVH/segment builds and segment tests, highlight material bindings, open/edit/cache hits and pick latency
  must show the measured gain with identical pictures and hit ordinals; whole-model pick trees remain lazy.

### 5.3 Invariants (N#)

- **N1** Where the platform has a connection (X11), a `WindowSurface` holds its lease for its whole life; a
  connection is never disconnected or unloaded while any surface lease exists, and each connection owns its
  own library reference. Reconnect creates a new connection and never mutates or closes the old one under its
  surfaces, and a swapchain is destroyed before its surface, which releases its lease before the native window
  or connection. Win32 has no connection object: a surface is owned by its target and ordered before the native
  window.
- **N2** Every queue/device synchronization call (`vkQueueSubmit2`, transient/readback submit, fence
  wait/reset, `vkDeviceWaitIdle`, `vkAcquireNextImageKHR`, `vkQueuePresentKHR`) and swapchain create/destroy is
  issued by `DeviceQueue` under the device's lock policy; `PresentationDevice` is its window facet. `DeviceQueue`
  mints the submission sequence inside the queue-submit lock but waits the fence outside it, so two drivers'
  device work overlaps; it records completion proof for completed or refused submissions, and a failed wait after
  an accepted submit leaves proof pending. The transient fence has its own serialization guard (not the
  queue-submit lock), is waited outside the queue lock, and is never reused before a proved wait/reset; a failed
  reset leaves it unusable until recreated. Acquire does not hold the queue-submit lock across its timeout, and
  wait-idle takes the queue lock only with the caller's gate proof instead of re-entering a gate. Every
  submission, including the transient/readback path, uses that numbered protocol. `DeviceCore::noteDeviceLost` is
  the only session-loss recorder for every used device call that can return `VK_ERROR_DEVICE_LOST`
  (queue/wait-idle/wait-fence, acquire/present, swapchain create, surface queries, query-result read, memory
  sink); no unit keeps a `device_lost` mirror or turns loss into an ordinary refusal/timing gap. `WindowTarget`,
  `FrameDriver`, `DeviceWindows`, `Swapchain`, `ReadbackStaging` and `FrameClock` contain no direct
  queue/device-sync call, no fence wait/reset, no raw queue lock parameter and no submission sequence mint; the
  1.0 `vkQueueSubmit` form is deleted. Surface-query outcomes from `WindowSurface`/`Swapchain` are typed and
  mapped by `PresentationDevice`; `ReadbackStaging` owns no fence. A swapchain is destroyed only after
  `DeviceQueue` proves wait-idle (or on the lost-device shutdown path), and a refused wait-idle leaves the chain
  owned until a later proof or teardown.
- **N3** Presentation outcomes are operation-specific actions (see F2), not one transition: acquire
  `Timeout` skips with chain and semaphore intact; acquire/present `Suboptimal` still presents the frame and
  marks `NeedsSwapchain`; acquire `OutOfDate` rebuilds with a bounded retry and present `OutOfDate` leaves the
  frame unpresented (`PresentOutcome::Outdated`) with a rebuild owed; `SurfaceLost` (including from a surface
  support/capability/format query or chain create) drops the surface/swapchain binding into `SurfaceLost`,
  where acquire refuses until a handle is announced and the same handle may be announced again, and a frame
  whose requested window hits surface loss answers `PresentOutcome::Lost`; `DeviceLost` ends the session,
  never asks for a swapchain rebuild and answers `PresentOutcome::Lost`; any other acquire/present failure
  marks `NeedsSwapchain`. An abandoned acquire invalidates its chain instead of reusing a possibly signaled
  acquire semaphore. A surface query result is never flattened into a boolean window refusal. The rebuild
  obligation is the target's `NeedsSwapchain` state, not a `needs_recreate` bool; `WindowTarget` keeps no loss
  mirror.
  `DeviceWindows` is the sole owner/mutator of window report episodes; `FrameDriver` reports and re-arms
  through its methods, never through a mutable reports accessor.
- **N4** A `FrameWorkspace` exists only during its `FrameTransaction`; workspace storage remains on the
  driver and is opened by the transaction. The transaction is the one entry for both verbs: it owns both gate
  leases (shared for prepare and off-screen record, exclusive for a presenting record), the mode-specific
  pump/presenter entry, device-up/reentry checks, the frame token, admissions, head/recording, claims, the
  submission outcome and reverse teardown (claims → head/recording shares → admissions → closed books → token);
  `FrameClock` is the sole owner of timestamp pool, sample buffer and query count. `prepareFrame` acquires,
  presents and pumps nothing and its optional transfer-only submit uses the driver's command buffer/fence
  through `DeviceQueue`'s numbered protocol. The transaction delivers `Completed`/`Refused`/`Unproven` to the
  upload coordinator so unproven accepted staging is quarantined. `executeFrame` and `prepareFrame` have no
  separate gate/body/reentry/presenter preamble outside it.
- **N5** A built target has one `DepthAttachment` state: `Owned` with its image/view/layout/resolve picture, or
  `Borrowed` with a weak lender edge and the lender picture's token; every `ensure` compares that token with the
  lender's current picture token and rebuilds the borrower when the lender replaced its picture, even while the
  lender still owns one. A live borrow edge names a target that owns an attachable depth picture, and a target
  with a live borrower cannot rebuild into a state without one. `ColorAttachments` owns the parallel columns
  under one size invariant, exposes zero-copy handle span views and carries a parallel view-token column. Each
  `SwapchainImage` is one value with its image/view/layout/present semaphore; `Swapchain` owns the acquire
  semaphore, depth and one failure cleanup path; only `PresentationDevice` destroys it after wait-idle.
- **N6** A cache key contains exactly the inputs that change the generated resource and nothing else. The
  frame-head memo key and the persistent key for one resource are the same type, equality and hash; adding a
  build input changes the key and its audit-table row together. `VertexLayoutKey` carries the complete vertex
  input binding/attribute state (binding index, stride, input rate, location/format/components, byte offset),
  and pipeline creation derives Vulkan vertex input from the key alone, including the grouped stride-64
  instance matrix binding, with no side `instanced` flag. One device-scoped atomic `ResourceTokens` source
  mints non-zero tokens on object creation without adding a frame-path lock; resolved values carry tokens
  beside every view/sampler/shadow/ring handle and descriptor-set keys include all of them, so a recycled
  Vulkan handle never collides with a stale set even across owner types.
- **N7** A compiled program and a pipeline refusal are separate values: a program compile refusal does not make
  a valid program unusable for another recipe, and a pipeline failure never mutates the program entry. A
  program release destroys its pipelines before the program modules. The pipeline's declared dynamic states and
  the recorder's state commands come from one `DynamicStateContract` table.
- **N8** Every refusal family's cause enum has an exhaustive code/category/severity/message mapping; an episode
  re-arms where its condition ends, and no refusal path builds a sentence before the episode check. Every
  episode has one owning unit; a cross-unit report goes through an owner method, never a mutable episode
  reference or another unit's field. Frame-wide driver episodes (including `PrepareForeignTarget`) use one
  `ReportEpisodes<FrameCause>` set rather than loose flags.
- **N9** One immutable `DeviceFacts` value per session is the only home of enabled extensions/features,
  limits, memory properties/ceilings, timestamp policy, uniform alignment, buildable colour formats, sampled
  texture format masks, buffer-copy/binding alignment facts and cache-key identity. It is published whole under `DeviceCore`'s facts guard only after the logical device exists;
  `Capabilities` is derived from it under that guard and enforcement reads the same value. Concurrent host
  reads during shutdown see complete facts or the closed state, never partial/freed state. Units borrow a
  session-scoped const view and clear it before facts release, and close clears unit borrows before facts; no
  unit receives a post-create limit setter, stores extension flags, keeps `TargetTable::Limits` or keeps a
  second production copy.
- **N10** `ContentUploadBatches` is the sole owner of `ContentBatchId` and batch lifetime. Opening returns a
  move-only `ContentBatchHandle` that borrows the coordinator; its destruction closes the batch and abandons
  unsubmitted pending work, `close` is idempotent, and teardown destroys every driver/scratch/handle before
  closing the caches/coordinator. Every upload participant sees the same `Completed`/`Refused`/`Unproven` (or
  pre-submit abandon) outcome once; a `Refused` or completed batch leaves no pending participant book, while
  `Unproven` staging ownership moves to the coordinator/device quarantine and survives driver-handle teardown
  until proof or device teardown. Participants alone own entry/staging/publication rules.
- **N11** Uploaded streams live as slices of `StreamArena` blocks and, when not directly host-writable, are
  staged in one device-owned host-visible arena per batch; there is no per-stream `VkBuffer`, per-stream staging
  `VkBuffer` or per-stream barrier pair. Host-visible stream memory keeps the direct map/write path (no staging
  copy or barrier). A slice (including a discarded pending slice) is reused only after its stream's
  completion/retirement proof, a staging range only after its batch's `Completed`/`Refused` verdict, and one
  batch barrier command after all head copies carries one buffer-memory-barrier entry per touched arena block
  (or one global barrier), in both recorded frames and warm-up submit buffers, making those bytes visible to
  vertex/index input. `Unproven` staging stays quarantined past driver teardown. Vertex and index binds carry
  the slice base offset with alignment derived from `DeviceFacts`.
- **N12** A `GeometryRecipe` is immutable and shared only under a complete `GeometryRecipeKey` (all channels,
  component widths/formats, `StreamKey`s, slices and primitive index slices/topology/count); every recipe lookup
  validates its source leases/stream revisions so a recycled address/revision cannot hit stale bytes; a
  `GeometryRefRow` keeps per-`ContentRef` source, release and refusal semantics. A frame resolves each recipe once into one `GeometryPlan`; a
  `DrawPlan` references that plan rather than copying its stream vector. Invalidation is copy-on-write; old
  recipes borrowed by an in-flight frame remain alive; releasing one ref drops that geometry row and follows
  the existing buffer withdrawal/hole-repair contract for every other reader of the named buffers.
- **N13** Derived local bounds and lazy triangle/segment BVHs are shared per exact immutable stream identity
  (validated live source lease plus revision/slice/components/topology/primitive and geometry revision) behind
  the scene publisher, consulted by scene traversal/bake/pick through an internal context or private non-ABI
  hook with public `Geometry` layout/signatures unchanged, invalidated by any key change or lapsed source lease,
  and never built as a whole-model tree at open. Segment-tree traversal is conservative under the pick
  tolerance in the placement's metric (conformal local conversion; non-conformal exact world fallback or
  conservative world-space test), and the exact segment test decides the hit and ordinal. Highlight
  `MaterialBinding`s are view-private and shared per complete base source material binding (identity, revision,
  override state), clone the base shading/culling/alpha before overriding, and are published in an edit batch
  covering every scene the highlight mutates; no B-rep vocabulary enters the generic cache.
- **N14** Each meshed face is sanitized once per tessellation body with a reusable validity scratch (the
  direct mesh path sanitizes once), and chunk fill writes directly at its placement offsets without a per-face
  intermediate block copy, failing the body on a planned/actual count mismatch instead of leaving zero-filled
  triangles. `BrepDocument` sizes the tessellation cache from the assembly's body count within a measured record
  budget and keys entries by stable `(part, body id)` plus revision/options, replacing superseded revision and
  obsolete-options entries rather than evicting unrelated bodies; cache lookup takes a shared immutable entry
  and copies records outside the cache mutex; validation is linear. Highlight publication batches all scenes
  the view mutates. Chunk budgets are internal measured policy; `TopologyMap` absolute-entry and public
  API/ABI layouts do not change.

## 6. Caveats and Traps

### 6.1 P1 Re-entering the device gate from presentation

- **How it fails**: a host move waiting idle or a frame abandon path takes `body_gate`/`queue_submit_` while
  the caller already holds it, deadlocking or returning an empty lease and silently skipping work.
- **How to detect it**: `FrameGate` re-entry counters/empty lease tests; a window move during another driver's
  frame, and a failed-frame abandon path, exercise both callers.
- **How to prevent it**: give `PresentationDevice` explicit host and frame entry points (or a passed access
  proof) with a stated lock precondition; acquire each gate once at the outermost verb; test both caller kinds.

### 6.2 P2 Connection lifetime cycle or premature unload

- **How it fails**: `WindowSystem` closes/unloads a library when it sees a dead connection while an old surface
  still holds a pointer; or a connection owns a surface and forms a `shared_ptr` cycle. Inventing a fake
  connection for Win32 would also make a platform with no connection carry a lifetime object it cannot own.
- **How to detect it**: an X11 test that reconnects with a live old surface and asserts the old connection's
  destructor runs only after the surface dies; ASan/TSan and validation layer for a cancelled acquire; compile
  check that Win32 creates no connection object.
- **How to prevent it**: make the lease one-way (`WindowSurface` holds `shared_ptr<WindowConnection>`; the
  connection owns no surface); each connection owns its own platform library reference (`dlopen`/`dlclose`),
  so no process-global connection state exists; Win32 owns only the surface and relies on the existing
  surfaces-before-window order; drop the factory's reference before teardown.

### 6.3 P3 `PresentationDevice` becoming a second device facade

- **How it fails**: window policy, report episodes, device facts or bring-up decisions drift into the service,
  while `DeviceWindows`/`DeviceCore` still own them; a second device-lost flag or extension mirror appears.
- **How to detect it**: new diagnostics/policy/fact fields on the service or `WindowTarget`; any session-loss
  mirror outside `DeviceCore` or queue-result handling not routed through its recorder; review the header's
  dependencies on `DeviceCore` vs reports and facts.
- **How to prevent it**: keep the service to queue/device synchronization operations, lock policy, submission
  proof and queue-result outcomes routed to `DeviceCore`'s one loss recorder; keep session loss, facts,
  policy, Probe window and report episodes in their owners; no public `DeviceCore` accessor for window policy.

### 6.4 P4 Queue/device operation called without the required device context

- **How it fails**: `vkAcquireNextImageKHR`, `vkQueuePresentKHR`, `vkQueueSubmit2`, fence wait/reset or
  `vkDeviceWaitIdle` runs outside the device's gate/lock policy, or swapchain creation/destruction races a
  submit; a submission is not numbered in the queue lock or its fence proof is minted by a caller; a
  `SurfaceLost` result leaves the target attached and the next acquire uses a dead swapchain; a window episode
  is mutated through a leaked reports accessor; a unit keeps a local loss flag or invents another spelling of
  the recorder.
- **How to detect it**: `FrameGate`/queue-lock witness tests, injected result matrix, grep/audit for raw
  queue/device-sync calls, fence operations, submission numbering and loss mirrors, validation layer messages.
- **How to prevent it**: only `DeviceQueue`/`PresentationDevice` names queue synchronization entry points and
  swapchain create/destroy; `DeviceQueue` alone mints sequence/proof and classifies queue outcomes per
  operation; `DeviceCore` is the one session-loss recorder; `DeviceWindows` owns window episodes behind
  methods; tests inject each result through a test door rather than depending on an X server.

### 6.5 P5 Frame workspace escaping its frame

- **How it fails**: a `FrameHead`/`PassTarget` share is kept past `FrameTransaction` close, or a lane assigns a
  workspace slot after the frame's shares are released; a destroyed layout log drops references too early.
- **How to detect it**: a debug assertion/lifetime probe on `FrameWorkspace`; existing multi-session release
  and failed-frame rewind cases; ASan on pass-handle lifetime.
- **How to prevent it**: `FrameTransaction` owns close order and only it exposes the workspace to phases;
  `FrameWorkspace` holds no owner of a transaction and its storage remains driver-owned; shares stay in
  `FrameHead` as today.

### 6.6 P6 `FrameClock` query pool grows under an in-flight buffer or loses sampling state

- **How it fails**: a query pool is recreated after a command buffer already named it, or a failed pool creation
  leaves `timestamps_` true so a later sampled frame reads an impossible pair; or `vkGetQueryPoolResults`
  returns `VK_ERROR_DEVICE_LOST` and the clock records only "no timing", leaving the session marked alive.
- **How to detect it**: `VkPassTimingTest` frame/pass pairs and the sampled/disengaged states; pool growth on a
  frame with more passes than the previous maximum; injected `VK_ERROR_DEVICE_LOST` on the query read.
- **How to prevent it**: keep growth between frames inside `FrameTransaction`'s `FrameDriver` call boundary;
  read only after the fence proves completion and route `VK_ERROR_DEVICE_LOST` through `DeviceCore`'s one
  recorder; only a non-lost read failure keeps `FrameTiming` disengaged, never a fabricated zero.

### 6.7 P7 Target validation allocation or reverse scan on the passing path

- **How it fails**: extracting every `TargetRequest` or scanning all live records every `ensure` makes a steady
  frame allocate or walk the target map, which over hundreds of targets becomes per-pass overhead; copying a
  limit value or token array per call reintroduces the same cost.
- **How to detect it**: `FrameHead`/target steady-frame allocation counters and a probe count; the existing
  passing `ensure` fast paths remain counter-neutral.
- **How to prevent it**: reuse the existing `wanted_scratch_` vectors, validate shape/limits against the
  borrowed `DeviceFacts` before any map mutation, and query live borrowers only when the new state would stop
  lending; no persistent reverse map and no per-call facts copy.

### 6.8 P8 Refusal value becomes a hidden policy engine

- **How it fails**: `TargetPolicy` grows ownership of episodes, sink calls or Vulkan build calls, or
  `TargetRefusalCause` is mapped with a default switch that lets a new cause compile without a code.
- **How to detect it**: policy header has no live device handle/lock/sink include (facts are plain values);
  adding a cause fails to compile without its switch arm; registry gate reports zero uncoded calls.
- **How to prevent it**: keep policy pure values; keep `TargetTable` owner of episodes/report/build; use the
  same `ContentRefusalCause` exhaustive-switch pattern and a `Count` test.

### 6.9 P9 Key unification merges distinct recipes or misses an input

- **How it fails**: `PipelineKey` omits the input-rate/instance layout or a compatibility field, so two
  different build requests hit one cache row and return a pipeline with the wrong vertex input
  rate/topology/format; or the memo key and persistent key use different hashes after a field is added.
- **How to detect it**: key audit table diff, unit tests asserting each differing recipe input changes key
  equality/hash and causes a new build, validation layer on the draw, and `set_builds`/`pipeline_builds`.
- **How to prevent it**: one key type and one hash per family; `VertexLayoutKey` carries input rate/binding
  identity; require a field-by-field equality test; update `keyAuditTable` and `BackendMechanismTest` in the
  same change that adds a field.

### 6.10 P10 Pipeline release leaves a dangling program identity or destroys a shared pipeline too early

- **How it fails**: `PipelineStore` removes a program's pipelines before all frames that borrowed them finish,
  or `ProgramStore` drops modules while a pipeline creation still reads them; a revision change reuses an old
  pipeline key.
- **How to detect it**: `VkContentProgramsTest` release/revision cases, residency/borrow counts, ASan and the
  validation layer; `pipelines_live` and park waits after release.
- **How to prevent it**: key every pipeline by the complete program identity including revision; keep one
  `ContentLock` hold and one `ContentRetirement` seam; destroy pipelines before program modules and retain shares
  through `FrameAdmissions`/park as today.

### 6.11 P11 Splitting stores duplicates the lock or park seam

- **How it fails**: one store takes `ContentLock` internally while `ContentCaches` holds it, or each store
  gets its own retirement queue so a pipeline outlives the program in a different order.
- **How to detect it**: lock-order assertions and double-lock tests; release counters/park tests; header
  includes of `ContentLock` in the wrong owner.
- **How to prevent it**: keep `ContentLock::Lock` proof passed into both stores from `ContentCaches` and one
  `ContentRetirement`; the coordinator owns release ordering.

### 6.12 P12 Split interface changes compile boundary too broadly

- **How it fails**: every test or internal unit needing a pipeline includes `ProgramStore`/`PipelineStore`
  headers and rebuilds, or `ContentPrograms` public/private API churns for a pure split.
- **How to detect it**: include fan-out check and target compile times; keep new headers limited to internal
  users.
- **How to prevent it**: keep `ContentPrograms` as the caller-facing coordinator; expose only forward
  declarations where possible; do not add public headers.

### 6.13 P13 Attachment columns become an array-of-structs and force a per-pass copy

- **How it fails**: replacing `TargetObjects`' parallel columns with `vector<ColorAttachment>` makes
  `DynamicRendering::PassRole` unable to borrow one contiguous image/view/layout span; the recorder then copies
  attachments into scratch every pass or loses the zero-copy full-screen view span. Adding view tokens inside
  the handle struct has the same effect.
- **How to detect it**: `kMaxColorAttachments` per-pass copy shows in allocation or recording-cost counters;
  validation still passes so a picture test alone does not catch it.
- **How to prevent it**: `ColorAttachments` owns the parallel columns and exposes span views; the single
  invariant is its size; view tokens sit in a parallel column, and AoS access is only a convenience value for
  one attachment.

### 6.14 P14 Descriptor-set key keyed by raw handles hits a stale set after handle reuse

- **How it fails**: a texture/target view or buffer is destroyed and the driver recycles its numeric handle;
  a cached descriptor set keyed only by the old handles matches the new resource and binds a set whose
  descriptors name the destroyed object (or retains stale descriptor state). Per-owner token counters still
  collide when a texture view and a target view receive the same numeric token and handle value.
- **How to detect it**: unit test with equal fake handles and different resource tokens must build two sets,
  including tokens minted by different owners; release/recreate tests under validation; invalid descriptor use
  after release.
- **How to prevent it**: one device-scoped monotonic `ResourceTokens` source mints a token atomically for every
  view, sampler and ring/shadow identity; resolved values carry the token beside the handle; descriptor-set
  keys include every token; old entries become unreachable and are swept/evicted normally. Do not fix by
  having the key hold a resource share (see D9); minting adds no frame-path lock.

### 6.15 P15 Pipeline dynamic-state declaration and recorder drift

- **How it fails**: a new fixed-state item is added to `PipelineBuilder`'s `VkPipelineDynamicStateCreateInfo`
  list without a matching `ContentDraw` state command (or the reverse), so a pipeline declares a dynamic state
  the recorder never sets, drawing with neutral or stale value.
- **How to detect it**: validation does not always flag a neutral value; a differential state test or missing
  recorder comment would be the only signal.
- **How to prevent it**: one `DynamicStateContract` table feeds both the Vulkan declaration list and the
  recorder mapping; adding an item fails to compile until both uses cover it.

### 6.16 P16 DeviceFacts becomes a policy bag or a second mutable copy

- **How it fails**: units start storing mutable copies of `DeviceFacts`/'Capabilities' (or `TargetTable::Limits`,
  `DeviceWindows` extension flags) or the value grows window/presentation state, target policy and test state;
  a later change updates one copy only.
- **How to detect it**: new setters on caches/window half for facts already in `DeviceFacts`; header
  dependencies of `DeviceFacts` on policy units; capability reports differing from enforcement tests.
- **How to prevent it**: facts are immutable per session, published whole under the facts guard after
  logical-device creation and borrowed by units only for their session state until cleared before facts
  release; `Capabilities` is derived under the guard, not stored; policy stays in the unit that owns the
  decision; test knobs are explicit owner-local overrides; `DeviceWindows` presentation runtime state remains
  outside facts.

### 6.17 P17 Upload coordinator swallows unit publication rules or adds hot-path indirection

- **How it fails**: `ContentUploadBatches` starts owning entry maps/staging or the per-draw lookup path, while
  units duplicate their publication rules again; or a virtual participant call is added to the frame's draw
  path instead of the batch lifecycle.
- **How to detect it**: header dependency on image/stream entry types in the coordinator; virtual calls in
  `viewFor`/`ensureStream`; batch tests where one unit publishes without the other seeing the outcome.
- **How to prevent it**: coordinator owns only ID/lifetime/outcome forwarding at open/close/finish boundaries;
  participants own entries/staging/publication; no coordinator call inside per-draw methods. The handle borrows
  the coordinator; device teardown destroys every driver/scratch/handle before closing caches, and `close` is
  idempotent so a finished batch or a late destructor cannot double-close or dangle.


### 6.18 P18 DeviceFacts publishes pre-creation assumptions or dangles after shutdown

- **How it fails**: facts are filled from the chosen candidate's offered features/extensions instead of the
  exact set passed to `vkCreateDevice`, so the report advertises a feature the device did not enable; or a
  unit keeps a const view of facts after `DeviceCore::close()` replaces/releases them and reads freed state.
- **How to detect it**: assertions comparing `Capabilities` to the enabled create-info; ASan/lifetime probes
  across shutdown/initialize and concurrent `capabilities()` reads during close; a unit that serves a request
  after close.
- **How to prevent it**: build facts from the exact create-info after selection, publish the completed value
  under the facts guard only once the logical device exists, scope every unit's borrow to its open state and
  clear it before facts release; `capabilities()` reads under the same guard and derives from the published
  value on each call; close clears borrows before facts so concurrent host readers see complete facts or the
  closed state.

### 6.19 P19 Unified FrameTransaction erases the prepare/record differences

- **How it fails**: making one transaction for both verbs lets `prepareFrame` acquire/present/pump, lets the
  off-screen path skip a required check, gives both verbs the same body-gate mode, or lets a warm-up's
  transfer-only submit bypass `DeviceQueue` / the submission proof.
- **How to detect it**: a matrix test over both verbs, presenter/off-screen targets and both gate modes
  asserting prepare/off-screen records share the body gate, presenting records take it exclusively,
  `prepareFrame` acquires/presents/pumps nothing, and its transfer batch carries a queue submission outcome
  and proof; reentry/early-return cases.
- **How to prevent it**: make the verb and a presenting flag explicit transaction inputs that drive gate
  choice, pump/presenter entry, acquisition and submit path; prepare resolves its presenter read-only;
  keep record-only obligations behind the mode value, not scattered bools.

### 6.20 P20 A surface-lost state leaves a binding that looks reusable

- **How it fails**: acquire, present, a surface query or chain create reports surface loss but leaves the
  target attached with a dead surface or behind a `needs_recreate` bool; the next acquire rebuilds against the
  dead surface, or a host re-announcing the same native handle hits the equality early return and never creates
  a fresh surface.
- **How to detect it**: injected `VK_ERROR_SURFACE_LOST_KHR` on acquire, present, surface query and chain
  create, then re-announcement of the same handle and of a new handle; validation for surface/swapchain
  destruction order.
- **How to prevent it**: route surface loss from every one of those call sites into the one `SurfaceLost`
  transition that destroys the swapchain/surface binding; represent rebuild obligation as `NeedsSwapchain`,
  never a bool; treat `setWindowHandle` as a no-op only when the handle matches AND a live binding exists,
  never on handle equality alone.

### 6.21 P21 One presentation outcome/action is applied to acquire, present and create

- **How it fails**: one outcome enum or one state transition collapses results whose legal meanings differ by
  operation: `VK_SUBOPTIMAL_KHR` on acquire still hands out a usable image that must be rendered and presented,
  on present the frame already reached the display, and `VK_TIMEOUT` means no image and no state change, not a
  failure. `VK_ERROR_OUT_OF_DATE_KHR` on acquire has no image and can rebuild/retry, while on present the frame
  was not displayed; an abandoned acquire leaves the acquire semaphore possibly signaled, and a later acquire
  reuses it in violation of the semaphore rule.
- **How to detect it**: injected `Success`/`Suboptimal`/`Timeout`/`OutOfDate`/`SurfaceLost`/`DeviceLost` matrix
  on both acquire and present plus chain create; a suboptimal acquire must still draw/present and then enter
  `NeedsSwapchain`; timeout must skip without dropping the chain or reporting loss; abandon without present
  must invalidate the chain; validation layer on semaphore reuse; audit that no `needs_recreate` bool exists.
- **How to prevent it**: keep an explicit per-operation action matrix in `PresentationDevice`; encode rebuild
  obligation as `WindowTarget::NeedsSwapchain`; bound out-of-date rebuild retries; destroy an abandoned chain
  after idle instead of reusing its semaphore.

### 6.22 P22 A device-lost result outside the queue service is swallowed as a refusal or timing gap

- **How it fails**: `vkGetQueryPoolResults`, a surface query/swapchain create, `vkDeviceWaitIdle` or the memory
  sink returns `VK_ERROR_DEVICE_LOST`, but the caller records a generic failure, `FrameTiming` stays merely
  disengaged, or the session keeps `initialized()` true and later frames touch a lost device. Future non-queue
  device calls that can return device loss would repeat the split.
- **How to detect it**: inject `VK_ERROR_DEVICE_LOST` on the query-result read, swapchain create, surface query,
  wait-idle and memory path; assert one session-loss report and the session closes exactly once; audit every
  used Vulkan call whose result can be `VK_ERROR_DEVICE_LOST` for routing to `DeviceCore`'s recorder, and grep
  for any unit-local `device_lost` mirror.
- **How to prevent it**: `DeviceCore::noteDeviceLost` is the one session-loss recorder; `DeviceQueue` routes
  its queue/acquire/present/swapchain results there, `FrameClock` routes query-read results there, and the
  memory sink routes allocation results there. Non-queue failures become target/content/timing refusals only
  after a non-lost result is confirmed; no unit keeps a second loss flag.

### 6.23 P23 Arena slice reuse, offset alignment or a missing batch barrier corrupts streams

- **How it fails**: a released stream slice is handed to a new upload while a submitted command buffer still
  reads it; a slice or index bind offset is not aligned to the device's vertex/index binding requirement; or a
  copy is made visible with a per-copy barrier order that misses the batch's last copy or the vertex-input
  stage.
- **How to detect it**: validation layer on bind offsets and barriers; a test that uploads, draws, releases
  and re-uploads many streams under fence waits with ASan/validation; counters assert one staging arena/batch
  and one barrier command covering every touched block, no per-stream `VkBuffer`/staging buffer creation, and
  zero copy/barrier on the host-visible direct-write path (grep/audit gate).
- **How to prevent it**: slices return only through the existing completion/retirement path (pending discarded
  slices included); align all arena slices, staging ranges and bind offsets from `DeviceFacts`; record one
  batch barrier command with a buffer-memory-barrier entry per touched block (or one global barrier) after
  every frame-head copy in both execute and prepare buffers; keep the direct map/write path where stream memory
  is host-visible/coherent; never reuse staging whose batch is `Unproven`.

### 6.24 P24 Geometry recipe key misses a stream input or sharing breaks release semantics

- **How it fails**: `GeometryRecipeKey` omits component width, channel location, a slice offset/count,
  topology-relevant index state or a buffer revision, so two different shapes share bindings and a draw reads
  wrong bytes; or sharing a recipe lets releasing one geometry row keep drawing another placement after the
  host announced the release, or lets a recipe mutate under a frame that borrowed it.
- **How to detect it**: key audit table diff and inequality/hash tests per field; repeated-placement,
  shared-buffer release, hole-repair and concurrent-driver tests; counters show one recipe build for many
  placements and zero extra uploads on reuse.
- **How to prevent it**: `GeometryRecipeKey` is the complete stream-shape value and is audited in the same
  table as every cache key; recipes are immutable and replaced copy-on-write; `GeometryRefRow` remains the
  per-`ContentRef` owner of source lease/release/refusal; frames borrow recipes through `FrameAdmissions`.

### 6.25 P25 Shared derived cache or lazy line tree returns stale or different pick results

- **How it fails**: a cached bound/tree outlives a buffer edit or a geometry revision because the key omits
  the buffer revision/slice/topology; a segment tree built with an aggressive tolerance test rejects a segment
  the exact line walk would hit, changing the hit or segment ordinal; or a whole-model tree is built at open.
- **How to detect it**: witness tests compare linear and cached triangle/line picks on the same rays and
  assert equal hits/ordinals across scale/reflection/non-conformal placements; a counter test asserts no tree
  build before a ray reaches the bounds; revision and recycled-address edits assert invalidation; segment-test
  count drops on a large line chunk.
- **How to prevent it**: key derived entries by validated live source lease plus revision/slice/components/
  topology/primitive/geometry revision and drop entries on mismatch; tree queries must be conservative in the
  placement's metric (conformal local tolerance conversion, non-conformal exact world walk or conservative
  world-space node bounds; exact segment test decides); build only on first reaching ray; keep the cache
  scene-scoped and internal without altering public `Geometry` layout.

### 6.26 P26 Face sanitize/fill shortcut loses repair or cache capacity still thrashes

- **How it fails**: the fill pass skips sanitizing a face when the sizing pass did not run or a different
  mesh path reaches it, so an OCCT hole poisons bounds/triangles; direct fill writes beyond planned counts
  after a repair changes counts; the validity scratch is shared across threads; or the document still uses the
  64-entry cache default and an edit retessellates most of a large assembly.
- **How to detect it**: mutation tests on malformed triangulations for both chunk and direct mesh paths;
  ThreadSanitizer on the extraction pool; a large-assembly edit test asserts unchanged bodies hit the cache;
  counters for sanitize calls per face and per-face scratch allocations.
- **How to prevent it**: one sanitize call site per path under the body lock; sanity-check planned vs actual
  node/triangle counts before direct write and fail the body on mismatch; scratch is task-local; document sizes
  cache capacity from assembly bodies within the measured record budget, keys entries by stable `(part, body
  id)` plus revision/options and replaces superseded revisions/obsolete options; records copy outside the lock.

### 6.27 P27 Shared highlight material leaks a view's state or drops base bindings

- **How it fails**: one `MaterialInstance` is shared across two views or across leaves whose base material
  differs, so one view's highlight edit recolours another or a highlighted transparent/culled leaf loses its
  base alpha/cull; or the per-leaf map still creates one material identity per highlighted placement.
- **How to detect it**: two views with different selections show independent colours; highlighted
  transparent/two-sided leaves preserve base properties; counters assert one highlight material per base source
  material per view regardless of placement count.
- **How to prevent it**: keep the binding map in the view's `BrepHighlight` (never static/global) and key by
  the complete base source material binding (asset/instance identity, revision, override state) and the view's
  highlight override; clone the base shading/culling/alpha before overriding; apply the selection change in
  edit batches covering every scene the view mutates (face and split edge).

### 6.28 P28 Chunk budget tuned to one fixture overfits the model shape

- **How it fails**: a budget chosen only for large planar faces makes a curved tessellation or edge-heavy model
  draw too many tiny chunks, or a coarse budget makes a sparse assembly's chunks too wide for culling and line
  picking; the "optimization" regresses another large scene.
- **How to detect it**: the benchmark sweep runs both single-large-body and repeated-assembly fixtures and
  reports draw count, chunk AABB coverage, open/upload/pick times and memory; image parity is checked; a second
  geometric shape family (curved/sheet/edge-heavy) is included in the measured matrix.
- **How to prevent it**: make budgets internal measured policy and choose from the sweep's Pareto result, not
  one number; record fixture, environment and chosen value in the design doc; keep spatial Morton packing and
  bounds witnesses; use the lazy segment tree so pick cost does not depend on chunk budget alone.

### 6.29 P29 Queue lock held across a blocking wait, acquire timeout or host callback

- **How it fails**: `DeviceQueue` holds the queue-submit lock across `vkWaitForFences`, an acquire timeout, or
  the loss report's host sink; two drivers' submits serialize behind one frame's GPU wait, a minimized window's
  one-second acquire stalls every other submit, or a host diagnostic callback re-enters a device verb while
  the lock is held and deadlocks. A transient fence reused without a serialized wait/reset signals twice or is
  reset while still pending; `wait-idle` called from a thread already holding `body_gate` re-enters a gate.
- **How to detect it**: two-driver overlap/timing test with an injected slow fence; a second driver submits
  while the first waits; acquire timeout on one target while another driver submits; sink reentry test; TSan
  on transient submits; validation on fence reuse. `FrameGate`/queue wait counters show one submit does not
  block another frame's submit.
- **How to prevent it**: hold the queue-submit lock only for the Vulkan queue call and sequence mint; wait
  fences outside it; serialize the transient fence with its own ownership guard; never hold the queue lock
  across acquire's finite wait; report/loss classification after releasing the lock; give wait-idle a caller
  gate proof and never re-enter the frame/body gate.

### 6.30 P30 A boolean batch outcome frees staging while an accepted submit may still read it

- **How it fails**: `endFrame(batch, false)` treats a queue-refused submit and an accepted submit whose fence
  wait failed identically; destroying the driver/scratch or reusing the staging arena then frees or overwrites
  a range the GPU still reads. A per-driver staging arena cannot outlive its driver even though N11 requires
  `Unproven` staging to remain until device teardown. Closing a handle before caches/coordinator or destroying
  a coordinator with a live handle also leaves a dangling destructor.
- **How to detect it**: inject a refused submit and an accepted-submit/failed-wait on the same batch with a
  live command buffer reading staging, destroy the driver/scratch, run ASan/validation; counters assert
  `Refused` returns ranges and `Unproven` ranges stay quarantined until teardown; TSan/order probe on handle
  teardown.
- **How to prevent it**: carry the three-valued verdict `Completed`/`Refused`/`Unproven`; put unproven staging
  ownership in the device/coordinator quarantine so it survives driver-handle close; `close` is idempotent and
  closes only before coordinator teardown; participants see the verdict exactly once and keep their own
  publication rules.

### 6.31 P31 Shared derived cache hits stale bytes or hides a public-layout change

- **How it fails**: `DerivedStreamCache` keys only `Buffer*` + revision/slice; the buffer dies and a new
  `Buffer` is allocated at the same address with revision reset to 0, and the cache returns the old bounds or
  tree. Or the implementation seeds `Geometry`'s private `local_bounds_`/tree fields directly (changing a public
  class layout) or relies on scene queries calling `Geometry::localBounds()` per clone, so the N-placement scan
  remains. A triangle/segment key omits position components/offset/count, index slice, topology, primitive or
  Geometry revision and merges two shapes.
- **How to detect it**: recycle-address test (destroy buffer, allocate same-size buffer at same address, reuse
  revision 0), slice/component/topology/primitive key inequality tests, ASan/ABI layout checks, and counters
  proving one bounds scan/tree build across placements without changing `Geometry` size/signatures.
- **How to prevent it**: key by validated live source lease plus all stream inputs and Geometry revision; drop
  entries on stale lease/key mismatch; keep cache ownership in `ScenePublisher` and consult it through an
  internal scene context or private non-ABI hook; public direct `Geometry` behavior remains per-leaf; test both
  recycled addresses and placement sharing.

### 6.32 P32 Segment tree tolerance is applied in world units to a local-space tree

- **How it fails**: a line segment tree built in local space is queried with a world-space tolerance; under
  uniform shrink local distances are larger than world distances, so a conservative local test with the world
  radius rejects a segment the exact world walk hits; under non-uniform/sheared placements a uniform local
  tolerance is wrong in both directions. Aggressive node boxes or skipping invalid/odd index pairs also change
  the hit or `segmentIndex` ordinal.
- **How to detect it**: linear-vs-tree parity over scaled (0.1/10), rotated/reflected and non-conformal
  placements, odd/`LineStrip` corners and invalid index cases; assert equal hit/ordinal and segment-test count
  drop; verify no tree build before ray reaches local bounds.
- **How to prevent it**: evaluate node tests in the placement's metric (conformal local tolerance converts
  `radiusAt(t_far)/scale`; non-conformal uses exact world walk or conservative world-space transformed node
  bounds), include tolerance inflation in the farthest-distance test, preserve original segment ids/ordinals
  including skipped segments, and let the exact segment test decide.

### 6.33 P33 Tessellation cache capacity equals body count but a body edit creates a second key

- **How it fails**: an edited body is a new `Body*` key beside its cached old revision; with capacity equal to
  the assembly body count, storing the new entry evicts an unchanged body (especially if the edited body is
  processed before the LRU victim), then that unchanged body misses and evicts another, cascading
  retessellation of many bodies on a one-body edit. Changing `TessellationOptions` does the same for all
  bodies. A cache lookup returning a shared entry but mutating/rebasing spans in place corrupts the cache or a
  concurrent projection.
- **How to detect it**: edit tests on bodies in first/middle/last order with mirrored LRU history and
  options-change tests assert at most the edited body retessellates and unchanged bodies stay; counters show
  capacity N never thrashes; TSan with two projections; shared-entry span immutability test.
- **How to prevent it**: key cache entries by stable `(part, body id)` plus revision/options, replace that
  body's superseded revision and purge obsolete-options entries on store; keep cached records immutable and
  copy/rebind only the projection-local copy outside the lock; size capacity within the measured record budget.


## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Big-bang rewrite of `gfx_backend_vk` into a new directory/API | `G1`/`G10`: loses the behaviour and cost witnesses built over 70 reviews; no independent wave to stop safely | — |
| D2 | Virtual `PresentationPort` interface with mock/factory layers | `G8`: one backend, one device implementation; a concrete `PresentationDevice` service gives the same boundary with less indirection | — |
| D3 | Generic `ContentCache<T>` base/template for programs, streams, images and targets | `G1`/`G8`: the units answer different lifetime and publication questions; would hide their distinct keys and refusals (`vk-backend.md` D18) | — |
| D4 | Generic RAII Vulkan handle wrapper for images, buffers, views and semaphores | `G8`/`G10`: each owner already states its destruction order; a wrapper would hide the device/allocator borrow and duplicate lifetime policy (`vk-backend.md` D20) | — |
| D5 | Split `DeviceCore` by field/subsystem or PImpl it to shrink the header | `G14`: the session owns one shared state and lock order; splitting by file or cost moves the boundary with implementation (`vk-backend.md` D19) | — |
| D6 | Split `FrameDriver` into separate `FrameRecorder`/`FrameSubmitter`/`FrameClaimer` objects | `G1`/`G5`/`G10`: one frame has two writers and shared mutable state; only `FrameClock`, `FrameWorkspace` and the `FrameTransaction` lifetime have distinct boundaries | — |
| D7 | Maintain a reverse borrower map/index beside `TargetObjects::depth_lender` | `G1`: two edges for one relationship drift; a build-only scan of the live map is paid only when a rebuild stops lending | — |
| D8 | One global diagnostics/refusal framework with type-erased codes and messages | `G4`/`G8`: each family's cause table is small and compile-time checked; a generic framework adds a layer and hides subject/limit rules | — |
| D9 | Keep each destroyed view alive by putting its `shared_ptr` in the descriptor-set key | `G10`/`G14`: descriptor cache retention would pin GPU images and memory until LRU/sweep, and the cache key would own a lifetime decision; a device-scoped monotonic token prevents handle reuse without retaining resources | — |
| D10 | Add a `std::variant` / virtual interface for every content upload kind | `G8`/`G10`: batch-level fan-out is fixed and tiny; a concrete coordinator with bounded participant calls is simpler and keeps the recording path free of virtual dispatch | — |
| D11 | Per-owner token counters, or a mutable shared session context that units write facts/flags into | `G1`/`G14`: per-owner numbers can coincide for one recycled handle value across owner types, and a mutable context reintroduces the second copy `DeviceFacts` removes; one device-scoped minter and immutable borrowed facts are simpler | — |
| D12 | Keep a process-global library/display handle in `WindowSystem` and close it on reconnect | `G1`/`G14`: a global handle cannot outlive a surface lease selectively, and reconnecting closes it under live surfaces (`T126`); per-connection library reference plus surface lease gives exact lifetime | — |
| D13 | One operation-agnostic presentation outcome enum and action applied to acquire, present and chain create | `G1`/`G4`: `VK_SUBOPTIMAL_KHR` on acquire still has a usable image, `VK_TIMEOUT` is a skipped frame rather than a failure, and `VK_ERROR_OUT_OF_DATE_KHR` means different actions for acquire and present; each operation needs its own action row | — |
| D14 | Let `DeviceQueue` own the session's lost flag and classify every device call's loss, or let units keep local loss flags | `G1`/`G2`: non-queue calls (query read, swapchain create, memory) are not queue work; `DeviceCore` owns the session and stays the one recorder, while `DeviceQueue` classifies only its own calls and routes their loss there | — |
| D15 | Keep one `VkBuffer` plus one staging `VkBuffer` and two barriers per stream, relying on the memory pool alone | `G10`/`G14`: object count, staging allocations and barrier commands still scale with stream count on a large assembly; arena slices with one batch staging arena/barrier solve the subject boundary without changing the stream cache's identity/retirement rules | — |
| D16 | Merge consecutive placements or identical geometry draws in the backend, or add a GPU ID-buffer pick path | `G2`/`G8`/`G13`: the backend does not own placement identity, selection, highlight or product visibility; automatic merging breaks one-command-per-placement semantics and GPU ID picking changes the generic picker contract; the large-scene work improves what each placement costs instead | — |
| D17 | A process-global derived bounds/BVH cache keyed by raw buffer addresses | `G4`/`G14`: address reuse and process lifetime would leave stale entries or pin buffers outside a scene; the cache belongs behind the scene's pimpl and keys the exact revisioned stream identity | — |
| D18 | Change `TopologyMap` public record storage/entry indexing to make cache hits zero-copy | public SDK API/ABI break; absolute `ElementSpan::entry` is the existing contract and keeps model/topology pairing simple; keep the explicit copy where the contract requires it, move it outside the cache lock, and measure it in the large-assembly benchmark | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | baseline and every wave preserve the current contract | `cmake --build build --target test_vk -j8`; `build/bin/test_vk --gtest_brief=1`; validation layer installed -> 0 driver messages; `git diff --check`; all `scripts/check_ai_docs.py`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`, `check_public_docs.py`, `check_api_style.py`, `check_include_hygiene.py`, `check_export_annotations.py`, `check_comment_blocks.py`, `check_header_symbols.py`, `check_backend_abi.py`, `scripts/check_vk_*.py` and `scripts/check_diagnostic_formats.py` green |
| T2 | a surface keeps its connection alive across reconnect and teardown | X11 unit/integration connection-lease case (old connection destructor runs only after its last surface dies; a moved window creates a new connection while the old surface remains valid; no global library/display state); Win32 compiles without a connection object and keeps surfaces ordered before windows; existing `VkWindowSurfaceTest`, `VkProbeTest` cases stay green |
| T3 | all queue/device operations use the device locks, mint submission proof once and apply per-operation outcomes; one session-loss recorder; window episodes have one owner | `WindowPresentTest.cpp` acquire/present/create matrix with injected `Success`/`Suboptimal`/`Timeout`/`OutOfDate`/`SurfaceLost`/`DeviceLost` on both acquire and present plus surface support/capability/format query and chain create, including surface loss on every path (typed query result, binding drop), same-handle re-announcement, suboptimal acquire rendering/presenting then `NeedsSwapchain`, timeout keeping the chain and yielding no false loss/rebuild, bounded out-of-date rebuild, abandoned acquire invalidating its chain, and `PresentOutcome::Lost`/`Outdated` mapping; two-driver overlap test showing a slow fence wait does not hold the queue-submit lock while the other driver submits; acquire timeout on one target does not block another driver's submit; readback/transient submit through the queue service with its queue-owned fence, separate transient-fence guard, sequence and completion proof; failed fence after accepted submit leaves proof pending; reset-fence failure refuses fence reuse; wait-idle failure refusing destruction and leaving chain owned; query-read `VK_ERROR_DEVICE_LOST` ending the session once; `VkWindowPresentTest.AWindowHandleMovesWithoutRebuildingTheDevice`, `AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain`, `VkMultiSessionTest` lock/race cases, `VkProbeTest.*`; grep/audit gate: no raw queue/device-sync or swapchain create/destroy call in `WindowTarget.cpp`, `Swapchain`, `FrameDriver.cpp`, `DeviceWindows.cpp` or `ReadbackStaging.cpp`, no submission sequence/fence wait-reset outside `DeviceQueue`, no queue-lock hold across wait/acquire/report, no `device_lost` mirror outside `DeviceCore`, no `needs_recreate` bool, and no mutable window reports accessor |
| T4 | frame transaction owns all obligations, gate/reentry once, episodes cause-indexed and clock isolated | existing `VkPassTimingTest.*`, `FrameRecordTest`, `MultiSessionTest`, `FrameScratchTest` and `VkMemoryFailureTest`; `FrameClock` read/grow/disengage and query-read device-loss cases; `FrameTransaction` mode matrix over both verbs, presenter/off-screen targets and both gate modes (prepare and off-screen record shared, presenting record exclusive; prepare acquires/presents/pumps nothing; its transfer batch gets a `DeviceQueue` submission outcome/proof and delivers `Completed`/`Refused`/`Unproven` to the upload coordinator; prepare foreign-target episode is per driver); reentry/early-return tests; `FrameUploads`/`set_builds`/`ring_builds`/barrier/steady-allocation witnesses unchanged |
| T5 | target validation is pure over facts, allocation-free on passing `ensure`, and attachments are column-owned value states | `TargetTableTest`, `ContentTargetTest` (including `ALenderWithALiveBorrowerCannotBecomeABorrower`, `ALiveBorrowerKeepsItsLendersOwnedDepthPicture`, `ABorrowExtentIsCheckedAgainstTheBuiltLender`), `MemoryTest`; new pure `TargetPolicy` refusal-matrix tests using fabricated `DeviceFacts` (extent/samples/format/borrow/reverse-edge; no live device); steady `ensure` allocation probe; `ColorAttachments` span-view/token-column and zero-copy pass test; rebuilt lender picture with recycled handle is detected by its token, and a lender that rebuilds while keeping an owned picture rebuilds its live borrower on the next `ensure` |
| T6 | one complete key per cache family, including complete vertex input, stream shape and device-scoped resource generations | updated `BackendMechanismTest` key audit and inequality/hash tests, including `VertexLayoutKey` binding/stride/input-rate/location/format/components/offset fields, every compatibility/layout field and every `GeometryRecipeKey`/stream-shape field; a pipeline build test feeds the builder only the key and proves the grouped instance-matrix binding matches the memo key with no side flag; `ContentPlannerTest`, `RingTest`, `FrameScratchTest`, `ContentProgramsTest`; descriptor-set key layout/ring case and a same-handle/different-token case, including tokens minted concurrently by different resource owners; token mint is atomic and token copy adds no steady-frame allocation or lock |
| T7 | program compilation, pipeline creation and the dynamic-state contract have one owner each and release in order | `ContentProgramsTest`, `BuiltinProgramTest`, `PipelineCacheTest`, `ContentDrawTest`, `VkContentImagesTest`; release-program-destroys-pipelines; compile refusal and pipeline refusal remain separate values (a refused recipe never poisons a valid program); `DynamicStateContract` declaration/recorder parity test; hot-path counters unchanged |
| T8 | no public/ABI leakage and documentation stays current | `check_backend_abi.py` 0 findings; `check_export_annotations.py` 0 findings; `.ai/design/vk-backend.md` updated/merged per landed wave; this research record deleted when its proposals are adopted |
| T9 | reported capabilities, enforcement and caches read one guarded published `DeviceFacts` value | `BackendTest` capability-vs-limit assertions; a table walk asserting every `Capabilities::limits` value, feature bit and surface/swapchain enablement used by target/image/memory/pipeline policy is sourced from `DeviceFacts` and matches the exact create-info; no stored `Capabilities` copy, no post-create `ContentCaches::set*` production limit, no `DeviceWindows` extension setter/flags, no `TargetTable::Limits`; unit borrow lifetime across shutdown; concurrent `capabilities()` reads during `close()` see complete session facts or the closed state, never partial/freed state; `limitSamplerCountForTest` is an explicit owner-local override |
| T10 | one upload batch owner covers every participant through a borrowing RAII handle and a three-valued verdict | `VkContentImagesTest` / stream/geometry batch tests (complete, refused submit, accepted submit with failed wait, pre-submit abandon, close with pending work, open/close reuses capacity, idempotent close); both participants observe the same verdict exactly once; `Refused` staging returns to reuse while `Unproven` staging stays quarantined after driver/scratch destruction and is not reused until device teardown; destroying a driver/scratch with a live `ContentBatchHandle` closes the batch and leaves no participant book before caches/coordinator close; no handle destructor runs after coordinator teardown (ASan order probe); adding a participant touches only registration |
| T11 | large-scene structural witnesses: arena/recipe/derived-cache/tessellation/highlight work collapses across placements and changes | `VkStreamArenaTest` (arena block/slice counts, one staging arena per batch, direct-write path on host-visible stream memory with no copy/barrier, multi-block batch barrier covers every touched arena block, aligned slices, refused-vs-unproven staging handling, release-and-reuse after fence proof, validation clean); `VkGeometryRecipeTest` (many placements -> one recipe/frame plan, key field inequality, stale source/recycled-address miss, shared-buffer release/hole-repair/concurrent-driver, unshared different slices); `GraphicsDerivedCacheTest` / `PickerTest` (shared bounds scan once, lazy triangle/segment tree once per stream, linear-vs-tree equal hits/ordinals on scaled/reflected/non-conformal placements, recycled buffer address with restarted revision misses, no build at open, segment-test count drops, public `Geometry` layout unchanged); `BrepStudioTest` / `BrepStudioKitTest` (`BrepDocument` edit reuses unchanged bodies beyond 64, first/middle/last body edit and options change do not evict unrelated bodies, sanitize-once/allocation counters on malformed + normal triangulations, direct-fill count-mismatch guard, base-instance properties preserved, split face/edge scene highlight batch publishes once, two-view highlight binding isolation/count); `test_brep`/`TessellationTest` chunk-local behavior with sweep-selected budgets; hot-path counters unchanged when nothing changes |
| T12 | fixed-machine deterministic 200,000-face + 200,000-edge benchmark shows the measured large-scene gain with identical pictures and pick results | fixed benchmark harness on the recorded machine/environment with deterministic generated fixtures: single large body plus repeated-assembly occurrence fixture (and a curved/sheet/edge-heavy shape family for budget sweep); record open/tessellation, upload bytes/arena blocks/staging blocks/barriers/copies, frame CPU/GPU, draw count, peak memory, select-all/highlight, cold/warm face and edge pick (segment/triangle test counts + wall time), and single-body edit/undo at first/middle/last body and options changes; compare before/after with image/pick ordinal parity; validation layer clean; record numbers in `.ai/design/vk-backend.md` / companion design pages; fail the benchmark gate on a structural counter regression |

## 9. Status and Evolution

### 9.1 Current Status

This page is a draft proposal, not implemented. `.ai/design/vk-backend.md` remains the normative design and
`test_vk` is the current behaviour oracle. `T124` is already fixed (the live-lender invariant); `T125` and
`T126` remain open in `.ai/backlog/graphics.md` and are the first target of F1/F2.

### 9.2 Known Gaps and Backlog

- `T125`/`T126` are closed by the window/presentation wave, not by local guards.
- `T17` (async upload/compile), `T81` (SPIR-V input) and `T69` (descriptor indexing) are out of scope; this
  refactor must not make them harder but does not add their mechanisms.
- The `PipelineKey`/`PipelineLookupKey` `instanced` asymmetry is an audit item for F5; confirm whether the
  public geometry path can currently produce the colliding layout before changing the key, then carry input
  rate in `VertexLayoutKey` and add the differential witness either way.
- The second- and third-pass findings folded into this proposal are: direct queue calls, the 1.0 readback
  submit/fence/lost classification and the top-level `DeviceQueue` paths (`F2`), mutable window reports and the
  `DeviceCore::prepare_target_report` episode mutated from `FrameDriver` (`F2`/`F3`), loose frame
  obligations/episodes and divergent prepare/record entry order (`F3`), AoS attachment copy trap and
  borrowed-view raw-handle snapshot (`F4`), raw-handle descriptor keys, cross-owner token collision and
  dynamic-state drift (`F5`/`F6`), scattered device facts, `DeviceWindows` extension flags, stored
  `Capabilities` copy and facts lifetime (`F7`), and split upload batch ownership with a raw driver batch id
  (`F8`). A `SurfaceLost` binding that blocks same-handle re-announcement (`F1`/`F2`) is folded with the
  presentation repair.
- The fourth, industry-standard audit added: the operation-specific presentation action matrix (including
  acquire `Timeout`, suboptimal-present semantics, bounded out-of-date rebuild, surface-lost handling from
  queries/chain create and abandoned-acquire invalidation), the explicit `NeedsSwapchain` state (`F1`/`F2`);
  `DeviceCore` as the one session-loss recorder for every used call that can return `VK_ERROR_DEVICE_LOST` and
  `DeviceQueue` as the single owner of submission sequence/proof for all submissions including transient work
  (`F2`/`F3`); the guarded `DeviceFacts` publication lifetime for concurrent `capabilities()` reads (`F7`); the
  borrowing `ContentBatchHandle` teardown order (`F8`); and the explicit gate/prepare-submit rules for
  `FrameTransaction` (`F3`).
- The large-scene B-rep audit added the companion optimizations without changing the product contract: arena
  slices + batch staging/barrier (`F9`), shared geometry recipe/frame plan (`F10`), shared per-stream derived
  bounds/triangle/segment BVHs and shared highlight bindings (`F11`), and once-per-face sanitize, direct chunk
  fill, document-sized tessellation cache, linear validation and measured chunk policy (`F12`). It closes
  backlog `graphics` `T123` and `brep` items 3-4 when landed; it explicitly keeps backend auto-merge, GPU ID
  picking and a public `TopologyMap` layout change out (`D15`-`D18`).
- The fixed 200,000-face/200,000-edge benchmark of `brep` item 3 remains the timing/acceptance authority for
  the budgets and gains; Wave 0 captures its baseline and T11/T12 run it after each large-scene wave.
- The final bug audit folded the remaining runtime holes into the same plan: queue-submit lock scope and
  acquire/wait-idle/transient-fence ownership (`P29`), refused-vs-unproven upload verdict and staging
  quarantine (`P30`), complete vertex-input key state and format/alignment facts (`F5`/`F7`), multi-block batch
  barrier and host-visible direct-write preservation (`F9`), validated live source leases for geometry/derived
  caches and scene-owned access without public `Geometry` layout change (`P31`), placement-metric segment-tree
  tolerance (`P32`), stable `(part, body id)` tessellation cache keys/options replacement (`P33`), borrowed-depth
  token revalidation, typed surface-query outcomes, and full base-material/split-scene highlight batching.
- `T15`/`T17`/`T81` remain outside this refactor (their triggers are unchanged); F7's facts value gives later
  features one place to add a limit without a compatibility chase.
- Implementation tasks for the waves enter `../backlog/graphics.md` only when this proposal is adopted; no
  code path is marked "partly refactored" on this page.

### 9.3 Compatibility and Migration

- **Wave 0 — characterization**: freeze current behaviour/cost witnesses, capture baseline counters for the
  steady frame/target/stream/benchmark paths (including open/upload/frame/pick/selection/highlight/edit on the
  fixed 200,000-face + 200,000-edge single-body and repeated-assembly fixtures) and run the full `test_vk` +
  validation layer + gates.
- **Wave 1 — F1 + F2 window/queue boundary**: introduce `WindowConnection`/`WindowSurface`/`Swapchain`,
  `DeviceQueue`/`PresentationDevice`, move all queue/device synchronization calls and swapchain create/destroy
  into the queue service with submission sequence/proof and the per-operation presentation action matrix,
  route device loss from query/swapchain/memory results to `DeviceCore`'s one recorder, move readback submit to
  the transient path, move window report mutation behind `DeviceWindows`, make surface loss invalidate the
  binding and abandoned acquire invalidate its chain, replace the rebuild bool with `NeedsSwapchain`, delete
  `WindowTarget`'s loss mirror and direct device/queue calls, and remove the close-under-surface path; close
  `T125`/`T126`.
- **Wave 2 — F7 device facts**: assemble and publish `DeviceFacts` under the facts guard from the exact
  logical-device create-info, derive `Capabilities` on call under the same guard, migrate
  allocator/caches/target/frame/pipeline-cache creation to borrow it and clear borrows before facts release,
  remove `DeviceWindows` extension flags/setter and post-create limit setters, delete `TargetTable::Limits` and
  scattered `DeviceCore` limit fields.
- **Wave 3 — F5 + F6 + F8 + F9 + F10 content identity/stores/batches/streams/recipes**: introduce atomic
  device-scoped `ResourceTokens` and carry tokens in resolved values and descriptor keys, unify keys, move
  input rate into `VertexLayoutKey`, split `ProgramStore`/`PipelineStore`, add `DynamicStateContract`, move
  batch id/lifecycle into `ContentUploadBatches` with a borrowing driver-held `ContentBatchHandle`, the
  three-valued verdict and device-owned `Unproven` staging quarantine with the driver-before-caches teardown
  order; introduce stream arena slices with aligned slices and the host-visible direct-write path,
  device-owned per-batch staging arena and multi-block batch barrier command, shared
  `GeometryRecipe`/`GeometryRecipeKey` (source-lease validated), frame `GeometryPlan` table and plan-index
  `DrawPlan`; delete duplicate types/hashes/paths.
- **Wave 4 — F4 target values and validation**: introduce request/refusal/policy over `DeviceFacts`,
  `ColorAttachments` columns with view tokens and `DepthAttachment` with lender picture token, migrate
  `TargetTable`/`TargetObjects`, delete old branches/parallel columns/snapshot handle.
- **Wave 5 — F3 frame transaction/workspace/clock**: extract `FrameClock` with query-read loss
  classification, move all gate/mode/entry/token/workspace obligations into `FrameTransaction` with the
  prepare/off-screen shared vs presenting exclusive gate matrix and prepare's transfer batch through
  `DeviceQueue`, move `PrepareForeignTarget` and all loose driver episodes into `ReportEpisodes<FrameCause>`,
  remove stamp fields from `FrameRecording` and scattered frame state from `FrameDriver`.
- **Wave 6 — F11 shared derived geometry, lazy edge pick and highlight scaling**: add the scene-owned
  internal `DerivedStreamCache` (shared bounds and lazy triangle/segment BVHs keyed by validated source lease
  plus exact stream identity/geometry revision), seed/reuse bounds through the scene cache/internal context
  without changing public `Geometry` layout, add the conservative placement-metric lazy segment tree to scene
  line picking, share the view-owned highlight binding per complete base material (cloning base shading) and
  bracket highlight rebinding in every scene edit batch the view mutates (face and split edge); keep the
  public `Scene`/`Geometry` API and layouts unchanged; witness T11 on single and repeated placements.
- **Wave 7 — F12 large-assembly B-rep open/edit and chunk policy**: run face sanitize once with task-local
  scratch (fail a body on planned/actual count mismatch), fill chunks directly without the per-face
  intermediate block, key `TessellationCache` by stable `(part, body id)` plus revision/options replacing
  superseded revisions and obsolete options, size it to the assembly body count within the record budget and
  copy records outside the cache lock, make topology validation linear, sweep the chunk budgets on the fixed
  benchmark shapes and record the Pareto choice, then run T11/T12 and image/pick parity.
- Every wave keeps public SDK API and plugin ABI unchanged, removes its old path in the same change, updates
  the relevant design/memory/test documentation, and stops if any T1–T12 witness regresses. When all waves land,
  the accepted structure is merged into `.ai/design/vk-backend.md` and the companion design pages
  (`graphics-geometry.md`, `graphics-scene.md`, `brep-display.md`), and this dated proposal is deleted per
  `.ai/README.md`.

## 10. References

### 10.1 Code

- Presentation/queue: `WindowTarget.hpp`, `WindowSystem.hpp`, `WindowSurface.hpp`, `DeviceWindows.hpp`,
  `ReadbackStaging.hpp`, `DeviceCore.hpp`; sources `WindowTarget.cpp`, `WindowSystem.cpp`, `WindowSurface.cpp`,
  `DeviceWindows.cpp`, `DeviceCore.cpp`, `ReadbackStaging.cpp`, `DeviceReadback.cpp`; tests
  `tests/test_vk/WindowPresentTest.cpp`, `WindowSurfaceTest.cpp`, `ProbeTest.cpp`.
- Device facts: `DeviceCore.hpp`, `DeviceLifecycle.cpp`, `ContentCaches.hpp`/`.cpp`, `MemoryAllocator.hpp`,
  `TargetTable.hpp`, `PipelineCacheFile.hpp`, `Capabilities.hpp`, `SamplerCache.hpp`.
- Frames: `FrameDriver.hpp`, `FrameDriver.cpp`, `FrameRecording.hpp`, `FrameHead.hpp`, `FrameGate.hpp`,
  `FrameScratch.hpp`, `ReportEpisodes.hpp`, `DeviceReports.hpp`; tests
  `tests/test_vk/FrameRecordTest.cpp`, `PassTimingTest.cpp`, `MultiSessionTest.cpp`, `FrameScratchTest.cpp`.
- Targets: `TargetTable.hpp`, `TargetObjects.hpp`, `TargetPlan.hpp`, `TargetTable.cpp`, `TargetObjects.cpp`;
  tests `tests/test_vk/TargetTableTest.cpp`, `ContentTargetTest.cpp`, `TargetClaimFrameTest.cpp`,
  `MemoryTest.cpp`.
- Caches/batches/streams/large-scene: `DrawState.hpp`, `ContentPlanner.hpp`, `ContentPrograms.hpp`,
  `ContentPrograms.cpp`, `ContentCaches.hpp`/`.cpp`, `ContentImages.hpp`/`.cpp`, `StreamCache.hpp`/`.cpp`,
  `ContentGeometry.hpp`/`.cpp`, `MemoryAllocator.hpp`/`.cpp`, `ContentLock.hpp`, `ContentPark.hpp`,
  `ContentUploadBatch.hpp`, `DescriptorSetCache.hpp`/`.cpp`, `SamplerCache.hpp`, `FrameScratch.hpp`,
  `FrameHead.hpp`, `ContentDraw.hpp`/`.cpp`, `PipelineBuilder.hpp`/`.cpp`; companion sources
  `src/viz/graphics/src/Geometry.cpp`, `SceneBuild.cpp`, `SceneSnapshot.cpp`, `DrawListBake.cpp`,
  `RayIntersection.cpp`, `Picker.cpp`, `src/base/brep/src/Tessellation.cpp`, `FaceSanitizer.hpp`,
  `TopologyMap.cpp`, `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`, `BrepHighlight.hpp`,
  `BrepScenePartition.cpp`, `src/apps/brepstudio/kit/src/Edit.cpp`, `Read.cpp`; tests
  `BackendMechanismTest.cpp`, `ContentPlannerTest.cpp`, `ContentProgramsTest.cpp`, `ContentImagesTest.cpp`,
  `PipelineCacheTest.cpp`, `RingTest.cpp`, `FrameScratchTest.cpp`, `VkContentDrawTest.cpp`,
  `ResidencyClaimsTest.cpp`, `GraphicsTest.cpp`, `PickerTest.cpp`, `BrepStudioTest.cpp`,
  `BrepStudioKitTest.cpp`, `TessellationTest.cpp`; benchmark fixture harness in `tests/test_graphics` /
  `tests/test_brepstudio` recorded by T12.
- Gates: `scripts/check_backend_abi.py`, `check_export_annotations.py`, `check_diagnostic_formats.py`,
  `scripts/check_vk_*.py`, `scripts/check_ai_docs.py`.

### 10.2 Documents and ADRs

- `.ai/design/vk-backend.md` §2.11, §2.16, §2.18, §2.28, §2.29, §6.14, §5.1/§5.2, and D18/D19/D20.
- `.ai/design/graphics-sessions.md` §2.4, §3.1.4, §3.1.9 (locks and residency).
- `.ai/design/graphics-threading.md` (host/frame thread model and gates).
- `.ai/design/graphics-geometry.md` §2.10 / F24 / F33 / T12, `.ai/design/graphics-scene.md` §2.4 / F16,
  `.ai/design/brep-display.md` §2.4-2.8 / §6.4 / R1 / R4 / N3, `.ai/design/brep-operations.md` §2.12.
- `.ai/backlog/graphics.md` `T123`, `T125`, `T126`; `.ai/backlog/brep.md` items 3-4.
- `ADR-2026-11-15-vk-keeps-one-frame-in-flight.md` (synchronous frame contract).
- `.ai/research/graphics-2026-12-28-review-62-large-model-sorting-and-extraction.md`,
  `graphics-2026-12-28-review-63-brep-display-and-pick-path.md`,
  `graphics-2026-12-28-review-64-vk-backend-large-brep.md`, and
  `graphics-2026-12-29-review-70-vk-backend-keys-resolve-and-window-edges.md` (source of the deferred
  large-model items and key findings).

### 10.3 External Sources

- Vulkan 1.3 specification: queue external synchronization and fence reuse, acquire result codes and
  semaphore reuse (`VUID-vkAcquireNextImageKHR-semaphore-01286`: `VK_SUCCESS`, `VK_SUBOPTIMAL_KHR`, `VK_TIMEOUT`,
  `VK_ERROR_OUT_OF_DATE_KHR`, `VK_ERROR_SURFACE_LOST_KHR`, `VK_ERROR_DEVICE_LOST`), surface query and
  swapchain creation error codes, device-loss error codes on device commands (including
  `vkGetQueryPoolResults` and `vkDeviceWaitIdle`), swapchain destruction after queue completion, and
  `VkBuffer` vertex/index bind offset alignment plus buffer memory barrier visibility; validation layer
  1.4.341 installed on the test host.
