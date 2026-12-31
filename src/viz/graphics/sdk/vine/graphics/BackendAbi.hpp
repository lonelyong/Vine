#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

/**
 * @brief ABI revision of the surface a render backend module compiles against.
 *
 * @details
 * - WHAT IT GOVERNS. A render backend is compiled as its own module (today an appfw plugin; a host may load one any
 *   way it likes) and implements virtual interfaces this SDK declares: `RenderBackendFactory`, `RenderBackend`,
 *   `RenderDevice` and `RenderFrameExecutor`.
 *   Those interfaces carry no explicit ABI, so their shape IS this number; the revision these headers describe is
 *   the last entry in the list below.
 * - BUMP IT WHENEVER A MODULE'S COMPILED VIEW OF THE SDK STOPS BEING VALID:
 *   - a virtual is ADDED, REMOVED, REORDERED or re-signed in any class a backend derives from.
 *     An added virtual is not additive: a class compiled earlier has a shorter vtable, so the host's call reads past
 *     its end;
 *   - a struct, enum or class that crosses the boundary changes layout (a field added, removed or reordered, a base
 *     class added, an enum's underlying type changed);
 *   - a function a backend calls or overrides changes signature.
 * - DO NOT BUMP IT FOR a new header, a new class, a new free function, a non-virtual member added to an SDK class, or
 *   a comment.
 *   None of those changes what a module already compiled against, and a revision that moves without cause is a
 *   recompile nobody asked for.
 * - A REVISION IS NOT A RELEASE. It says nothing about the SDK's version (that is `VN_GRAPHICS_VERSION`, diagnostic
 *   only); it says whether a module built against this SDK can be used by this host.
 * - A NEW VIRTUAL therefore costs TWO things: this number, and a default implementation that keeps the SOURCE-level
 *   cost of a recompile at zero ("not answering keeps the default").
 *   The default says what a backend that does not override gets; it never says an OLD binary keeps working - that is
 *   what the bump prevents.
 * - WHERE IT IS CHECKED: `RenderBackendRegistry::registerFactory` compares the module's revision before it calls into
 *   the factory at all, so a stale module becomes one diagnostic instead of a crash (see RenderBackendAbi below).
 *
 * 1u - the first revision, introduced with this header: the virtual sets above and the value types they exchange are
 *      frozen here.
 *      A module built before this header states no revision at all and is refused as such, which is the one
 *      compatibility event this batch carries (every in-tree backend is rebuilt with it).
 * 2u - `ResolvedCommandState` lost the `origin` table and `topology_origin` (the seven-field provenance
 *      value had no consumer outside the tests, see `graphics-rendering.md` 9.3), so a backend built against 1u reads
 *      a different layout of a value it is handed per command.
 * 3u - `PrepareReport`'s `passes` / `draw_packets` / `draws` widened from `std::uint32_t` to `std::uint64_t` so the
 *      asked workload and the recorded frame's `FrameCounters` use one width; a backend built against 2u reads a
 *      different layout of the report it returns from `prepareFrame`.
 * 4u - `Limits` (the type of `Capabilities::limits`) gained `max_target_extent`. `capabilities()` returns the struct BY VALUE,
 *      so a backend built against 3u writes the shorter layout into a 4u host's return slot, and the field the host
 *      reads past it is whatever the caller's memory held - a garbage extent ceiling, never a refusal. The revision
 *      was FORGOTTEN in the batch that added the field, which is the failure this number exists to prevent; the
 *      answer is the gate `scripts/check_backend_abi.py` (ctest `backend_abi`): it hashes the contract surface and
 *      refuses a changed surface at an unchanged revision, so the two cannot move apart silently again.
 * 5u - `Limits` (the type of `Capabilities::limits`) gained `max_texture_extent`, the same by-value hazard as 4u: a module built
 *      against 4u writes the shorter layout into a 5u host's return slot, and the texture ceiling the host reads is
 *      garbage. The gate refuses that move at 4u now, which is why this bump is the field's own commit and not a
 *      later repair.
 * 6u - `PresentOutcome` gained `Outdated`, between `Skipped` and `Lost`. An enum's BODY is part of the surface (its
 *      enumerators are the values a backend returns and a host switches on), so a module built against 5u would encode
 *      `Lost` as 2u - which a 6u host reads as `Outdated` - and `Refused`/`Failed` as the values one place below what
 *      it means. The move splits one answer into the two facts it was carrying: "the chain no longer matches the
 *      surface, rebuild it and draw into it on the next frame" (no host move) versus "the surface is gone" (re-attach).
 * 7u - two values a module reads gained a field. `TargetDesc::sampled_depth` says whether a shader may read a target's
 *      depth, and it decides WHICH IMAGES a target owns: a multisampled target that declares its depth unread keeps only
 *      its sample buffer (no resolve picture, no depth-resolve feature asked for), so a module built against 6u would
 *      resolve into a picture the host never created and hand a sample buffer to whoever samples the depth.
 *      `LightValue::shadow_strength` is appended (the shadow block's strength field stopped being the constant 1 a
 *      backend wrote): a 6u module reads the shorter value and dims every shadow completely whatever the light states.
 * 8u - `Limits` (the type of `Capabilities::limits`) gained `max_sampler_lod_bias` and `max_sampler_count`, the same by-value hazard as 4u and 5u: a module built against 7u writes the shorter layout into an 8u
 *      host's return slot, and both sampler numbers would read whatever the caller's memory held. A host reads them to
 *      bound the sampler states it authors; a backend clamps `lod_bias` and refuses past the count against the same
 *      two numbers (the limit census its own design page states).
 * 9u - the tagged native window handle replaced a bare `void*` (`windowing-design.md` 2.7). `DeviceDesc::native_handle`,
 *      `RenderDevice::createSurfaceTarget`'s parameter and `WindowPresentTarget`'s `setWindowHandle` / `nativeHandle` now
 *      carry `vn::windowing::NativeWindowHandle` (a pointer PLUS a platform-API tag), which is LARGER than a pointer: a
 *      module built against 8u reads the argument's first bytes as the handle and the tag as whatever follows, and its
 *      `setWindowHandle` vtable slot takes a pointer where the host passes a structure. The batch that landed the tagged
 *      handle missed this bump; `scripts/check_backend_abi.py` caught it at 8u, and the revision moved before any module
 *      was built against the changed surface (the windowing review round, 2026-12-05).
 * 10u - `GeometryDescription`, `ShaderProgramDescription` and `Texture` each gained their lease cell (`Lease.hpp`): the
 *      liveness a backend's address-keyed row reads instead of a share, so the row can learn that the host let the value
 *      go. The cell is a data member, so the three layouts grew: a module built against 9u reads the members that follow
 *      at their old offsets. This is the same by-value/layout hazard 4u, 5u, 7u, 8u and 9u record, and the gate missed it
 *      for one revision because a field whose initialiser CALLS something read as a method to the extractor - the
 *      extractor now sees a braced initialiser as a member, which is what makes this the revision that closes that hole
 *      rather than one that repeats it.
 * 11u - `GeometryDescription` gained the identity it describes (`ContentRef`: the geometry's `NodeId` and the revision,
 *      `ref()`), and `Texture` gained the id it mints (`TextureId`, `id()` / `ref()`): a residency table keys its row by
 *      the value's own identity instead of its address, which is what deletes the "is this row really my value?" guard
 *      every lookup carried (`../decisions/ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md`). Both are data members, so
 *      both layouts grew again - the same by-value/layout hazard as 10u, and the fields sit before the members the older
 *      revisions read.
 * 12u - `AttachmentPolicy` left `FrameDescription.hpp` for its own header (a host writes one now: `PassDesc::attachments`)
 *      and its attachment-0 default became the module's grey instead of a zero-initialised colour. NO LAYOUT MOVED: the
 *      type, its fields and every seed header's declarations are the ones a module compiled at 11u reads, because
 *      `FrameDescription.hpp` still includes the new header. The gate freezes the declaration text, so the number moves
 *      with a source move that changes nothing a module executes.
 * 13u - `Target` closed its five form fields (private storage, the factories `window()` / `explicitTarget()` /
 *      `transient()` and read-only accessors). The frozen set reaches it through `RenderDevice.hpp` -> `RenderPass.hpp` ->
 *      `PassDesc.hpp` -> `Target.hpp`, so the hash moved although NO LAYOUT DID: no backend reads a `Target` at all (it is
 *      handed `PassDraw::target`, a `rptr<RenderTarget>`), and the object a module never names cannot break one.
 * 14u - `PassDesc` states the state it imposes on its content as ONE value (`PassRenderState state`, the type the frame
 *      already carried as `PassDraw::state`) instead of four loose fields (`depth_policy` plus a polygon-mode, point-size
 *      and line-width override), so the fact has one home and the pass hands the recorder what the host wrote. THIS ONE
 *      MOVES THE LAYOUT, unlike 12u and 13u: the four fields collapse into one member, so `selection`, `layer_mask` and
 *      `enabled` sit at new offsets - a module compiled against 13u reads them from where the old fields were. The item
 *      the old spelling could not state at all (`topology`, whose override `resolveRenderState` has always folded) is
 *      statable now and refused on a Fullscreen pass, whose one triangle assembles nothing.
 * 15u - `PassDesc` states the program it draws through as ONE field (`program`), whose reading the pass' kind
 *      decides (a Scene pass' per-command override, a Fullscreen pass' draw program), replacing the
 *      `program` / `program_override` pair. THIS MOVES THE LAYOUT: two `intrusive_ptr` members collapse into one,
 *      so `state`, `selection`, `layer_mask` and `enabled` sit at new offsets - a module compiled against 14u
 *      reads them from where the second pointer was. `RenderPass::programOverride()` became `program()` [drift-ok], and
 *      the `FieldUnusedByKind` refusal for `program` on a Scene pass is deleted because the field is now the
 *      Scene kind's override as well.
 * 16u - `RenderDevice::createSurfaceTarget` answers with ONE value (`SurfaceTargetResult`, carrying
 *      `SurfaceTargetStatus status` and a borrowed `rptr<WindowPresentTarget> target`) instead of returning the
 *      target and writing the reason through an optional `SurfaceTargetResult* why`. THE VIRTUAL'S SIGNATURE
 *      CHANGED and the old `SurfaceTargetResult` enum became `SurfaceTargetStatus` inside the new by-value
 *      answer, so a module compiled against 15u has a different vtable slot and reads a different return layout -
 *      rebuild it. The status enum states `std::uint8_t` because it is part of the value that crosses the boundary.
 * 17u - the pass node is ONE final kind-driven class (`RenderPass`) instead of the `RenderPass` / `FullscreenPass`
 *      hierarchy. The base's virtual `describe` / `writesTarget` / `resolveInputTextures` became non-virtual, the
 *      subclass is deleted, and the frozen closure reaches `RenderPass.hpp` through `RenderDevice.hpp`; a module
 *      compiled against 16u carries the old vtable slots and the deleted subclass's declarations.
 * 18u - `DrawPacket` and `PassDraw` carry a program as ONE value: `program_description` and
 *      `program_override_description` remain, while the live `DrawPacket::program` [drift-ok] and
 *      `PassDraw::program_override` [drift-ok]
 *      pointers are gone. THIS MOVES THE LAYOUT: an `intrusive_ptr<const ShaderProgram>` leaves each struct, so every
 *      member after it (`light_values`; `selection`, `packets`) sits at a new offset - a module compiled against 17u
 *      reads a longer value.
 * 19u - `LightValue` names its light with a `LightId` handle instead of a raw `const void*` address, and its `type`
 *      is the one answer to which payload fields are meaningful (the derived `has_direction` / `has_position` flags
 *      are gone). THIS MOVES THE LAYOUT: the handle replaces the pointer and the two bools are removed, so
 *      `direction`, `position`, `range`, the cone angles and the shadow fields all sit at new offsets - a module
 *      compiled against 18u reads a shorter value.
 * 20u - `Texture::kind()` is no longer virtual (the stored kind passed to the protected constructor is the one answer;
 *      `Texture2D` / `CubeMap` no longer override it), and `RenderTarget`'s projection is ONE optional value
 *      (`std::optional<Mat4d> producerViewProjection()`) instead of a matrix plus `hasProducerViewProjection`. Both
 *      headers are in the frozen closure: a module compiled against 19u carries the old virtual slot and the old
 *      `RenderTarget` layout.
 * 21u - every public enum in the graphics SDK states its underlying type (`std::uint8_t`). THIS MOVES THE LAYOUT:
 *      the public values in the frozen closure that store one (`LightValue::type`, `PassDesc::stage`,
 *      `PassRenderState`'s `DepthPolicy` / `PolygonMode` / `Topology`, `Primitive::topology`, `RenderState`'s
 *      `CompareOp` / `CullMode` / `BlendFactor`, `MaterialParameters`' alpha mode and texture slot,
 *      `RenderTarget`'s attachment formats, `Texture::kind_`, `DeviceDesc::presentation`,
 *      `Camera::projection_type_` [drift-ok] and the remaining enum fields) shrink from four bytes to one, so every member
 *      after them sits at a new offset - a module compiled against 20u reads a shorter value. The rule itself is
 *      the one `graphics_global.hpp` and the repository instructions state: a public enum's width is part of the
 *      layout, so the implementation never picks it.
 * 22u - borrowed object references in the graphics SDK's public signatures are spelled `rptr<T>` /
 *      `rptr<const T>` instead of a bare `T*` (`RenderDevice::createFrameDriver`, `setRenderTarget`,
 *      `releaseRenderTarget`, `readColorImage`, `readDepthImage`, `makeReadbackImage`,
 *      `RenderFrameExecutor::executeFrame` / `prepareFrame`, `Scene::collectDrawItems`,
 *      `Geometry::buffer` / `primitive` / `bvh`, `DrawItem::primitive`, `ShaderProgram::stage`
 *      and `variantOf`). NO LAYOUT MOVED and no vtable slot changed: `rptr<T>` is a plain `T*` alias.
 *      The contract surface text moved (the gate freezes declarations), so the number moves with it.
 * 23u - three query verbs answer ONE value instead of `bool` + an out-parameter:
 *      `CameraSnapshot::screenRay(screen01)` returns `std::optional<Rayd>`,
 *      `OrbitCameraManipulator::pickAt(x, y)` returns `std::optional<Vec3d>`, and the virtual
 *      `Node::subtreeBounds()` / `Geometry::subtreeBounds()` returns `std::optional<Aabbd>` (nullopt = the node
 *      cannot state its bound in its own frame; the walk falls back to world space). THE VIRTUAL'S SIGNATURE
 *      MOVED: a module compiled against 22u carries the old vtable slot; the other two are non-virtual
 *      declarations in the closure, so the frozen surface moves with them.
 * 24u - `Output` is a closed value: its three fields are private and `kind()` / `name()` / `image()`
 *      answer them, with the named factories the only construction. NO LAYOUT MOVED (the same three
 *      members in the same order); only the contract surface text moved, so the number moves with it.
 * 25u - `RenderTarget::colorFormat()` / `depthFormat()` answer `std::optional` (no configured attachment
 *      is absence, never a plausible default format), and the stored depth format is one
 *      `std::optional<DepthFormat>` with the `has_depth_` bool gone. LAYOUT MOVED and the non-virtual
 *      declarations in the closure moved with it.
 * 26u - `Camera` stores ONE live projection (a perspective field of view or an orthographic whole window),
 *      and the off-form getters (`fieldOfView()`, `orthographicHeight()`, `orthographicLeft/Right/Bottom/Top()`)
 *      answer `std::optional<double>` instead of a stale parameter from the other form. LAYOUT MOVED: the stored
 *      projection type, fov and four ortho bounds collapsed into the variant, and the declarations moved too.
 * 27u - `Camera` stores its stated view (eye / target / up) and rebuilds the view matrix on demand instead of
 *      caching a second copy, and `screenToWorldRay()` delegates to `CameraSnapshot::screenRay()` (one pixel-ray
 *      implementation; an orthographic ray starts where the pixel crosses the near plane, as the snapshot's does).
 *      LAYOUT MOVED: the cached `Mat4d view_` left `Camera` and `center_` was renamed `target_`.
 * 28u - `Camera`'s orthographic window is ONE value (`Camera::OrthographicWindow`, returned by
 *      `orthographicWindow()`); the separate getters `orthographicHeight()`,
 *      `orthographicLeft/Right/Bottom/Top()` are gone. LAYOUT AND SURFACE MOVED: the projection variant stores
 *      the public value itself and the nested type joins the frozen closure.
 * 29u - kept for the prior frozen surface (see `scripts/backend_abi_baseline.txt`).
 * 30u - kept for the prior frozen surface (see `scripts/backend_abi_baseline.txt`).
 * 31u - `RefCounted` is the one reference-counted mixin (its monitor header before the payload replaces the
 *      in-object counter and `WeakRefCounted` is removed), so every graphics type deriving `RefCounted` moves its
 *      layout and gains `weakRef()`, and the five watched types move from `WeakRefCounted` to `RefCounted`.
 *      LAYOUT AND SURFACE MOVED.
 * 32u - shared ownership is the factory control-block handle: `intrusive_ptr` / `weak_intrusive_ptr` and the
 *      `RefCounted` base are gone, `sptr` / `wptr` (16-byte `{block, T*}`) take their place everywhere, and
 *      self-keep takes the caller's own handle (`const sptr<T>& self`) rather than `weakRef()`. Every type that
 *      derived `RefCounted` and every member or signature holding a handle moved layout or signature.
 *      LAYOUT AND SURFACE MOVED.
 * 34u - `Light` stores one `LightValue` plus its `ShadowSettings` instead of a separate field per value member (no
 *      change to `LightValue` itself); `MaterialDescription` carries its own identity (`ContentRef ref_` + `ref()`),
 *      and `DrawItem` loses the redundant `geometry_ref` / `material_ref` fields (each description names its own
 *      `ref()`); `LightSet` is handed out as `sptr<const LightSet>` (via `vn::make_shared`) instead of
 *      `std::shared_ptr<const LightSet>`. LAYOUT AND SURFACE MOVED: `Light`'s members collapsed, `MaterialDescription`
 *      grew `ref_`, `DrawItem` shrank by two `ContentRef` fields, and the `LightSet` handle is a `sptr`.
 * 35u - `vn::Object` is removed from the closed graphics classes whose runtime type is never queried: `Camera`,
 *      `Light`, `RenderPass`, `RenderTarget`, `RenderEngine`, `PassChain`, `ImageRef` and `RenderBackend` no longer
 *      derive it or declare `VN_OBJECT_META_*` (design `graphics-architecture.md` 2.24). Their base lists and
 *      vtables move (the metatype `getType` slot leaves), and `RenderBackend` keeps only `RenderDevice` /
 *      `RenderFrameExecutor` as bases. LAYOUT AND SURFACE MOVED.
 * 36u - per-type pointer aliases removed from the public SDK headers: declarations spell `sptr<T>` /
 *      `sptr<const T>` / `rptr<T>` directly (`DrawItem`, `FrameDescription` and the rest of the vocabulary). NO
 *      LAYOUT OR SIGNATURE MOVED - the aliases named the same handles; the frozen declaration text changed only.
 * 37u - material model split: `MaterialValues` (and its Object base) is removed; `Material` and `MaterialInstance`
 *      carry their own identity and description cache, `MaterialBinding` is the value a drawable holds for either,
 *      `MaterialParameters` / `MaterialParameterId` / `MaterialParameterMask` replace the old value/item split,
 *      the MaterialDescription isTransparent helper is replaced by `alphaModeSortsTransparent`, the material fields of
 *      `Geometry` / `Primitive` / `StateNode` / `DrawItem` move from `sptr<MaterialValues>` to `MaterialBinding`,
 *      and `RenderDevice` / `RenderEngine` add typed Material / MaterialInstance releaseContent overloads.
 *      LAYOUT AND SURFACE MOVED.
 * 38u - the mechanism headers that implemented backend-side promises in the SDK moved out of the SDK into the
 *      backend module that owns them: the frame gate, the device completion clock and frame timeline, the
 *      retirement queue, the target plan, the refusal draft and the pipeline-key half of the draw-state
 *      vocabulary are no longer in the contract's include closure, while `LoadOp` / `StoreOp` / `AttachmentOps`
 *      moved to `AttachmentPolicy.hpp`. NO CROSSING VALUE LAYOUT OR VIRTUAL SLOT MOVED - the frozen declaration
 *      text changed (the closure lost those types and attributes the three attachment enums to another header).
 * 39u - two values the backend is handed per record grew (ADR-2026-12-21, backlog T118 / T119). `VineDrawBlock`
 *      gained `normal` (a std140 `mat3`: three 16-byte columns, 48 B, at offset 80), so the draw placement's inverse
 *      transpose is packed once per draw by `packDrawBlock` instead of computed per vertex (`ShaderAbi.hpp`; the
 *      block is 80 -> 128 B). `PassRenderState` gained `cullMode` (`std::optional<CullMode>`, after `polygonMode`),
 *      the pass' face-culling override - the viewport's backface-culling switch (`StateResolution.hpp`). LAYOUT
 *      MOVED for both: a 38u module reads the shorter draw-block slice (its normal matrix is whatever follows in the
 *      ring) and folds a different `PassRenderState` layout.
 * 40u - `Geometry::LocalBoundsCache` (the private key the cached local bounding box is proved against) gained
 *      `components`, the positions channel's components-per-vertex that the box scan depends on. The nested value is
 *      part of `Geometry`'s layout, so the members after it sit at new offsets and `Geometry` itself grew. The batch
 *      that added it missed the bump; `scripts/check_backend_abi.py` caught the changed surface at 39u. No virtual
 *      slot moved - a 39u module was compiled against the shorter `Geometry` layout.
 * 41u - `Diagnostics` holds its counters, sink lock and callback in one shared `detail::DiagnosticsState`, and
 *      `RenderDevice` holds its borrowed routes as a lock-guarded immutable snapshot of shared route states instead
 *      of a raw-pointer vector. A route may now be installed or removed (or its engine destroyed) while another
 *      engine's report is in flight on a shared device. LAYOUT MOVED for both classes: `Diagnostics` is one shared
 *      handle, and `RenderDevice` gained a mutex and the snapshot member (the raw `route_` indirection is gone). No
 *      virtual slot moved - a 40u module still holds the old inline route list and must be rebuilt.
 * 42u - the additive batch draw seam and scene publication redesign: `DrawBatch.hpp` adds the backend-neutral
 *      `DrawBatchLayoutEntry` / `DrawBatchLayout` / `DrawBatchRecipe` / `DrawBatchRecord` / `DrawBatch` / `DrawBatchList`
 *      values; `DrawPacket` gains `batches` and `DrawListSource` gains virtual `collectDrawBatches`; `Features::Feature`
 *      gains `BatchedDraws`; `ShaderAbi.hpp` gains `VineBatchView` and `packBatchView`; `StateResolution.hpp` gains
 *      `isOpaqueOrderIndependent`, `DrawItem.hpp` gains `applyMaterialSides`, and `Node.hpp` gains the root-scoped
 *      change-observer subscription. LAYOUT AND VTABLE MOVED: `DrawPacket` grew a shared payload, `DrawListSource`'s
 *      virtual table grew a slot, and the new values are read by value by a backend, so a 41u module must be rebuilt.
 * 43u - `RenderDevice::releaseContent` lost the two Material / MaterialInstance overloads: materials keep no
 *      per-material GPU state, so "release a material" was a no-op returning a success-shaped bool. A module
 *      compiled against 42u carries two extra virtual slots between the Object and Buffer overloads, and its
 *      override of those slots is gone; the vtable layout moved for every backend.
 * 44u - `Node` lost its container bounds cache (`bounds_stamp_`, `cached_bounds_`, `cached_stamp_`, `cached_known_`)
 *      and its `invalidateBounds()` method; `Geometry` lost `ignoredPrimitiveEdits()` and its counter, `Geometry`'s
 *      private `LocalBoundsCache` / `TriangleIndexKey` lost `geometry_revision`, and the primitive instance mutators
 *      return `void` / throw on invalid input (`Primitive::setInstanceTransforms` too). LAYOUT AND DECLARATIONS MOVED
 *      for values a backend includes by value through `DrawItem` / `Geometry`: a 43u module reads the moved members
 *      and calls a different `Geometry`/`Primitive` surface, so it must be rebuilt.
 * 45u - `NodeCacheStats` and the old struct-returning layer-stats accessor are removed; `Node`'s layer-cache witness
 *      is the scalar `layerUnionRecomputeCount()` (the bounds cache those stats were shaped for is already gone).
 *      `Node` is in the contract closure through `DrawItem`; a 44u module compiled against the removed type and
 *      method must be rebuilt.
 * 46u - `Node`'s subtree layer-union cache, its witness and the process-wide layer epoch are removed: `Scene`'s box
 *      and every pick read the baked rows' `layers_union`, so the node cache had no consumer. `Geometry`'s private
 *      `LocalBoundsCache` / `TriangleIndexKey` now embed the shared `detail::ChannelStreamIdentity` /
 *      `detail::DrawStreamIdentity` values (raw slice fields; `DrawStreamIdentity` is wider than the old key). Both
 *      are in the contract closure through `DrawItem` / `Geometry`; a 45u module must be rebuilt.
 * 47u - `RenderDevice::releaseContent` is typed and returns `void`: the Object-pointer overload is replaced by
 *      `Geometry` / `ShaderProgram` / `Texture` reference overloads (plus the two existing `Buffer` references). The
 *      vtable slot layout moves: one Object slot becomes three typed slots, and a 46u backend must be rebuilt.
 */
#define VN_RENDER_BACKEND_ABI_VERSION 47u

VN_GRAPHICS_NS_BEGIN

/**
 * @brief What a backend module states about the graphics SDK it was compiled against.
 *
 * @details
 * - THE HANDSHAKE IS A VALUE, NOT A VIRTUAL. A module reports it through `vineRenderBackendAbi()` (see
 *   VN_DECLARE_RENDER_BACKEND_ABI) and hands the same pointer to `registerFactory`.
 *   Asking a factory object for anything - a virtual, a field of `RenderBackendInfo` - is the call this check exists
 *   to avoid, because a module built against another revision has a different object layout AND a different vtable.
 * - THE LAYOUT IS PART OF THE HANDSHAKE: `abi_version` stays the first member, members are only appended, and a
 *   member is a plain integer or a `const char*` (never an SDK type whose own layout can change).
 *   The reader reads no other member until `abi_version` matches, so a newer SDK's extra members never reach an older
 *   host.
 * - The pointer must stay valid for the module's lifetime: it points at that module's own static (see
 *   VN_DECLARE_RENDER_BACKEND_ABI), never at a copy made by the host.
 */
struct VN_GRAPHICS_API RenderBackendAbi {
    std::uint32_t abi_version{ 0 };       ///< VN_RENDER_BACKEND_ABI_VERSION the module was compiled with.
    const char*   sdk_version{ nullptr }; ///< VN_GRAPHICS_VERSION it was built against; never null, UTF-8.
};

static_assert(std::is_standard_layout_v<RenderBackendAbi>, "RenderBackendAbi is read across a module boundary and must stay standard layout");
static_assert(offsetof(RenderBackendAbi, abi_version) == 0, "abi_version must stay the first member: the reader reads it before the layout is trusted");

/**
 * @brief Answers whether this host may use a backend module that reported @p abi.
 *
 * @details
 * - ONE RULE: the revisions are EQUAL.
 *   A newer or an older revision is refused the same way, because the question ("does this module's compiled view of
 *   the SDK match mine?") has no "close enough" answer.
 * - A null pointer (no handshake at all) is incompatible too: a module built before this rule existed cannot say what
 *   it expects, and guessing is exactly what the rule replaces.
 * - This is the host's half of the rule, and it is public so a host that loads backend modules itself (its own
 *   `dlopen`, a package manager, a test) asks the same question the registry asks instead of inventing a second one.
 *
 * @param abi What a module reported through `vineRenderBackendAbi()`, or null when it reported nothing.
 * @return true when the module may be used; false when it must be rebuilt against this SDK.
 */
inline bool isRenderBackendAbiCompatible(const RenderBackendAbi* abi) noexcept
{
    return abi != nullptr && abi->abi_version == VN_RENDER_BACKEND_ABI_VERSION;
}

VN_GRAPHICS_NS_END

/**
 * @brief Export visibility for a backend module's handshake entry point.
 *
 * @details
 * - A backend module exports one C entry point whatever it was built with (`vineRenderBackendAbi`), so a loader can
 *   ask "which SDK were you built against?" before it calls anything the module declares.
 *   That is the MODULE's own export (a plugin's, not the library's), which is why it is not `VN_GRAPHICS_API`.
 */
#if defined(_WIN32) || defined(_WIN64)
#    define VN_RENDER_BACKEND_EXPORT __declspec(dllexport)
#else
#    define VN_RENDER_BACKEND_EXPORT __attribute__((visibility("default")))
#endif

extern "C"
{
    /**
     * @brief ABI handshake: what the backend module was compiled against.
     *
     * @details
     * - THE ONE ENTRY POINT A LOADER MAY CALL BEFORE IT TRUSTS THE MODULE: a C signature with no C++ type in the call,
     *   so it resolves and answers even when the module's C++ headers are older than the host's.
     *   Everything else the module declares is read only after isRenderBackendAbiCompatible() accepted the answer.
     * - Defined exactly once per backend module by VN_DECLARE_RENDER_BACKEND_ABI(); a module that does not define it
     *   is refused as "built before this handshake existed" rather than called into.
     *
     * @return The module's build description; never null.
     */
    VN_RENDER_BACKEND_EXPORT const vn::graphics::RenderBackendAbi* vineRenderBackendAbi();
}

/**
 * @brief Defines a backend module's ABI handshake.
 *
 * @details
 * - Use it EXACTLY ONCE per backend module, next to the registration that hands the factory to
 *   `RenderBackendRegistry::registerFactory`.
 *   One definition per module is what makes the answer the module's own compile-time value, rather than whatever a
 *   shared inline definition happened to resolve to at load time.
 * - The returned value is a static of the module, so it outlives every use and a loader may keep the pointer.
 * - A module that registers a backend and does not define this is refused with `engine.backend.abi_missing`, which is
 *   the answer a library built against an older SDK gets - not a crash.
 *
 * Usage:
 * @code
 * VN_DECLARE_RENDER_BACKEND_ABI()
 * @endcode
 */
#define VN_DECLARE_RENDER_BACKEND_ABI()                                                                                                                        \
    extern "C" VN_RENDER_BACKEND_EXPORT const vn::graphics::RenderBackendAbi* vineRenderBackendAbi()                                                           \
    {                                                                                                                                                          \
        static const vn::graphics::RenderBackendAbi s_abi{ VN_RENDER_BACKEND_ABI_VERSION, VN_GRAPHICS_VERSION };                                               \
        return &s_abi;                                                                                                                                         \
    }
