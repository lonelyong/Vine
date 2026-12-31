# ADR-2026-12-31: Content release is a typed void verb with no outcome

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-content-lifecycle.md` 2.4 / 3.1 F1 / 4.1 / 5.1 C3 / 5.2 R1,
  `../design/vk-backend.md` 2.6 / 4.1, `../design/graphics-architecture.md` 2.24;
  `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp`, `RenderEngine.hpp`,
  `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/Device.hpp`,
  `src/plugins/gfx_backend_vk/src/internal/Device.cpp`.

## Background

`RenderDevice::releaseContent(rptr<const Object>)` returned `bool`, and its `false` answer folded four unrelated
situations into one value: the object was null, the object was not content (a `Scene`, a `Light`, a material had no
residency), the device was not initialized, or the (then-removed) backend could not park safely. The two `Buffer`
overloads returned `bool` for the last two only. Callers could not act differently on those causes: an unrecognized
object is a caller bug, and an uninitialized device or an engine with no device bound has no GPU residency to release.
The backend also had to `obj_cast` the Object to the three concrete kinds at every release call, repeating a dispatch
the C++ type system already knows at the call site. The old `bool` tests (e.g. release-and-count in
`MultiSessionTest`, refusal of a `Scene` in `ResidencyTest`) were asserting an outcome no host workflow consumed.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `bool` and document one meaning only | No API change | Still folds non-content/null/uninitialized into one value; backend type dispatch remains; callers keep a value they cannot act on (`G4`) |
| B. Add a `ReleaseContentOutcome` (`Released` / `NotContent` / `DeviceNotReady` / `CannotPark`) | Every cause named | The two "failures" are not states a host can fix: a non-content object cannot become content by retrying, an uninitialized device has nothing resident, and the current backend always parks; an outcome adds a vocabulary with no consumer (`G8` / `G10`) |
| C. **Typed reference overloads returning `void`: `Geometry` / `ShaderProgram` / `Texture` plus the two `Buffer` references; uninitialized device and no device are no-ops** | Non-content and null are compile-time impossible; no runtime dispatch; release is total/idempotent; the vtable has one slot per content kind; matches `releaseRenderTarget` / `releasePass` returning `void` | Public API and vtable change: ABI moves to 47u; callers holding a generic `Object*` must name the concrete content they hold (`G13` / `G4`); tests that asserted `false` simplify |

## Decision

Chose **C**.

1. `RenderDevice` declares:
   ```cpp
   virtual void releaseContent(const Geometry& geometry);
   virtual void releaseContent(const ShaderProgram& program);
   virtual void releaseContent(const Texture& texture);
   virtual void releaseContent(const vn::Buffer<float>& buffer);
   virtual void releaseContent(const vn::Buffer<std::uint32_t>& buffer);
   ```
   each with a no-op default (a device that keeps no content residency has nothing to release). `RenderEngine`
   mirrors the same five overloads returning `void` and forwards to its device; no device bound is a no-op.
2. The backend's `Device` overrides the three content kinds directly (no `obj_cast` dispatch) and returns `void` for
   the two buffer references too. A device that is not initialized returns without touching the caches: it has no
   residency. A content value whose cached revision nobody described has nothing resident and is accepted as a no-op;
   the call never fails for a non-contract reason.
3. Null and non-content are unrepresentable at the typed boundary (`const Geometry&`, etc.; the `Buffer` overloads
   were already references). `releaseContent(nullptr)` and `releaseContent(scene)` no longer compile rather than
   returning `false`. A backend that wants to reject an invalid state reports through its own diagnostics, not a
   result this verb's callers cannot act on.
4. `Material` / `MaterialInstance`, `Scene`, `Light` and node objects have no overload and keep no release state;
   materials have no per-material GPU table (`graphics-content-lifecycle.md` 2.5).
5. The stale "session has not learned its in-flight count" clause is removed from the contract: the shipped backend's
   retirement park accepts every release; if a future backend acquires a retryable parking precondition, that is a new
   verb/outcome for that backend's own capability, not a silent `false` in this one.

## Consequences

- Host code calls `engine->releaseContent(*program)` / `device->releaseContent(*geometry)` / `*(*texture)` with a
  concrete content type; a generic `Object*` must be resolved by the host, keeping the typed ownership boundary.
- Every release call is idempotent and total for a live value; a release on a shut device or an engine with no device
  is a no-op, while `prepareFrame` / `frameReport` continue to state `NotReady` explicitly.
- The `Object`-pointer dispatch and the `not content` refusal branch disappear from the backend; the Object metatype
  is no longer used as a release channel (`graphics-architecture.md` 2.24 updated).
- `VN_RENDER_BACKEND_ABI_VERSION` moves to 47u because the vtable layout changes (one Object slot becomes three
  typed slots); the baseline line is appended.

## Evidence

- `HeadlessBackendTest.TheEngineForwardsAContentReleaseToItsDevice` (all three typed overloads forwarded; no device is
  a no-op), `VkResidencyTest.*` release cases updated to typed calls, `VkMultiSessionTest` release-while-recording
  cases, `VkBuiltinProgramTest` / `VkResidenceWireTest` / `VkStreamSharingTest` release cases; `test_vk` 442 passed /
  1 skipped, `test_graphics` 949/949; ABI gate at 47u.
