# ADR-2026-12-20: backend mechanisms belong to the backend — the SDK defines the contract, the backend implements its own device state

- Status: **accepted and implemented** (2026-12-20).
- Date: 2026-12-20
- Scope: placement of the mechanism units that lived in `sdk/vine/graphics/` and `src/viz/graphics/src/`:
  `FrameGate`, `DeviceClock`, `FrameTimeline`, `RetirementQueue`, `TargetPlan`, `DiagnosticDraft` and the
  pipeline-key half of `DrawState`, now under `gfx_backend_vk/internal`; `LoadOp` / `StoreOp` / `AttachmentOps`
  stay in the SDK (`AttachmentPolicy.hpp`); the gates, tests and documents that describe them.
- Supersedes: the placement half of [ADR-2026-11-23](ADR-2026-11-23-retiring-the-reference-backend.md) D1
  ("a promise keeps a mechanism in the SDK").
- Related: [ADR-2026-11-16-no-backend-half](ADR-2026-11-16-no-backend-half.md),
  [ADR-2026-11-18-seam-identity-is-a-property-not-a-namespace](ADR-2026-11-18-seam-identity-is-a-property-not-a-namespace.md),
  `graphics-architecture.md` 2.9, `vk-backend.md` 4.3.

## Background

On 2026-11-23 the reference backend retired and the shipped backend was `gfx_backend_vk` alone.
ADR-2026-11-23 D1 changed the seam entry condition from "both backends use it" to "the family-neutral
implementation of a promise a host can observe" and kept eight mechanism headers in the SDK: `FrameGate`,
`DeviceClock`, `FrameTimeline`, `RetirementQueue`, `Readback`, `DrawState`, `TargetPlan` and
`DiagnosticDraft`. Its argument was that a host-readable promise is true only when the mechanism has one
implementation instead of one per backend.

Measured after that decision:

- the engine and the SDK (`src/viz/graphics/src`) call none of the seven backend-side mechanisms; the only
  callers are `gfx_backend_vk` and `tests/BackendSeamTest.cpp`. The host-side vocabulary inside `DrawState.hpp`
  (`LoadOp` / `StoreOp` / `AttachmentOps`, used by `AttachmentPolicy`) was the only part the engine read;
- the mechanisms describe one backend's device state: which thread holds a gate (the engine already has its own
  exclusion in `FramePump::Build`), the submission and completion sequence, the park of deferred releases, a
  target instance's rebuild decision, a compiled pipeline's identity, a refusal accumulator (the engine already
  has its own builder in `EngineDiagnostics::engineProblem`). The subject is the backend's state machine, not the
  host's model (`G13` / `G14`);
- the "one implementation" premise was doing a job that the contract already does: a promise stated in an SDK
  header and read through a host value (or checked by a conformance test) is true for every backend that
  implements it. Sharing a C++ body prevents drift; it is not what makes the sentence true. The tree already
  carries independent implementations of analogous rules (`FramePump::Build` beside the backend gate;
  `EngineDiagnostics::engineProblem` beside the refusal draft);
- exporting them from libGraphics turned backend policies into public ABI (`check_export_annotations.py` listed
  the mechanism files, and `check_backend_abi.py` froze `DrawState.hpp` in the contract closure), and the
  mechanism names in public prose were a residue of the same placement (`G7` / `G10`).

## Decision

1. **The SDK defines the contract; the backend implements its device state.** A type or function lives in
   `vine/graphics/` when its fact is the host's or the model's: the interfaces (`RenderBackend` / `RenderDevice` /
   `RenderFrameExecutor` / `PresentTarget` / `WindowPresentTarget` / `RenderBackendFactory` / `BackendAbi`), the
   values crossing the seam, the host model and its resolution rules (`resolveRenderState` /
   `applyStateDefaults`), the compiled frame value, the bytes a readback returns (`Readback.hpp`), and the layout
   of the SDK's own GLSL blocks (`ShaderAbi.hpp` / `DrawAbi.hpp` / `LightAbi.hpp` / `MaterialAbi.hpp` and their
   packing functions). A mechanism that computes one backend's device state belongs to that backend.
2. The seven units move into `gfx_backend_vk/internal` (headers in `include/vine/backend_vk/internal/`, sources
   in `src/internal/`), in namespace `vn::backend_vk`, with `VN_BACKEND_VK_API`. Their unit tests move from
   `tests/BackendSeamTest.cpp` to `tests/test_vk/BackendMechanismTest.cpp`.
3. `LoadOp` / `StoreOp` / `AttachmentOps` stay in the SDK (`AttachmentPolicy.hpp`): `AttachmentPolicy` is a
   host-authored `PassDesc` value. `Readback.hpp`, the shader ABI headers and packers, and
   `StateResolution.hpp` / `RenderState.hpp` stay for the same reason — their facts are the host's model, the
   returned bytes, or the shader layout the SDK owns.
4. `tests/BackendSeamTest.cpp` keeps only the SDK contract-value cases (`CoreReadbackTest`); the backend
   mechanism cases move to `test_vk`.
5. `scripts/check_include_hygiene.py` drops `SEAM_HEADERS` / `SEAM_DOCS` and keeps `SEAM_SHARED_HEADERS` as the
   measured set of SDK contract headers the shipped backend includes directly.
   `scripts/check_export_annotations.py` lists only `Readback`.
   `scripts/check_backend_abi.py` drops `DrawState.hpp` from its seeds; `VN_RENDER_BACKEND_ABI_VERSION` bumps to
   38u in the same change (no crossing value layout or virtual slot moved — the frozen closure lost the
   mechanism types and attributes the attachment enums to `AttachmentPolicy.hpp`).
6. The host-observable promises stay in the contract headers and in the report values a host reads: one frame
   at a time per executor with a re-entrant host verb refused, the completion watermark, a release scheduled
   rather than synchronous, readback refusal classified before a wait, `RenderDiagnostic`'s shape and code
   identity, `PrepareReport::pipelines` keeping a resize from recompiling. Public header prose names no
   backend-internal unit (`graphics-architecture.md` C4).

## Rejected options

| Option | Why not |
|---|---|
| Keep the eight by the promise rule (status quo) | The rule keeps backend state machines on the host SDK's public surface and in its export table. The promise is in the header and the host-readable value; the implementation is not what makes it true. `G8` asks for a consumer of the public promise, and the SDK has none for these implementations. |
| Re-create a "backend half" directory or install component (`VineGraphicsBackendSdk`) | ADR-2026-11-16 deleted exactly that: one boundary expressed in a directory, a guard, an install component and a file list. The property worth keeping is the dependency direction, not a path. |
| Put the mechanisms in a separate backend-helper library now | Today only one backend exists and it compiles its sources into its own module; a library with one consumer is a pre-built abstraction (`G8`). If a second backend appears and the duplication is measured, lifting a mechanism back into the SDK (or a backend-facing helper module, not the host contract) is a move, decided then by evidence. |
| Keep the mechanism headers in the SDK but stop exporting them | The headers would still be installed and present the mechanism as framework vocabulary (`G12`); the export list is the SDK's contract boundary, not a hiding place. |

## Consequences

**Good**

- The public SDK is the contract: interfaces, values, host model, readback layout and shader ABI. The export table
  and the ABI-frozen closure shrink; backend policy churn (threading policy, retirement window, rebuild
  heuristics) is plugin-local (`G5` / `G10`).
- A new backend implements the interface and the contract values; it is not asked to link a toolkit whose
  mechanics encode another family's model. Its deliverable is measured by the same contract-level tests and
  report values.
- Header placement follows the fact's subject (`G12` / `G13` / `G14`): a reader of `vine/graphics/` sees what a
  host reads, not one backend's state machine.

**Bad / cost**

- Uniformity across future backends is no longer guaranteed by construction: the frame-gate policy, watermark
  derivation, retirement window and target-plan rule live in the conformance suite and the report values
  (`FrameReport::locking`, `RetentionStats::device_waits`, `PrepareReport::pipelines`) instead of one shared C++
  body (`G6` becomes a contract + tests, as it already is for engine promises).
- `SEAM_SHARED_HEADERS` can no longer be derived from "a mechanism the backends share"; it now records the
  contract surface the shipped backend includes directly.
- A future second backend may duplicate the mechanisms first; sharing is a later decision with a real trigger.

## Implementation status

Landed 2026-12-20: the seven units and their sources moved into `gfx_backend_vk/internal`; `LoadOp` / `StoreOp`
/ `AttachmentOps` moved to `AttachmentPolicy.hpp`; `tests/test_vk/BackendMechanismTest.cpp` owns the mechanism
cases and `tests/BackendSeamTest.cpp` keeps the readback contract values; `BackendAbi.hpp` states 38u;
`check_include_hygiene.py`, `check_export_annotations.py`, `check_backend_abi.py` and `backend_abi_baseline.txt`
are updated; `graphics-architecture.md` 2.9, `docs/guides/graphics-backends.md` 5 and `vk-backend.md` 4.3 state
the new boundary.
