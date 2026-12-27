# ADR-2026-12-27: the MeshStudio document is a `mesh` with one payload and node vocabulary

- Status: accepted (landed; `MESHSTUDIO_KIT_ABI_VERSION` 5u -> 6u)
- Date: 2026-12-27
- Related: `../design/meshstudio.md`, `../design/meshstudio-editing.md`, `../design/meshstudio-reload.md`,
  `../design/appfw-selection.md`, `../design/brep-display.md`,
  `ADR-2026-12-27-meshstudio-is-mesh-only.md`,
  `ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`,
  `ADR-2026-12-22-a-document-format-is-a-registered-codec.md`

## Background

After MeshStudio became mesh-only, its product code still spoke three overlapping vocabularies:

1. **Document subject.** The product owns the `model` document type and classes named `ModelDocument`, `ModelScene`,
   `ModelSelection`, `ModelHighlight`, `ModelPickTool`, `ModelRenderView` and `ModelInfoPanel`. In this repository
   `models::Model` is the generic node-tree data type; naming the product's document and view after it made the
   product subject read like the generic container, while the sibling BrepStudio names its subject with its domain
   (`BrepDocument`, `BrepScene`, `BrepRenderView`). The type id `model` was similarly generic next to `brep`.
2. **Part alias.** The model has three levels with existing names in `models::Model`: a **node** (structure and
   placement), an **entry** (mesh plus material), and a **triangle** (entry-local ordinal). The product called both
   nodes and entries "parts": `partCount()` counted mesh entries, `SelectionDomain::Part` selected a node, the merge
   command flattened a node subtree, and the structure panel labelled node rows `Part`. A reader could not tell which
   "part" a number or a command named.
3. **Payload doors.** `ModelDocumentPayload` (the kit SDK payload) coexisted with three plugin-private payloads
   (`MeshPayload`, `MeshFilePayload`, `LoadedModelPayload`) and four opener registrations. After the format registry
   owned file reading and the shell's `open_document` owned the worker flow, the three private payloads had no
   producer in a shipped path; they existed only in tests and kept duplicate document doors. A shipped test command
   (`open_test_model`) was another production-visible test seam.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep the `model` type and legacy payloads; fix only bugs | Smallest diff; tests keep old names | Two subjects and two vocabularies in one product; generic `Model` and product `ModelDocument` stay confused; three dead payload paths and four openers remain (`G1`, `G8`, `G12`) |
| B. Rename only the document class and leave type id/domain labels | Less churn in CLI/config | A half-renamed vocabulary still reads `model` vs `MeshDocument`; the old payload doors and "part" ambiguity remain (`G6`) |
| C. Make the subject `Mesh*`, the document type `mesh`, the vocabulary Node/Entry/Triangle, and consolidate to the SDK payload | One subject, one word per concept, one content door | Type id and product-internal class/file names change; out-of-tree `meshstudio::Kit` consumers rebuild; old tests/docs must be migrated |
| D. Keep separate payload types for memory/file/loaded flows but share one opener | Preserves old payload type names | Three payload types still express the same content, and a plugin can bypass the format read path; no consumer justifies them (`G8`) |

## Decision

Choose **C**:

1. **The document type is `mesh`.** `MeshDocument::kTypeId` is `u8"mesh"`; the open command and launched-file flow
   dispatch `type = "mesh"`. `MeshDocument` has one constructor `(display_name, model)`; the framework's format flow
   records the `DocumentSource` when a format opens the document, so the document class no longer carries an
   opener-only source constructor.
2. **Product types use the subject prefix `Mesh*`.** The product-internal classes are `MeshDocument`, `MeshScene`,
   `MeshSelection`, `MeshHighlight`, `MeshPickTool`, `MeshRenderView`, `MeshInfoPanel`, `MeshStructurePanel`,
   `MeshRead`, `MeshDocumentOpeners` and `MeshCommandSupport`. `meshstudio::Kit` keeps operating on the generic
   `models::Model` and its API names remain model-level (`loadModel`, `modelBounds`); only the document payload takes
   the product subject (`MeshDocumentPayload`).
3. **One vocabulary from the model.** A node is one structural placement, an entry is one mesh plus its material,
   and a triangle is an entry-local ordinal. `SelectionDomain::Node`/`SelectionGroup::Node` replace the mesh
   product's `Part` domain; `MeshDocument::meshCount()` counts entries (the info panel's "Meshes" row); the structure
   panel's combo and row header say "Node"; command descriptions and diagnostics say node. BrepStudio keeps its own
   `Part` vocabulary because `brep::Part` is a real source definition there.
4. **One content payload and one opener.** `meshstudio::kit::MeshDocumentPayload` is the only payload the `mesh`
   type opens and the only value its `content` callback and meshio formats exchange. The plugin registers the single
   `MeshDocumentPayload` opener; `openMeshDocument(display_name, model)` is the one acceptance door, called by
   `openMeshDocumentPayload()`. `MeshPayload`, `MeshFilePayload`, `LoadedModelPayload`, their metadata translation
   unit and their plugin registrations are deleted; file reading stays in the registered meshio formats through
   `readMeshFormatPayload()`.
5. **Test seams live in tests.** The shipped `open_test_model` command and its generator are removed from the
   plugin. Test mesh fixtures move to `tests/test_gui/TestMeshData.hpp`; tests build `MeshDocumentPayload` with
   `singleMeshModel()` when they need an in-memory document.
6. **Comments and UI text follow one language.** The product plugin's source comments are English (the kit and
   front-end comments already were); translated UI strings stay in the translation catalogue.

## Consequences

- Good:
  - A reader can tell the product subject (`Mesh*`, type `mesh`), the generic model (`models::Model`), and the
    three model levels (node, entry, triangle) without translating "part" by context.
  - There is one payload type, one opener and one format-read function; the document-creation path has no test-only
    or legacy branch.
  - The shipped product has no test-data generator command, and the test helper sits with the tests that own it.
  - `MeshSelection`, `MeshScene` and `MeshRenderView` expose Node/Triangle terms consistently with
    `models::Model` and `models::ModelSubset`.
- Bad / cost:
  - The document type id changes from `model` to `mesh`; installed callers/scripts and persisted recent entries
    using the old id must use `mesh` (pre-release product surface; no migration shim is kept).
  - Product-internal headers and class names change; every `meshstudio::Kit` consumer rebuilds for
    `MESHSTUDIO_KIT_ABI_VERSION` 6u (the payload type rename is part of that rebuild).
  - The removed `MeshPayload`/`MeshFilePayload`/`LoadedModelPayload` doors require an in-tree test or plugin to use
    `MeshDocumentPayload` or the format registry instead; no shipped consumer remains.

## Evidence

- Design: `.ai/design/meshstudio.md` 2.12, 2.13, 2.20, 2.22, 4.1-4.3, 5, 9.3; `meshstudio-reload.md` 2.2-2.3;
  `appfw-selection.md` 2.2/2.4.
- Code: `src/apps/meshstudio/plugins/meshstudio/src/MeshDocument.hpp`, `MeshDocumentOpeners.hpp`,
  `MeshStudioPlugin.cpp`, `MeshSelection.hpp`, `MeshScene.hpp`, `MeshRenderView.hpp`,
  `src/apps/meshstudio/kit/sdk/meshstudio/kit/MeshDocumentPayload.hpp`,
  `tests/test_gui/TestMeshData.hpp`.
- Tests: `tests/test_gui/MeshSceneTest.cpp`, `MeshSelectionTest.cpp`, `MeshStudioTest.cpp`,
  `MeshStudioStructureTest.cpp`, `AppShellDisplayTest.cpp`, `MeshStudioLaunchedFilesTest.cpp`;
  `tests/test_gui/OpenDocumentTest.cpp`.
