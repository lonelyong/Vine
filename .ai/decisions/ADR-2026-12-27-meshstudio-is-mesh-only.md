# ADR-2026-12-27: MeshStudio is mesh-only; B-rep belongs to BrepStudio

- Status: accepted (landed: the single-shape B-rep read path, topology-map payload, B-rep display/selection modules and
  their dependencies are removed from MeshStudio; `MESHSTUDIO_KIT_ABI_VERSION` moves 4u → 5u)
- Date: 2026-12-27
- Related: `../design/meshstudio.md`, `../design/meshstudio-editing.md`, `../design/brepstudio.md`,
  `../design/brep-source.md`, `../design/brep-display.md`, `../design/models-subset.md`,
  `../design/appfw-selection.md`, `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`,
  `../decisions/ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md`,
  `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`

## Background

MeshStudio carried the first B-rep path: its `model` document type registered a backend-gated `step` reader, its kit
called `vn::brepio::BrepLoader` and `vn::brep::tessellateToModel()`, its `ModelDocument` and payloads paired a
`models::Model` with an optional `brep::TopologyMap`, and its product plugin owned a second B-rep display stack
(`ModelDisplay`/`ModelElements`, face/edge selection domains, split face/edge scenes with depth/line state, `Ctrl+A`
select-all and per-placement partial overlays). It linked `vn::Brep` and `vn::BrepIO` and exposed STEP precision
configuration keys.

BrepStudio now owns the complete B-rep flow: the editable stable-id `Assembly`/`Part`/`Body` source, XCAF product-
structure reading and STEP writing, immutable body revisions with stable element ids, planar face edits, the
assembly-aware `TessellatedAssembly` projection and its own product display (`BrepScene`/`BrepDisplayMap`/
`BrepSelection`/`BrepHighlight`/`BrepPickTool` over occurrence paths and per-body topology maps). Its mesh export
covers selected occurrences, bodies and faces.

Keeping the MeshStudio path leaves two owners of B-rep file formats, two B-rep viewers with incompatible address
models (flat revision-local ordinals versus occurrence-qualified stable ids), and a mesh product whose kit and plugin
depend on the B-rep backend. Every B-rep file or viewer change has to land in both products or drift.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep MeshStudio's single-shape STEP/IGES/BREP read path | No removal work; existing MeshStudio users can still inspect a single solid | Two owners of B-rep formats and two B-rep viewers; every B-rep change lands twice; MeshStudio depends on OCCT/BrepIO; conflict with the separate-product decision (`G1`, `G5`, `G13`) |
| B. Remove file registration but leave topology-map payload/display/selection modules in MeshStudio | Smaller diff; keeps a future B-rep hook | No consumer for element selection/edge scenes/topology pairing; a dead capability and `brep` dependency remain in a mesh product (`G8`, `G5`, `G13`) |
| C. Extract a shared product B-rep viewer between MeshStudio's ordinal modules and BrepStudio's assembly modules (`BS2`) | One viewer implementation for both products | Their address models, ownership (per-body maps + occurrence paths) and edit/retarget rules cannot converge without a lowest-common-denominator abstraction; after option D there is only one B-rep product (`G8`, `G1`, `G7`) |
| D. Make MeshStudio mesh-only and leave B-rep product display in BrepStudio; keep generic model/topology-map/chunk foundations in the shared libraries | One owner per product and format; MeshStudio's kit and plugin depend only on mesh/model modules; generic display stays shared where it is truly generic | Removes a shipped MeshStudio capability and changes the kit SDK/ABI; old MeshStudio B-rep tests and design text are deleted or repointed | |

## Decision

Choose **D**:

1. **MeshStudio owns mesh formats only.** The `model` document type registers `vn::meshio`'s formats. STEP, IGES and
   BREP are BrepStudio's `brep` document type, read and written through `brepio` and the `brep` source layer; MeshStudio
   does not claim their suffixes, registers no B-rep format, exposes no STEP precision settings and keeps no B-rep
   document state. The old `meshstudio.step.deflection`/`meshstudio.step.angle` keys are removed with that path;
   BrepStudio's `brepDisplayOptions()` is the single tessellation-options owner today (default precision, edges on); a
   configurable-precision UI is not introduced in this round (`G8`: it waits for a concrete user request).
2. **The MeshStudio kit is topology-free and B-rep-free.** `meshstudio::Kit` links `vn::Models`, `vn::MeshIO` and
   `vn::Progress` publicly and `vn::Geom` privately, with no `vn::Brep` or `vn::BrepIO` edge. `kit::loadModel()` returns
   `vn::io::Result<vn::sptr<vn::models::Model>>`; the `TessellationOptions` overload is removed. A B-rep suffix answers
   `IoError::Unsupported` from the mesh loader's format table before any file work.
3. **One payload value for the mesh model.** `ModelDocumentPayload` and the plugin-private `LoadedModelPayload` carry
   `display_name` and `sptr<models::Model>` only. `ModelDocument`, `ModelRead`, `ModelDocumentOpeners` and
   `reload_document` drop the paired topology-map slot, `revision()`, `TopologyUpdate` and the topology-map validity
   check. `ModelDocument::commitChange()` is the one plain edit announcement. `partCount()` returns to the
   topology-free entry count.
4. **MeshStudio's product view is a mesh view.** `ModelDisplay.hpp` and `ModelElements.hpp` are deleted.
   `ModelScene` builds one opaque root from `graphics::sceneFromModel()` and records the node table plus a
   `{geometry, node, entry}` placement per leaf; `ModelSelection` has only `Part` and `Triangle` domains, composing
   `appfw::SelectionDomainState`/`SelectionSet`; `ModelHighlight` keeps node material bindings and triangle overlays and
   drops element highlight planning; `ModelRenderView` has no face/edge scenes, line picking, `Ctrl+A` element
   selection or element selection API; `ModelStructurePanel` switches `Part`/`Triangle` with keys 1-2; and
   `export --scope selected` supports selected node subtrees and triangles only.
5. **The generic B-rep display foundations stay where they are.** `models::Model` remains topology-free;
   `brep::TopologyMap`, chunk entries, `tessellateToAssembly()`'s structured projection, lazy per-draw BVH picking
   and `graphics::Picker`'s line query remain library/graphics capabilities used by BrepStudio; the temporary
   single-shape `TessellatedModel`/`tessellateToModel()` pair is removed by
   `ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`. BrepStudio's product display and selection are
   designed in `brepstudio.md` and `brep-source.md`; `brep-display.md` states the shared foundation and points to them.
   Backlog `BS2` (shared product B-rep viewer extraction) is deleted because there is no second B-rep product viewer to
   converge with.
6. **ABI and migration.** `MESHSTUDIO_KIT_ABI_VERSION` moves from 4u to 5u: `loadModel()`'s signature/return layout
   and `ModelDocumentPayload`'s layout changed. The removed/changed symbols are pre-release product SDK surface; every
   consumer of `meshstudio::Kit` rebuilds. Plugin-private MeshStudio changes require a plugin rebuild only; the
   framework plugin ABI is unchanged. This partially supersedes the MeshStudio `ModelDocument` paired-slot clauses of
   `ADR-2026-12-25-brep-topology-is-a-model-sidecar`; that ADR's generic model/topology-map/chunk/picking decisions and
   `brep`'s per-body use remain.

## Consequences

- Good:
  - One owner for B-rep formats, source editing and B-rep product display: BrepStudio; MeshStudio is again a mesh
    viewer/processor with a single model shape and no B-rep backend dependency.
  - The MeshStudio kit/plugin link line states the product boundary; a B-rep dependency appearing there is a build
    finding rather than an accident.
  - `ModelDocument`/payloads lose the second value and revision token, so there is no stale paired sidecar to keep
    valid across mesh edits; `generate_normals` and other edits share one commit path.
  - MeshStudio selection domains shrink to the two the product actually owns, while BrepStudio keeps the richer
    occurrence/body/element domains over stable source identities.
  - The generic display pieces (`SceneBuild`, `TopologyMap`, chunked entries, lazy BVH, line picking) keep one home and
    one consumer contract without carrying a mesh product's private display map.
- Bad / cost:
  - MeshStudio can no longer open STEP/IGES/BREP; a user needing B-rep inspection uses BrepStudio (`brepstudio`
    supports readable STEP/IGES/BREP and STEP save). The old per-open precision keys are gone; if users need
    configurable B-rep tessellation precision, it is added to BrepStudio's display options/settings, not revived in
    MeshStudio.
  - `meshstudio::Kit` consumers must rebuild and adapt to `ModelDocumentPayload` losing `topology_map` and
    `loadModel()` returning a model handle instead of the former paired B-rep tessellation result.
  - The old MeshStudio B-rep suites are deleted; the BrepStudio suites cover B-rep element display/selection and
    MeshStudio's `ModelSceneTest`/`ModelSelectionTest` cover the remaining mesh scene and selection contract.
  - If a future mesh product genuinely needs B-rep display, it must build over BrepStudio's source/projection model or
    reopen a design with a concrete consumer; a hidden MeshStudio side path is not a shortcut.
- Trigger to revisit:
  - A product must display both mesh and B-rep documents in one view with one selection model, or a second B-rep
    product viewer appears (reassess a shared product viewer with that concrete consumer).
  - A mesh format needs a topology sidecar stronger than `SceneBuild::leaf_entries` for mesh-only selection; extend the
    generic mesh model/display contract rather than restoring B-rep vocabulary to MeshStudio.

## Evidence

- B-rep ownership and full flow: `.ai/design/brepstudio.md` 2.2-2.6, `.ai/design/brep-source.md` 2.2-2.8; tests
  `tests/test_brepstudio`, `tests/test_brepio`, `tests/test_brep`, `tests/test_gui/BrepStudioTest.cpp`,
  `tests/test_gui/BrepSelectionModelTest.cpp`.
- Mesh-only removal: `src/apps/meshstudio/kit/CMakeLists.txt` (no `vn::Brep`/`vn::BrepIO`),
  `src/apps/meshstudio/plugins/meshstudio/CMakeLists.txt`, `src/apps/meshstudio/kit/sdk/meshstudio/kit/Operations.hpp`
  and `ModelDocumentPayload.hpp`, `src/apps/meshstudio/plugins/meshstudio/src/ModelDocument.hpp`, `ModelRead.hpp`,
  `ModelScene.hpp`, `ModelSelection.hpp`, `ModelHighlight.hpp`, `ModelRenderView.hpp`, `ModelStructurePanel.hpp`,
  `commands/ExportCommand.cpp`.
- Removed units: `ModelDisplay.hpp`, `ModelElements.hpp`, `ModelStepFormat.hpp`,
  `tests/test_gui/MeshStudioStepTest.cpp`, `tests/test_gui/BrepSelectionTest.cpp`,
  `tests/test_gui/ModelElementsTest.cpp`.
- Replacement coverage: `tests/test_meshstudio/MeshOperationsTest.cpp`
  (`DoesNotClaimBrepFileExtensions`), `tests/test_gui/ModelSceneTest.cpp`, `tests/test_gui/ModelSelectionTest.cpp`,
  MeshStudio suites in `tests/test_gui/MeshStudio*Test.cpp`.

## Correction (appended 2026-12-27)

The mesh-only boundary stands. Two implementation details in point 3 and the consequences above were superseded the same day:
`MeshDocumentPayload` is now `meshstudio::kit::MeshDocumentPayload`, the one content payload and opener for the `mesh`
document type, and the plugin-private `LoadedModelPayload` plus the other legacy payloads are removed; the document
type id is `mesh` and the product types use the `Mesh*` prefix (`ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`).
`OperationResult::implemented` was also removed and cancellation made atomic (`ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`).
