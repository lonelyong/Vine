# ADR-2026-12-25: B-rep topology map is a model sidecar, not a Geometry subclass or a Model field

- Status: accepted (implemented; the fixed-fixture benchmark and chunk-budget tuning remain in `../backlog/brep.md`)
- Status update (2026-12-29): the fixed 200,000-face benchmark and chunk-budget tuning landed; numbers and budget
  sweep are in `../memory/graphics.md`, and the only remaining item is the relative-span record copy in
  `../backlog/brep.md` item 3.
- Date: 2026-12-25
- Related: `../design/brep-display.md`, `../design/brep-operations.md` 2.12, `../design/meshstudio-editing.md` 2.1-2.2,
  `../design/graphics-geometry.md`, `../backlog/graphics.md` `T121`

## Background

`brep::tessellateToModel()` currently emits one `models::Model::Node` and one `Model::Entry` (`TriangleMesh`) per
triangulated B-rep face (`src/base/brep/src/Tessellation.cpp`). `graphics::sceneFromModel()` turns every entry into
one `Geometry` leaf, and the shadow pass in the default viewer draws every leaf again. A reported 7,000-face STEP
model with about 200,000 triangles therefore creates about 7,001 model nodes, 7,000 Geometry leaves and roughly
14,000 draws per frame, observed at about 8 FPS. The per-face draw and object overhead dominates; the triangle count
does not.

At the larger target of 200,000 faces and 200,000 edges, the same representation produces 200,000 `Model::Node`,
200,000 `Model::Entry` and 200,000 `Mesh` objects (each `Mesh` constructs five empty buffers before data is attached),
one future per face in `extractFaceBlocks()`, one row per node in the structure panel and one scene row per face.
The change also has to preserve the boundaries already fixed by the repository:

- `models::Model` is shared by mesh loaders, exporters, `SceneBuild`, the product kit and every model viewer. It is a
  generic asset structure (nodes, entries, meshes, materials), not a CAD topology container.
- `graphics::Geometry` is a channel set plus `Primitive` draws; the Vulkan backend consumes `GeometryDescription`,
  and picking reports `(geometry, primitiveIndex, triangleOrdinal)`. Deriving a geometry subtype changes neither the
  draw path nor picking, while putting B-rep identity into graphics.
- Selection is product/view state (design `graphics-interaction.md` 2.7); the framework has no selection type.
- Several alternatives were considered: keep one node per face and merge only at display time; add face/edge
  tables to `models::Model`; derive a B-rep `Geometry` subclass; or move the model into a slice arena/backend
  merge. Each fixes one symptom and breaks another boundary or leaves the model object count unbounded.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep one node/entry per face, merge only at display | Smallest first change; current `brep`/`meshstudio` contracts untouched | 200,000 model nodes/entries/meshes, per-face `Mesh` buffers, future/task and structure-panel blow-up remain; face identity stays coupled to a node (`G10`, `G9`) |
| B. New `BrepModel` class beside `models::Model` | B-rep vocabulary stays out of generic `Model` | Every loader, exporter, `SceneBuild`, kit operation and document must handle two model types or convert; two identities and two structures drift (`G1`, `G5`, `G6`) |
| C. Add `Face`/`Edge` tables to `models::Model` / `Entry` | One model type; face/edge available to any consumer | Pollutes the generic mesh model and every non-CAD loader/exporter with CAD topology; puts topology on the modelling type instead of the B-rep sidecar (`G13`, `G5`, `G6`) |
| D. Derive `BrepGeometry : Geometry` carrying face/edge identity | Face data close to the leaf | Backend still consumes `GeometryDescription`; picker still returns geometry + ordinal; subclass special-cases bounds/description/ABI and moves B-rep identity into graphics (`G13`, `G2`) |
| E. `models::Mesh` channels hold `BufferSlice` into a global arena, one mesh per face | Removes per-face buffer objects | Keeps 200,000 `Mesh` objects, couples edits/revisions to a shared arena, complicates export/validation and still needs per-face draws (`G10`, `G13`) |
| F. Render backend automatically merges buffers/draws | No content change; fewer bind/allocate calls | Backend does not own element identity, visibility, transforms, materials or selection; merging buffers does not remove per-draw plan/record work, and merging draws breaks picking/highlighting (`G2`, `G13`, `G8`) |
| G. Model stays generic; B-rep topology is a `brep::TopologyMap` sidecar paired with the model in one document slot; tessellation emits bounded chunk `Entry`s; display uses ordinary `Geometry` placements + product display map; selection/highlight in product | Keeps both generic boundaries; bounded draw/object count; face/edge selection independent of nodes; zero-platform changes for the render backend; stated invalidation rule | A second value (`TopologyMap`) and a revision token must be owned by one document slot and kept consistent by load/reload/edit; product must own a headless display map, bitsets and highlight state; `tessellateToModel()` behaviour and the read/count paths change (explicit migration, 9.3) |

## Decision

Choose **G**:

1. **`models::Model` stays generic.** Its contract remains a node tree referring to entries of `Mesh` + `Material`.
   No face/edge fields, no new model subtype, and no `BufferSlice` as the default `Mesh` channel representation.
   A large B-rep solid is one node whose `meshes` list references bounded chunk `Entry`s; "chunk" is a role of an
   ordinary entry, not a class. A chunk entry placed by two nodes produces two geometry leaves sharing its buffers.
2. **B-rep topology is a `brep::TopologyMap` sidecar owned by one paired document slot.** It owns ordered face and
   edge element-record tables for the B-rep solid; a table position is the element ordinal, and only tessellated
   elements carry an optional `ElementSpan { entry, first_ordinal, count, bounds }` (entry-local triangle/segment range and
   bounds). A record stores no coordinates, vertex/index buffers or duplicate index range (the span is derived from
   the element range). Loading/reload transport model plus optional topology map, and `ModelDocument` owns the pair
   as one atomic slot with its revision token; generic kit operations stay topology-free, and a product adapter
   updates or invalidates records. The kit reports only whether it changed the model, so a range-changing generic
   edit defaults to invalidation until a generic triangle/entry remap contract exists; `generateNormals` preserves
   records. A stale record is refused, never resolved to another revision's triangles.
3. **A placement is the draw unit of a chunk entry.** Each placement becomes one ordinary `graphics::Geometry` leaf
   sharing its entry mesh's buffers; `SceneBuild::leaf_entries` continues to record the `(node, entry)` row behind a
   leaf, while the leaf itself is the placement identity (the pair can repeat). Root-of-draw work is bounded by
   chunk count, not face/edge count. No display-side arena copy is required at the target scale;
   `AttributeChannel` slices remain the shared-buffer mechanism if a later display needs one. Face chunks are
   `Triangles`; edge chunks use `Lines` pairs and live in a product-owned forward-only scene/pass so they do not
   enter the shadow map.
4. **Selection and highlight live in the product.** Face/edge selection is a bitset over topology-map ordinals kept
   by the view, with one active pick kind so every command has one answer; `TriangleRef { entry, triangle }` keeps
   its current meaning. Visibility is the existing node/scene gate; an element is visible through a visible
   placement (no per-element filtered index stream is built now). Per placement, highlight is `None`, `All`
   (view-owned material binding preserving culling/alpha, zero extra draw/index copy) or `Partial` (one overlay
   sharing the placement's vertex channels). `Ctrl+A` selects all visible elements of the active kind and makes
   every affected placement `All`. No selection type is added to graphics and no per-element overlay is created
   for select-all.
5. **Picking stays on the generic scene picker and is lazy.** Face picking uses lazy per-chunk draw BVHs on demand
   plus the product display map; edges use a generic line/segment pick with viewport pixel tolerance and its own
   segment ordinal result. No load-time BVH over every triangle is built and the product does not duplicate ray
   intersection semantics; `ElementSpan::bounds` may later prefilter candidates but exact tests stay shared.
   Generic line picking is the only graphics capability this decision adds now (`Picker::pickLine` / `LineIntersectionResult`); a generic
   partition/batch builder is deferred until a second consumer exists (`backlog` `T121`).
6. **No `Geometry` subclass and no backend auto-merge.** The backend may pool/pack streams as an internal resource
   optimization, but it never owns model element identity or merges `Geometry`/draws. Generic geometry stays a
   channel set plus `Primitive`s.

## Consequences

- Good:
  - `models::Model` remains one generic structure for all mesh/B-rep consumers; non-BREP loaders, exporters,
    `SceneBuild` and editing paths are unaffected (`R7` in the design page).
  - Draw and scene-object counts are bounded by chunk count instead of face/edge count; a 7,000-face/200,000-triangle
    model stops paying 14,000 per-face draws, and 200,000 faces + edges become a bounded number of chunk
    placements.
  - Face/edge selection, multi-select and `Ctrl+A` address model topology independently of nodes; `Ctrl+A` recolours
    via material switch with no overlay storm, while placement sharing stays keyed by placements.
  - The render backend, `Geometry`, `RayIntersectionResult` triangle path and `SceneBuild` need no B-rep vocabulary;
    the only generic ability added is line picking (`Picker::pickLine` with its own segment-ordinal result) for edge
    selection.
- Bad / cost:
  - A second value (`brep::TopologyMap`) and a revision token must be owned by one document slot; every edit that
    changes topology must update or invalidate it, and generic kit operations must stay topology-free, so the
    document/product adapter carries the rule. This is complexity the repository did not have while face identity
    was a node index.
  - `tessellateToModel()`'s previous one-node/one-mesh-per-face contract changed; tests, documentation
    (`brep-operations.md` 2.12), `SceneBuild` expectations, the read/payload path, product part counts/panels and
    generic exporter line-mesh handling migrate together. This is a public behaviour change requiring the usual
    explicit approval and docs update.
  - Edge output uses `models::LineMesh` and generic line picking (`Picker::pickLine` / `LineIntersectionResult`),
    and a product-owned forward-only edge content/pass to avoid shadow casting; topology-map edge records exist
    with or without edge geometry.
  - The product owns a headless display/pick module, selection bitsets, highlight planner and lazy chunk-BVH
    dispatch; a second product with the same need will have to promote the generic partition/batch builder later.
- Trigger (when to reopen):
  - A measured picking bottleneck that the lazy per-chunk draw BVHs cannot satisfy (then evaluate a generic GPU ID
    pass with its integer-attachment/shader-ABI cost).
  - A second product needing element selection over batched geometry (then promote a generic
    partition/batch builder).
  - A B-rep model that needs vertex-level or adjacency queries beyond face/edge records (then extend the
    topology map, not `Model`/`Geometry`).

## Evidence

- Before this decision, per-face output: `src/base/brep/src/Tessellation.cpp` (`tessellateToModel()` loop creating one node/mesh per
  face), `src/base/brep/sdk/vine/brep/Tessellation.hpp` (`TessellationOptions` and doc contract), and
  `brep-operations.md` 2.12.
- Before this decision, per-face scene/object path: `src/viz/graphics/src/SceneBuild.cpp` (one Geometry leaf per entry),
  `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp` (node/triangle selection),
  `src/apps/meshstudio/plugins/meshstudio/src/ModelStructurePanel.hpp` (one row per node), and the measured 7,000-face /
  200,000-triangle model observed at about 8 FPS (reported with the task; the device/backend path is
  `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp` / `ContentPlanner.cpp`).
- Current read/count/export coupling: `src/apps/meshstudio/plugins/meshstudio/src/ModelRead.hpp` and
  `MeshStudioPlugin.cpp`/`ModelStepFormat.hpp` release `BrepShape` into a model-only read result and carry only a model
  through payloads; `ModelDocument.hpp` counts entries as document parts; `src/loaders/meshio/src/MeshExporter.cpp`
  throws on an unsupported mesh shape type. These were the doors the paired result and line-mesh family migrated.
- Existing boundaries: `graphics-interaction.md` 2.7 (no selection in framework), `meshstudio-editing.md` 2.1-2.2
  (model element address and view-owned selection), `graphics-geometry.md` 2.1-2.4 (Geometry/Primitive/BufferSlice
  ownership), and design page `brep-display.md` §2-§9 for the full argument and acceptance.
