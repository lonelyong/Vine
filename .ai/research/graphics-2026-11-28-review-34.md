# Review 34 — graphics and its backend against peer engines: the module contract had no lock on its own revision

Dated: 2026-11-28. Non-authoritative: this page records the review that produced the
current design; the normative text is `.ai/design/graphics-architecture.md` §2.16 / `C5` / `T4`,
`.ai/design/graphics-rendering.md` §9.3 and `BackendAbi.hpp`'s revision list.

Scope: the WHOLE graphics module and its shipped backend (`gfx_backend_vk`) read at the abstraction level -
what each public concept is, what a peer engine does with the same concept, and where the difference is a
defect rather than a decision. Earlier reviews (24-33) read one seam each; this one asks what the seams
TOGETHER say, and whether any rule the framework owns has no mechanism behind it.

## 1. Method

1. Read the two normative pages (`graphics-architecture.md`, `vk-backend.md`), the open backlog and the
   uncommitted review-31/32/33 batches.
2. Walk the public surface (`sdk/vine/graphics/*.hpp`, 101 headers) and the backend's units.
3. Ask each concept against named peers - wgpu/WebGPU, Diligent Engine, Filament, bgfx, Qt RHI, Godot's
   `RenderingDevice`, and the Vulkan/D3D12/Metal specifications - and classify the answer as MATCHES,
   STRONGER, DIFFERENT BY DESIGN (with the cost stated) or GAP.
4. For every GAP, check whether the rule it violates has a mechanism (a gate, a witness, a type) or only a
   sentence. A rule with only a sentence is the finding.

## 2. The abstraction map against peers

| Concern | Peers | This module | Verdict |
|---|---|---|---|
| Frame submission | wgpu `Queue::submit` takes recorded buffers and the app owns pacing; Diligent's immediate/deferred contexts; Filament's `Renderer::render` + FrameGraph; bgfx's `frame()` + encoder | ONE call runs a whole frame (`executeFrame`: acquire → record → submit → present) and a second frame waits | DIFFERENT BY DESIGN (`ADR-2026-11-15`): buys determinism and one code path; cost is no CPU/GPU pipelining inside one executor, which `createFrameDriver()` gives back across windows |
| Pass graph | Filament FrameGraph; Frostbite-style frame graphs compile once; wgpu has no graph (the app encodes) | `compileFrame()` builds the graph from DECLARED inputs every frame; the backend materialises and never reorders | MATCHES (the declared-input list is the graph's only source, `graphics-rendering.md` 2.13) |
| Binding model | wgpu bind groups (0 frame / 1 material / 2 draw); Diligent resource signatures + per-object SRB; Filament descriptor sets per view/material; bgfx uniform handles | Two fixed layouts: set 0 (material, five texture slots, lights), set 1 (shadow); values in a per-frame ring + push constants | GAP RECORDED (`T69`): a full-tuple descriptor cache and no bindless path; five slots and few materials today (`G8`), trigger = a steady frame whose `set_builds` moves |
| Pipeline state | wgpu/Qt RHI bake the whole state into one pipeline object; Diligent PSO; D3D12 PSO | Split into IDENTITY (`PipelineKey`) / DYNAMIC (`DynamicState`) / DATA (`InstanceRecord`), with a written rule that a backend moves everything its device can move off identity | STRONGER than the peers' single-object model; the dynamic floor is gated at device choice (`DeviceChoice.hpp` `FloorRefusal::DynamicState3`) |
| Resource lifetime | wgpu RAII + queue; Diligent `Release()`; Filament handles; Qt RHI `newTexture`/`destroy` | Hosts own content; residency is keyed by identity and ENDS by holdings at a frame boundary; a release is scheduled through a retirement queue | DIFFERENT BY DESIGN (`ADR-2026-11-10`): no hidden free, no device idle; the cost is an explicit `releaseContent` when a host wants early eviction |
| Capability query | wgpu `Features`/`Limits`; Diligent `DeviceFeatures`; Vulkan properties/features structs | `Capabilities` = two values (features, limits); a feature is the DEVICE's answer and a report part is the BACKEND's (`K1`) | MATCHES, and the device/backend split is sharper than the peers' one flag |
| Error reporting | `VkResult` / `HRESULT` / wgpu validation errors | Three-state results, a machine-readable refusal, a stable diagnostic code, a sentence, one report per episode | STRONGER (a host branches on the code; a user reads the sentence; the log cannot flood) |
| Module ABI | peers are statically linked or expose a C ABI (`webgpu.h` structs carry `sType`/`nextInChain`) | Virtual C++ interfaces + `vineRenderBackendAbi()` handshake + `VN_RENDER_BACKEND_ABI_VERSION` | GAP FOUND AND CLOSED (§3 A1): the number existed, the discipline did not - and it had already been missed once |
| Shader input | wgpu WGSL and SPIR-V; Diligent GLSL/HLSL/DXIL/SPIR-V; bgfx compiles offline and consumes binaries; Filament compiles materials offline; Qt RHI consumes per-backend blobs | GLSL source only; the backend embeds glslang and compiles stages in the frame head | GAP RECORDED (`T81`): bytecode is not a first-class input; the one-source-language rule is about authoring, not about forbidding its output |
| Attachment load/store | Vulkan `VkRenderingAttachmentInfo`, D3D12 render-pass beginning/ending access, Metal `MTLRenderPassDescriptor`, wgpu's colour attachment: ONE per-attachment pair | A group boolean (`clear_enabled` / `clear_depth`) AND a per-attachment list (`color_ops` / `depth_op`), with a documented precedence | GAP RECORDED (`T80`): two spellings of one fact; a contradiction resolves silently |
| Public entry surface | Diligent `Diligent.h`; bgfx `bgfx.h`; `webgpu.h`; Qt RHI `qrhi.h` | 101 headers, no umbrella; the map is `docs/guides/graphics.md` §5.1 | EXAMINED, NOT CHANGED: an umbrella would pull the 57-header contract closure into every translation unit; a first picture needs ~10 headers and the guide's table is the index (§4.5) |

## 3. Findings

### A1 — LIVE: a boundary struct changed layout and the ABI revision did not move (fixed this round)

**Evidence.** `git show 9c2d3b47 -- src/viz/graphics/sdk/vine/graphics/Capabilities.hpp` adds
`std::uint32_t max_target_extent{ 1 };` to `Capabilities::Limits`. `BackendAbi.hpp` is untouched in that
commit and still states `3u`, whose entry describes `PrepareReport` only. `capabilities()` is a virtual that
returns `Capabilities` **by value**, so a module compiled against `3u`:
- registers successfully (it states `3u`, the host states `3u`), and
- writes its 24-byte struct into the caller's 28-byte return slot; the host's `max_target_extent` then reads
  whatever that memory held - a garbage ceiling that `TargetTable` enforces against real targets.

**Why it is a framework finding, not a one-line slip.** `BackendAbi.hpp` states the rule ("a struct that
crosses the boundary changes layout ⇒ bump") and `RenderBackendRegistry` enforces the *module's* half. Nothing
enforces the *host's* half: a human must remember the number at the moment of an unrelated edit, and the
measurement above is that the human did not. That is the definition of a rule with no mechanism.

**Fix (landed).**
- `VN_RENDER_BACKEND_ABI_VERSION` is `4u`, with an entry naming the field, the by-value return and the gate.
- `scripts/check_backend_abi.py` (ctest `backend_abi`) freezes the CONTRACT SURFACE: the quoted-include
  closure of the headers a module implements or reads by value (57 headers today), reduced to what a compiled
  view depends on - class/struct/enum heads (base lists, underlying types), `virtual` declarations, data
  members at type scope, enum bodies. Comments are stripped, so the rule's own explanation never moves the
  hash.
- `scripts/backend_abi_baseline.txt` is append-only history, one `<revision> <sha256>` line per frozen
  surface; the batch that moves the surface appends a line and changes the `#define` together.
- Ctest `backend_abi` (registered in `tests/CMakeLists.txt`) and `graphics-architecture.md` 2.16 / C5 / T4
  state the rule and the gate.

**Witness (probed, restored).** Clean: 0 findings, 758 declarations, 57 headers. Probe 1: a field added to
`Capabilities::Limits` at `4u` → 1 finding naming the changed hash and the line to append; removed → 0.
Probe 2: the header set to `3u` while the baseline froze `4u` → 1 finding ("the batch that moves one moves
both"); restored → 0. No `MUTATION` marker remains.

**What the gate does not see (stated in the script).** A data member whose declaration reads like a method
(`T x(args);` direct-initialised) and anything outside the SDK. It is a reminder at the decision moment, not
a proof; the human still decides whether a change is a break, but can no longer *forget to look*.

### A2 — LIVE: `Limits` promised one handling and the backend has two (fixed this round)

`Capabilities.hpp` said "a request above a limit is REFUSED by the backend, never silently lowered". The code
refuses target shapes (`max_samples`, `max_color_attachments`, `max_target_extent` - `TargetTable` with
`DiagnosticLimit{requested, supported}`) but CLAMPS quality values (`ContentDraw.cpp` clamps `line_width` to
`lineWidthLimit()`; `ContentImages.cpp` clamps `sampler.anisotropy` to `max_anisotropy`). The per-field docs
said "clamped"; the class note said "refused". A host reading the note would wait for a report that never
comes.

**Fix (landed).** The class note states the two shapes and which fields are which; each field's own comment
already says what happens above it. No code change: the behaviour is right, the contract was wrong.

### A3 — OPEN: attachment load/store has two spellings (`T80`)

`PassDesc` states the colour load twice - the group boolean `clear_enabled` (and `clear_depth`) and the
per-attachment `color_ops` / `depth_op` - with a precedence rule. Every peer that has a per-attachment form
states ONLY that form (Vulkan, D3D12, Metal, wgpu). The group form predates the per-attachment one; a
declaration that says `clear_enabled = false` and `color_ops[0].load = Load` is resolved silently. Fix shape
is in the backlog (`T80`): one storage, with the group as authoring sugar that writes the list.

### A4 — OPEN: shader input is source-only (`T81`)

Peers consume compiled bytecode as a first-class input. This module's `ShaderProgram` takes GLSL text, and
the backend compiles it in the frame head (under the device-wide cache lock, `T17`). The "one source
language" decision (review 8 `P4`) is about what the SDK AUTHORS; it does not require forbidding a binary
produced from that source. Fix shape in `T81`.

### A5 — examined, no finding

- **No umbrella header.** Peers ship one; here the contract closure is 57 headers and an umbrella would make
  every host translation unit compile all of them. A first picture needs ~10 headers, and
  `docs/guides/graphics.md` §5.1 is the translation table. 2.18's rule stands.
- **`Device.cpp` is 4636 lines.** The units around it (`ContentCaches`, `ContentDraw`, `ContentImages`,
  `TargetTable`, `MemoryAllocator`, `FrameScratch`, `BarrierPlan`, `ReadbackStaging`) are already separate;
  what remains is the session and its frame driver, which share one `Impl`. A file split would be churn with
  no boundary change (`G5` is about modules, not files). Not a seam.
- **One frame in flight per executor.** `ADR-2026-11-15` records the trade; `createFrameDriver()` is the
  answer for several windows. A defect only if a measurement shows the host time and the GPU time cannot
  overlap enough - no such measurement exists on this machine.
- **The honest-default rule has no table but no dishonest default either.** Every defaulted virtual on
  `RenderDevice` / `RenderFrameExecutor` was read against the class note ("absence of an answer is a TRUE
  statement"): `createSurfaceTarget` (`NoPresentation`), `releasePass` / `releaseRenderTarget` /
  `releaseContent` (nothing retained), `createFrameDriver` / `releaseFrameDriver` (the executor itself),
  `prepareFrame` (`Unsupported`), `frameReport` (disengaged), `setDefaultContentProgram` (none). None lies.
  The gate now freezes the virtual SET too, so adding a default is visible in the surface diff.
- **Descriptor-set tuple** (`T69`), **registry last-wins** (`T64`), **device-local streams** (`T67`): already
  recorded with triggers; this review found no new reason to move them.

## 4. What the census did not find

The following were checked and are in good shape, so a future round need not re-read them first:

1. **A frame is a value, and the backend cannot reorder it** - one wire (`FrameDescription`), one scheduler
   (the engine), a written borrowed/owned split (`RenderFrameExecutor` class note).
2. **Refusals are values a host can branch on** - three-state results, machine codes, one sentence per code,
   one report per episode; `Unsupported` ("never") is separated from `NotReady` ("not yet").
3. **The layout, the bindings and the surface answers each have one table** - `BarrierPlan`,
   `ContentAbi.hpp` (+ the `vk_bindings` gate), `surfaceSwapchain`; reviews 26-29 removed the duplicate
   spellings.
4. **Every device answer with a consumer is read once and enforced where the thing is decided** - colour
   ceiling, extent ceiling, line width, buffer ceiling, timestamp valid bits (reviews 25-33).
5. **Derived state names its input's identity** - the four shapes of 2.20, with witnesses.
6. **The dependency direction is gated** - no render API or backend header in the SDK (`check_vk_exposure`
   V2), no Vulkan semantics on the seam, exports only from `sdk/`.

The peer map's remaining differences are decisions with a recorded cost (one frame in flight, explicit
residency, source-only shaders) or gaps with a trigger (`T69`, `T80`, `T81`).

## 5. Gates and probes run

- `python3 scripts/check_backend_abi.py --root .` → 0 findings, revision `4u`, 758 declarations, 57 headers.
- Probe A1-a: `Capabilities::Limits` + one field at `4u` → 1 finding; restored → 0.
- Probe A1-b: `BackendAbi.hpp` at `3u` with the baseline at `4u` → 1 finding; restored → 0.
- `grep -rn "MUTATION" src/ tests/ scripts/` → 0.
- Build and suites: see the session log (`.ai/memory/graphics.md`); the header change rebuilds every
  consumer, the gate itself is ctest `backend_abi`.

## 6. Next candidate

`T80` is the first public-declaration cleanup with a real cost when it bites (a contradictory declaration
resolved silently); the honest-default table would make 2.15's rule readable in one place. Neither has a hit
trigger today; a fresh round should start from a measured symptom rather than from this list.
