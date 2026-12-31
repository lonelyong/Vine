# brep - runtime B-rep operations

> **Status**: current (all three interfaces, both branches and the OpenCASCADE bodies are in place; the backend branch
> is verified in a build with OpenCASCADE 8.0.2, see 9.1)
> **Last verified**: 2026-12-30
> **Scope**: `src/base/brep`: where the runtime operations on a B-rep live (tessellation into a model, building a
> solid from a primitive, and progress/cancellation of runtime operations) and what their contract is.
> Excludes the data definition of `BrepShape` (see `graphics-geometry.md` §3.5), STEP/IGES reading and writing (see
> `meshio-brepio-design.md`) and bounding boxes and OBBs (see `geometry-primitives.md`).
> **Sources**: `src/base/brep/sdk/vine/brep/Backend.hpp`, `src/base/brep/sdk/vine/brep/Tessellation.hpp`,
> `src/base/brep/sdk/vine/brep/Construction.hpp`, `tests/test_brep`.
> **Backlog**: `../backlog/brep.md`

## 1. Overview

### 1.1 Problem and background

A B-rep used to have only two halves in this repository:

- **Data**: `geometry`'s `BrepShape` holds a handle to the backend shape; the SDK only forward-declares `TopoDS_Shape`,
  it includes no OpenCASCADE header and links nothing.
- **Files**: `brepio`'s STEP/IGES reading and writing needs OpenCASCADE, links it PRIVATE and answers
  `IoError::Unsupported` when no backend is found.

What is missing is the third half: **runtime operations on the solid itself** (tessellating for rendering, building a
solid from a primitive, reading a solid into a model, booleans later). Fitting it into either existing half does not
hold up:

- Putting it in `geometry`: the base module would link OpenCASCADE from then on, every geometry consumer would pay for
  it, and backend vocabulary would appear in a public header.
- Putting it in `brepio`: that module is "read and save", while tessellation has nothing to do with files; it would also
  drag `Runtime`/`Crypto`/`IOBase` users in for the sake of one operation.

### 1.2 Goals

- Runtime B-rep operations have a home that depends on `geometry` alone.
- OpenCASCADE has exactly **one detection point**, and each of the two modules that needs it links it PRIVATE.
- Without the backend the interfaces still exist and behave deterministically: `hasBackend()` reports the build's
  capability and every operation returns an empty value.
- Building a solid from a parametric primitive lives with tessellation in `brep` and shares the same backend link: one
  primitive becomes a solid that can be tessellated and exported.
- A B-rep assembly/body projects into the generic `models::Model` structure the display path consumes - an expanded
  occurrence tree (a root assembly node plus one node per occurrence path) whose part-occurrence nodes refer to
  bounded face/edge chunk entries, paired with `AssemblyTopology` and per-body `brep::TopologyMap` sidecars - and
  directly into one `TriangleMesh`. Edges use the generic `models::LineMesh` family as independent line segments.

### 1.3 Non-goals

- No multiple backends and no plugin registry: OpenCASCADE is the only backend today (`G8`).
- No `Primitive` → mesh conversion: that is pure mathematics with zero dependencies and belongs to `geometry` (see
  `geometry-tessellation.md`), not here.
- Construction covers only the five primitives `geometry` defines: no solid from a mesh or a wireframe, and no booleans
  or sewing (`../backlog/brep.md`).
- Tessellation emits face and edge geometry only: B-rep vertex records or vertex selection are not part of this
  round.

### 1.4 Conclusion in one sentence

**Data belongs to `geometry`, files belong to `brepio`, operations belong to `brep`; the backend is detected once and
never enters a public header of `geometry`. Building a solid from a primitive, tessellating and reading it into a
model are the same kind of operation, and they share one module, one link and one failure representation.**

## 2. Design Points

### 2.1 Each module owns one stretch

| Module | Responsibility | Depends on | OpenCASCADE |
|---|---|---|---|
| `vn::Geometry` | shape data: `Shape` / `Mesh` / `Primitive` / `BrepShape` (a bare handle) | Math, Core | untouched |
| `vn::Brep` | runtime operations: tessellation into a model, `makeBrep`, editable source/assembly projection and edits, booleans later | Geometry, Models, Progress | optional, PRIVATE |
| `vn::BrepIO` | files: reading and writing STEP/IGES/BREP, including the XCAF assembly read | Brep (public source values), Runtime, Geometry, Crypto, IOBase | optional, PRIVATE |

`Brep` owns runtime operations and the editable source values; `BrepIO` depends on `Brep` because its public
assembly read returns the immutable `brep::Assembly` value. `Brep` does not depend on `BrepIO`, so the
dependency stays one-way (loaders above base). That satisfies `G1` (one boundary per responsibility) and `G5`
(an expected change stays inside the module). `Progress` is PUBLIC because runtime entries accept a
`vn::progress::ProgressRange` (`brep-source.md` 2.5); it is the base, dependency-free progress vocabulary.
The `XCAF` modules are linked PRIVATE only for the product-aware reader (`vn_link_opencascade(... XCAF)`); the
`FACE_EDIT` option links `TKFeat`/`TKShHealing` and their boolean dependencies for `brep::offsetFace()`
(`vn_link_opencascade(... FACE_EDIT)`); OCCT still never propagates to a consumer.

**Why `src/base` (G2, G5)**: the criterion is "the lowest layer that suffices", not "is there a third-party
dependency" - `crypto` in `base` pulls in wolfSSL, `iobase` builds zlib, `window` uses platform APIs, `crash` uses
dbghelp; the base has never been dependency-free, it is merely framework-free. `brep`'s consumers sit on both sides:
`brepio` (`loaders`) wants "primitive → STEP", `graphics` (`viz`) wants "B-rep → tessellation → display", and the
configuration order in `src/CMakeLists.txt` is `base → loaders → viz → fw → robotics → plugins → apps`. Put above
`loaders`, `brepio` would have to depend upwards; put inside `loaders`, the module name would describe operations as
files and would still drag in `Runtime` / `Crypto` / `IOBase`. `base` is the only layer that is below both consumers and
already holds its only dependency, `geometry`.

`core` sits at the very bottom of that picture (it links `vn::Global` only), so putting `brep` there writes a
`core → geometry` back edge (`G2`); opening a separate layer (say a new `cad` layer) would have one member today
(`G8`), so that upgrade comes together with `geometry` / `brep` / `brepio` when a second CAD-level module appears. There
is also a mechanical reason: `vn_add_library` globs a module directory `GLOB_RECURSE`, so nesting `brep` inside
`geometry`'s directory would let `geometry`'s source glob swallow it; siblings at one level are one target each.

### 2.2 One detection point, a private link

`cmake/VineOpenCASCADE.cmake` performs the single `find_package(OpenCASCADE CONFIG QUIET)` and offers
`vn_link_opencascade(target macro [BOOLEANS])`: it defines that module's own `VN_*_HAS_OCCT` and links the required OCCT
modules PRIVATE. Both modules call it; the top-level `CMakeLists.txt` includes the probe, because an imported target is
directory-scoped: run inside one module's CMakeLists, its targets would be invisible to the other module, which would
then fall back to plain `-l<name>` and pick the wrong configuration from a shared library directory.

PRIVATE is the point: a consumer of `vn::Brep` does not inherit OpenCASCADE (`G10` cares about real cost).

The `BRepPrimAPI_*` classes used by construction live in `TKPrim`, which joins the helper's base module list;
`BOOLEANS` (`TKBO` / `TKBool`) stays reserved for code that actually does booleans. `FACE_EDIT` adds
`TKFeat`, `TKShHealing` and the boolean modules `BRepFeat_MakePrism`/`ShapeUpgrade_UnifySameDomain` depend on
for the planar face offset edit; those libraries stay PRIVATE to `brep` and expose no boolean API.

Runtime deployment is part of the same helper: on Windows the OCCT runtime closure is copied next to the backend
targets (a build that points `OpenCASCADE_DIR` at an installed tree does not get vcpkg's applocal step). The closure
(`VN_OCCT_RUNTIME_DLLS`) is the `TK*.dll` modules plus, when OCCT was built with FreeType
(`OpenCASCADE_WITH_FREETYPE`), FreeType's runtime chain beside them (`freetype.dll` and its `libpng16` / `z` / `bz2`
/ `brotli` dependencies): `TKService` imports `freetype.dll` and the modules alone fail to load without it. On Unix
the backend targets keep the OCCT library directory in an inherited `DT_RPATH` (`-Wl,--disable-new-dtags`): the OCCT
modules carry no RUNPATH of their own, so a `DT_RUNPATH` there would resolve only the direct dependencies and leave
`TKShHealing` and the rest of the transitive modules unresolved. `CMAKE_BUILD_WITH_INSTALL_RPATH` is on project-wide,
so build and install trees share the one property; the `$ORIGIN` entries stay in front so the Vine libraries are
still found first.

### 2.3 Failure is an empty value, capability is a query

An operation does not return a `Result`: a failure is an empty handle, and "why empty" is answered by `hasBackend()` -
it is a build property, not the outcome of a call. Two precedents have the same shape: `brepio` distinguishes "no
backend" from "the file is broken" with an empty `supportedExtensions()`, and `graphics::geometryFromShape()` uses an
empty geometry for "cannot convert to a mesh".

It borrows neither `vn::io::Result` nor `IoError`: that vocabulary (`NotFound`, `PermissionDenied`, `IsADirectory` ...)
describes storage failures and has nothing to do with tessellation; borrowing it would also make an operations-only
module link `IOBase` for an error type. Nor does it invent an error enum: there are two failures today, and one of them
is a build property (`G4`, `G8`).

### 2.4 The contract holds without a backend

Without a backend the `#else` branch runs: `hasBackend()` answers false and every operation returns an empty value;
with a backend, each `VN_BREP_HAS_OCCT` branch does the real construction, tessellation or model conversion. The names
and signatures of every entry point do not change with the presence of the backend (`G9`): a caller writes one failure
branch, and `test_brep` compiles and runs in a build without OpenCASCADE too.

### 2.5 The output is a `TriangleMesh`, without a bounding box

Tessellation only answers "which triangles make up this solid": vertices and indices are in the solid's own space, with
normals when `compute_normals` is set. The bounding box and OBB are measured from the vertices by the caller with the
existing `Aabb::compute()` / `Obb::computePca()` - no second bounding-box algorithm is introduced (`G1`, `D4`).

### 2.6 Tessellation is not a member of `BrepShape`

Making it a member would put the implementation into `geometry`, which means letting the base module link OpenCASCADE
and letting `BrepShape.hpp` degrade from "forward-declares the backend type" to "depends on the backend". A free
function keeps the backend inside `brep` and `geometry` free of third parties (`G2`, `D1`).

### 2.7 Construction is the second operation, dispatched on `shapeType()`

- **What**: `brep::makeBrep(const geom::spatial::Primitive&) → sptr<BrepShape>`; there is one public entry
  point, and internally it dispatches on `shapeType()` to the per-type constructor (`Box` / `Sphere` / `Cylinder` /
  `Cone` / `Ellipsoid`).
- **Why**: `G1`, `G2`, `G6` - it is the same kind of "operation on a solid" as `tessellateToMesh()`, so it lives in the
  same module, shares one PRIVATE link and one failure representation; making it a virtual function of `Primitive` or a
  visitor would drag backend vocabulary and implementation into `geometry` (`D5`, the same reason as `D1`).
- **Boundary**: the dispatch is a closed set. A sixth primitive adds one branch here - that is `G9`'s price, paid to
  keep `geometry` third-party-free; the dispatch table has one home and does not scatter into every consumer (`G7`).

```mermaid
flowchart LR
    P["geom::spatial::Primitive<br/>Box / Sphere / Cylinder / Cone / Ellipsoid"] -->|"brep::makeBrep()"| B["geom::spatial::BrepShape"]
    B -->|"brep::tessellateToMesh()"| Tm["models::TriangleMesh"]
    B -->|"brepio::BrepExporter"| F["STEP / IGES"]
    A["brep::Assembly / Body"] -->|"brep::tessellateToAssembly()"| Md["models::Model + AssemblyTopology"]
```

### 2.8 The result occupies the primitive's local space (a size mapping table)

- **What**: the solid produced occupies exactly the local space the primitive describes, the same position as C1 - no
  placement, no scaling, no unit conversion.
- **Why**: `G4`, `G12` - a primitive given a size yields a solid of that size; the type name and the coordinate
  convention must be readable from each other.
- **Boundary**: placement belongs to the consumer (a `graphics::Node` transform, an assembly's pose), and `makeBrep`
  accepts no pose parameter (`D9`).

| Primitive | Local space | Backend construction | Exactness |
|---|---|---|---|
| `Box(w,h,d)` | centred on the origin, side lengths w/h/d | `BRepPrimAPI_MakeBox` (corner at `(-w/2,-h/2,-d/2)`) | exact |
| `Sphere(r)` | centred on the origin | `BRepPrimAPI_MakeSphere(r)` | exact |
| `Cylinder(r,h)` | axis = +Z, z ∈ [-h/2, +h/2] | `BRepPrimAPI_MakeCylinder` (axis point at z = -h/2) | exact |
| `Cone(r,h)` | axis = +Z, base at z = -h/2 with radius r, apex at z = +h/2 | `BRepPrimAPI_MakeCone` (base radius r, top radius 0, axis point at z = -h/2) | exact |
| `Ellipsoid(rx,ry,rz)` | centred on the origin, axis-aligned | a unit sphere + non-uniform scaling (`BRepBuilderAPI_GTransform`, a diagonal `gp_GTrsf`) | approximate |

### 2.9 The ellipsoid is approximate, the other four are exact

- **What**: OpenCASCADE has no three-axis ellipsoid primitive (its ellipsoid surface is only a surface of revolution
  about Z, with two equal semi-axes), so a three-axis ellipsoid can only come from non-uniform scaling and its faces
  become B-splines.
- **Why**: `G4`, `G10` - rather than pretend to be exact, write "the only approximate one" into the contract: its
  boundary and volume match the analytic values within the transform tolerance only.
- **Boundary**: the approximation affects the geometric representation, not the topology (it is still a closed solid);
  `Box` / `Sphere` / `Cylinder` / `Cone` produce exact solids, which can be asserted exactly (`N4`).

### 2.10 The capability belongs to the module; there is one query

- **What**: `hasBackend()` answers "does this build have a B-rep backend"; tessellation, construction and model
  conversion share it instead of each having an operation-named query.
- **Why**: `G1`, `G4`, `G6` - the capability is a build property of the module, not of one operation: every operation
  is decided by the same macro and the same private link, two names would make the caller remember one fact twice and
  would tempt the caller of one operation into asking about the other (`D6`).
- **Boundary**: a failure is still an empty handle (2.3); the reason for an empty handle has two levels - the build
  level (no backend) asks `hasBackend()`, the input level (the shape has no solid / the primitive is invalid / the type
  is outside the five / no face produced a triangle) asks `isValid()` and `shapeType()`. Only when a future backend
  supports one of the operations but not another does this split into per-operation capability queries (`G8`).

### 2.11 A constructed solid is an independent identity

- **What**: every call returns a new `BrepShape`: the name is inherited from the primitive's `name()`, `revision()`
  starts at 0, and the backend shape is owned exclusively by the result (a copy of the result shares the handle, whose
  own reference count does the rest).
- **Why**: `G6`, `G11` - the same identity rules as a loader-produced solid: the name comes from the source, and the
  revision is the paired body revision the producer reports through `setRevision()`; `BrepShape` is the explicit
  exception to the automatic shape-setter rule (`graphics-geometry.md` F25 / N13).
- **Boundary**: no per-primitive caching or deduplication. Building one primitive twice yields two solids, and changing
  one does not affect the other; caching costs invalidation and lifetime, and there is no consumer that builds the same
  primitive twice today (`G8`).

### 2.12 Tessellation emits bounded chunk entries; tessellateToAssembly is the structured projection and tessellateToMesh the direct mesh

- **What**: the structured projection is `brep::tessellateToAssembly(assembly, options, cache, progress)` (documented
  in `brep-source.md` 2.5): its generic model holds expanded occurrence nodes over bounded per-body chunk entries in
  the source bodies' own space - face chunks are `TriangleMesh` entries and edge chunks are `LineMesh` entries, with
  null `Entry::material`. A chunk budget stops a chunk before its triangle or segment budget would be exceeded; one
  element larger than the budget occupies a chunk of its own and is never split. Before greedy packing, faces and
  edges are ordered by the Morton code of their bounds (deterministic, original ordinal as tie-break), so a chunk's
  AABB covers a local region for rendering/picking rejection without changing element ordinals or spans.
  `TessellationOptions::faces` selects
  face chunks and `TessellationOptions::edges` selects edge chunks; edge chunks use independent line-segment pairs
  (`graphics::Topology::Lines` form), never a line strip. When faces are tessellated, each edge polyline is taken from
  the mesher's boundary polygon of an adjacent face triangulation, so the edge overlay lies exactly on the rendered
  face boundary; a free edge without a face polygon, or an edge-only request with `faces == false`, falls back to
  curve discretization. The per-body `brep::TopologyMap` in `AssemblyTopology` lists every face and edge of that body
  in its own order, whether or not the options asked for that element family; each record optionally carries an
  `ElementSpan { entry, first_ordinal, count, bounds }` (`entry` indexes the projected model, `first_ordinal` is the
  first triangle (face) or segment (edge) ordinal in that entry's stream, `count` its length, `bounds` entry-local),
  and an untessellated record has no span and stores no coordinates or buffers.
- `brep::tessellateToMesh(...) → sptr<TriangleMesh>` runs the same face triangulation pass and serializes the per-face
  blocks directly into one mesh: each block's positions land at a fixed base and its zero-based indices shift by that
  base. It ignores `edges`, because a line segment has no triangle. It is not paired with a `TopologyMap` or a
  product document: a caller needing structured display projection uses `tessellateToAssembly()`.
- **Why**: `G1`, `G13`, `G6`, `G12` - the display path speaks `models::Model`, and chunk entries keep object/draw
  counts bounded while B-rep identity stays in the `brep` sidecar. `tessellateToMesh()` stays for a consumer that
  wants triangles and no structure (a bounds round trip, a tool); the assembly projection and direct mesh run the one
  face triangulation pass (`detail::tessellateFaces`), so they cannot describe different triangles. The former
  single-shape `TessellatedModel`/`tessellateToModel()` pair had no product consumer after MeshStudio became mesh-only
  and was removed (`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`); structured projection has one
  owner, the assembly/source path.
  Long tessellation entries accept an optional `vn::progress::ProgressRange`: the call opens its own
  `ProgressScope`, reports body/mesher/extraction progress and observes cancellation, returning null on a stop; the
  OCCT mesher adapter is private to `brep`, the same pattern `brepio` uses for file reads. Run-scoped progress/cancel
  never enters `TessellationOptions` (`G14`; `brep-source.md` 2.5, 5.1 `C13`). Because OCCT's
  `BRepMesh_IncrementalMesh` mutates triangulations attached to shared `TopoDS_TShape`s, concurrent tessellation calls
  serialize the OCCT mesh + extraction section with one process-local lock; extraction tasks inside one body still run
  in parallel. Face chunk extraction reuses one scratch block and normal-accumulation buffer per task (instead of
  allocating per face) and reuses the planning pass's face bounds for each span, so a body with hundreds of thousands
  of faces does not pay per-face heap traffic in extraction. Edge extraction appends each edge's polyline into one
  flat point pool per task and records a per-edge range instead of allocating a vector per edge, then chunk packing
  copies each range once. Before the sizing pass reads a face's nodes, `detail::sanitizeFaceTriangulation()`
  (`FaceSanitizer.hpp`) repairs any uninitialized triangulation slot the OCCT mesher left (OCCT 8.0.2's
  `BRepMesh_BaseMeshAlgo::collectTriangles()` can leave holes; `P11`): an invalid node takes an anchor node's
  point/UV/normal and triangles naming it collapse onto a valid vertex, keeping `NbNodes`/`NbTriangles` unchanged so
  chunk planning, `ElementSpan`s and the edge boundary polygons stay aligned.
- **Boundary**: no per-face or per-edge node/mesh/future; a face or edge that produced no geometry keeps its topology
  record with no span and never renumbers later elements. Extraction tasks work over bounded face/edge ranges rather
  than one task per element. Chunk budgets are display-model policy values, not mesh-format constants or public ABI
  values, and no placement, scaling or material is applied by the body worker. Failure is a null `TessellatedAssembly`
  (documented in `brep-source.md`) or a null `TriangleMesh` (no backend, no shape, both element options false, or
  nothing asked for produced geometry). The editable source, assembly tree, `deleteFaces` and `tessellateToAssembly()`
  projection are defined in `brep-source.md`; this page keeps the runtime operation contract they share.

## 3. Features

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Tessellation | `tessellateToAssembly(assembly, options, cache, progress) → sptr<TessellatedAssembly>` (empty = failure): expanded assembly nodes over bounded face/edge chunk entries with per-body `TopologyMap` (see `brep-source.md` 2.5); `tessellateToMesh(shape, options) → sptr<TriangleMesh>` (empty = failure): the same face blocks serialized directly into one mesh | in place |
| F2 | Solid from a primitive | `makeBrep(primitive) → BrepShape` (empty = failure): for exporting and booleans | in place |

### 3.1 F1 Tessellation

- **Behaviour**: `tessellateToAssembly(assembly, options, cache, progress)` projects each source body into bounded
  face/edge chunk entries and pairs the expanded generic model with `AssemblyTopology` and per-body `TopologyMap`
  records (`brep-source.md` 2.5, 3.4). Within a body, face chunks are `TriangleMesh` blocks with per-face
  positions/indices/normals preserved (unwelded seams, face winding); edge chunks are `LineMesh` blocks of independent
  vertex-index pairs. `deflection` is the maximum distance from a face/edge to its polyline/triangles, `angle` the
  maximum angle between normals of adjacent triangles on one surface. When both families are requested, edge polylines
  copy the mesher's face-boundary polygons instead of discretizing curves independently, so an edge segment never
  drifts from the face triangulation it bounds. `options.faces` / `options.edges` select which families produce chunk
  geometry; the other family's records remain without spans. `tessellateToMesh(shape, options)` merges the face blocks
  back to back into one `TriangleMesh`.
- **Constraint** (C1): the result is in the source body's own space, with no placement, scaling or transform applied.
- **Constraint** (C2): vertices are not welded across a face seam - the two faces meeting on an edge each hold their
  own copy, because their normals differ; indices are wound by each face's own orientation.
- **Constraint** (C5): the projected model holds the expanded occurrence tree (root plus one node per occurrence
  path) with part-occurrence nodes referring to bounded face/edge chunk entries of their part's bodies; no face,
  edge or body gets its own node or mesh; a chunk owns contiguous buffers and never splits an element.
- **Requirement** (R1): no backend, an invalid/empty source graph, both element options false, or nothing the options
  asked for produced geometry -> a null projection/mesh; to tell the build-level cause from the input-level one, ask
  `hasBackend()` first.
- **Requirement** (R7): `tessellateToMesh()` throws nothing: a backend failure, an empty shape and a solid with no
  requested geometry all yield a null result; `tessellateToAssembly()` rejects malformed source graphs without
  mutation (`brep-source.md` R5).
- **Requirement** (R8): `edges` produces `LineMesh` chunk entries with `Lines` pairs and attaches edge
  `ElementSpan`s; multi-edge chunks never use `LineStrip`. Without `edges`, edge records still exist without spans.
- **Requirement** (R10): When faces are tessellated, each edge polyline is the boundary polygon of an adjacent face
  triangulation, so every drawn edge segment coincides with a face-mesh edge; free edges and edge-only requests fall
  back to curve discretization.
- **Acceptance** (T1): `TessellationTest` covers "capability false + null result" in a build without the backend.
- **Acceptance** (T8): a one-body assembly projection has a root node plus one part-occurrence node over bounded
  face chunk entries and a per-body topology map listing six face and twelve edge records; face spans partition the
  face triangle stream, and edge records carry no span unless `edges` is true; `compute_normals == false` leaves no
  normal channel; `faces == false` with `edges == true` emits line chunks only.
- **Caveat** (N2): `deflection` and `angle` are **backend-independent** parts of the contract; the remaining
  sizes are compared within tolerance where the geometry is approximate.

### 3.2 F2 Solid from a primitive

- **Behaviour**: `makeBrep(primitive)` returns a closed solid occupying the primitive's local space (mapping in `2.8`);
  a `shapeType()` outside the five, a false `isValid()`, and a build without the backend all return an empty handle.
- **Constraint** (C3): the result occupies the same space as the primitive - no placement, no scaling, no unit
  conversion.
- **Constraint** (C4): sizes are only promoted `float → double`; size assertions compare within a relative tolerance
  (`P7`).
- **Requirement** (R4): no input throws: a backend failure (`Standard_Failure` and friends) turns into an empty handle
  just like an invalid input.
- **Requirement** (R6): the result inherits the primitive's `name()`, and `revision()` starts at 0.
- **Acceptance** (T5): for each of the five primitives, a "build → tessellate → the bounding box equals the analytic
  size" round trip; the ellipsoid is asserted within a tolerance.
- **Caveat** (N3): `BrepShape::hasVolume()` is always false; the primitive's "has volume" answer does not come along.

## 4. Public Interface

| Header | Content | Status |
|---|---|---|
| `src/base/brep/sdk/vine/brep/Backend.hpp` | `hasBackend()`: the module-level build capability | in place |
| `src/base/brep/sdk/vine/brep/Tessellation.hpp` | `TessellationOptions{ deflection, angle, compute_normals, faces, edges }`, `TessellatedAssembly`, `AssemblyTopology`, `tessellateToAssembly()` (structured projection over bounded chunk entries and per-body maps), `tessellateToMesh()` (one merged `TriangleMesh`), `TessellationCache`; trailing `ProgressRange` overloads | in place |
| `src/base/brep/sdk/vine/brep/TopologyMap.hpp` | `ElementSpan`, `ElementRecord`, `TopologyMap`: ordered face/edge element records with entry-local geometry spans and bounds; `matchesModel()` checks every span against the paired model's triangle/segment counts | in place |
| `src/base/brep/sdk/vine/brep/Construction.hpp` | `makeBrep(const geom::spatial::Primitive&)` | in place |

The complete contract is in the header comments; this page records ownership and the reasoning only.

## 5. Constraints, Requirements and Invariants

- **C1**: The result is in the solid's own space, with no transform and no scaling.
- **C2**: Vertices are not welded across a face seam; with `compute_normals == false` there are only positions and
  indices.
- **C3**: A construction result occupies the same local space as the primitive; no placement, no scaling, no unit
  conversion (the same position as C1).
- **C4**: Construction sizes are only promoted `float → double`; size assertions compare within a relative tolerance
  (`P7`).
- **C5**: A projected assembly model holds expanded occurrence nodes referring to bounded face/edge chunk entries;
  chunk entries own contiguous buffers, an element is never split across chunks, and no face or edge gets its own node
  or mesh.
- **R1**: No backend, an empty/malformed source, both element options false, or nothing the options asked for
  produces geometry -> a null projection/mesh; `hasBackend()` reports the build's capability. A cancelled
  `ProgressRange` stops the operation and returns null without mutating the source; an observed run reports monotonic
  progress through the shared range.
- **R2**: The interfaces still compile, link and are testable in a build without the backend.
- **R3**: The backend dependency is linked PRIVATE and is not inherited by consumers.
- **R4**: Construction throws nothing: no backend, an invalid primitive, a type outside the five and a backend failure
  all yield an empty handle.
- **R5**: The construction interfaces still compile, link and are testable in a build without the backend (the same
  shape as R2).
- **R6**: A construction result inherits the primitive's `name()`; `revision()` starts at 0 and the holder announces a
  change.
- **R7**: `tessellateToMesh()`/`tessellateToAssembly()` throw nothing: a backend failure, an empty shape/assembly
  and a source with no requested geometry all yield a null result.
- **R8**: `edges` is the mechanism for edge output: it produces `LineMesh` chunks of independent `Lines` pairs and
  attaches edge spans; without it, edge topology records exist without geometry.
- **R9**: `tessellateToAssembly()`'s face chunk entries and `tessellateToMesh()`'s single mesh hold the same
  triangles per face: both run the one face triangulation pass (`detail::tessellateFaces`).
- **R10**: With faces tessellated, each edge polyline is copied from an adjacent face triangulation's boundary polygon,
  so every edge segment coincides with a face-mesh edge; free edges and edge-only requests use curve discretization.
- **N1**: A null tessellation result is not an "error value" but a result with no output; do not use it in place of
  `hasBackend()`.
- **N2**: `deflection` is in model units and is tied to the model's scale.
- **N3**: `BrepShape::hasVolume()` is always false, so "the primitive has volume" is not "the solid answers that it has
  volume".
- **N4**: Only the ellipsoid is approximate (B-spline faces; boundary/volume agree within a tolerance); the solids the
  other four primitives produce are exact.
- **N5**: `hasBackend()` is a module-level build fact: no operation's empty value stands in for it, and it says nothing
  about whether the input is valid.
- **N6**: Topology-map face and edge ordinals follow the solid's own element order and are unaffected by which
  elements produced geometry or by `faces` / `edges`; a failed element keeps a record whose span is empty.
- **N7**: An edge-only request discretizes curves directly, so it may have a different edge vertex count than a request
  that tessellates faces; when faces are present, edge geometry is the face mesh boundary.

## 6. Caveats and Traps

- **P1**: `deflection` is an **absolute length**, so the same 0.1 means entirely different things in a millimetre model
  and a metre model; scaling a model means scaling it proportionally.
- **P2**: Not welding face seams makes the vertex count about 2-3 times the welded count; a consumer that needs welding
  merges the vertices at the same position with the same normal itself, and should not expect the backend to do it.
- **P3**: The `length_scale` of the old implementation only scaled the translation part of the placement transform - the
  geometry was never scaled at all; this module does not offer that parameter, so scale the solid itself.
- **P4**: A null model has three causes (no backend / the input has no solid / the options asked for nothing that
  produced geometry); do not treat "returns null" as the only diagnostic - ask `hasBackend()` first, then check
  whether the solid `isValid()` and what the options selected.
- **P5**: The Z interval of the cylinder/cone is currently only a sentence in the header, "centered on the Z axis", not a
  type guarantee.
  How it fails: a consumer interprets it under the other convention, "the base is at z = 0", and the whole geometry is
  offset by h/2 along Z.
  How to detect it: the measured bounding box is asymmetric along Z.
  How to prevent it: make that header sentence an explicit interval when implementing (z ∈ [-h/2, +h/2], cone base at
  -h/2) and assert it in the round-trip case.
- **P6**: Writing "this machine has no backend" into a case (`EXPECT_FALSE(hasBackend())`) necessarily fails in a build
  that has one.
  How it fails: the whole test executable goes red on a machine with OpenCASCADE installed.
  How to detect it: CI disagrees between the two build flavours.
  How to prevent it: branch the cases on the capability and let each branch assert its own result (T7).
- **P7**: Neither the ellipsoid nor float sizes can be asserted by exact equality.
  How it fails: an analytic size has about a 1e-7 relative difference from a double after a float round trip, the
  ellipsoid carries a scaling tolerance on top, and `EXPECT_DOUBLE_EQ` goes red outright.
  How to detect it: the difference is within tolerance but not bit-equal.
  How to prevent it: compare within a relative tolerance.
- **P8**: `makeBrep` is not a cache.
  How it fails: the caller assumes two calls return two references to one solid and expects a change in one to show up
  in the other.
  How to detect it: the `TopoDS_Shape` from the two calls is not the same object.
  How to prevent it: a caller that needs reuse holds on to the returned pointer itself.
- **P9**: A tessellated assembly is an expanded occurrence tree (a root assembly node plus one node per occurrence
  path) over bounded chunk entries, paired with `AssemblyTopology` and per-body topology maps; only part-occurrence
  nodes carry entries, and no face, edge or body gets its own node or mesh.
  How it fails: a consumer expects one face/body node or entry per face/body, or treats a chunk entry as a face or
  part.
  How to detect it: a one-body, one-occurrence projection has two model nodes - the root with no entries and its
  part-occurrence child whose `meshes` list names the body's bounded chunk entries; element identity lives in the
  body's `topology_map->faces()` / `edges()` and `ElementSpan.entry`.
  How to prevent it: read geometry through the part-occurrence node's `meshes` list (each entry a chunk), resolve
  element identity through the per-body topology map and `AssemblyTopology`, and count product parts from the
  source/occurrence structure, not from chunk entries.
- **P10**: Concurrent tessellation calls share OCCT's mutable triangulation attachment.
  How it fails: two threads mesh the same source shape (or shapes sharing subshapes) at once and one cleans the other's
  triangulation; the crash/heap corruption appears intermittent and is not prevented by an immutable `Body`.
  How to detect it: repeated concurrent projections of one shape (`BrepSourceTest.TessellationCacheIsSafeAcrossConcurrentProjections`).
  How to prevent it: the OCCT mesh + extraction section is serialized by `occtTessellationMutex()` in
  `Tessellation.cpp`; do not remove that lock without an OCCT API that keeps triangulation per call/projection.
- **P11**: OCCT 8.0.2's `BRepMesh_BaseMeshAlgo::collectTriangles()` can leave uninitialized slots in a face's
  `Poly_Triangulation`.
  How it fails: pre-bound frontier/fixed node ids and compact free-node ids collide, leaving holes holding arbitrary
  memory (zeros, denormals, `RealLast`) and triangles naming them; the face/chunk/scene bounding box then spans
  those points (view fitting and the shadow light camera see a huge extent) and a wild triangle is drawn.
  How to detect it: `Tessellation.anUninitializedTriangulationNodeIsRepairedWithoutChangingCounts`; the damage is
  visible as a mesh/chunk bound far outside the face's geometry box.
  How to prevent it: `detail::sanitizeFaceTriangulation()` runs in the sizing pass (before span bounds are
  computed) and in `extractFaceInto()`. It validates each node against the face's own geometry box and the surface
  at its UV (tolerances: twice the deflection plus a size-scaled floor) and repairs in place without changing
  node/triangle counts. Remove the call only with an OCCT version whose mesher no longer leaves holes.

## 7. Rejected Options

- **D1**: A `BrepShape::triangulate()` member function - it would drag OpenCASCADE into `geometry` and lose both the base
  module and the public header (`G2`, `G5`). See `../decisions/ADR-2026-11-03-brep-operations-module.md`.
- **D2**: Putting it in `brepio` - the module name says "files", while the operation is a runtime need, and it would pull
  `Runtime`/`Crypto` in for an unrelated capability.
- **D3**: A pluggable backend (a `BrepBackend` abstraction plus registration) - building a mechanism for a single
  backend, which `G8` opposes; upgrade when a second backend appears.
- **D4**: Producing bounding boxes with `Bnd_Box` / `Bnd_OBB` - we already have the exact `Aabb::compute` and
  `Obb::computePca`, so no second algorithm is introduced.
- **D5**: A `Primitive::toBrep()` virtual function or a visitor - it drags backend implementation and vocabulary into a
  public header of `geometry` (`G2`), for the same reason as D1.
- **D6**: One name-based capability query per operation (`tessellationSupported()` / `makeBrepSupported()`) - one build
  fact under two names, which the caller has to remember twice and which tempts it into asking about the other operation
  (`G1`, `G4`); the capability belongs to the module and there is one `hasBackend()`.
- **D7**: Putting it in `core` - `core` depends on `vn::Global` only, and `brep → geometry` would be a back edge there
  (`G2`).
- **D8**: Putting it in `loaders` / `viz` / `robotics`, or opening a new layer for it - the first three sit above it in
  the dependency chain and are consumers, not a home (`G2`); a new layer would have one member today (`G8`).
- **D9**: `makeBrep(primitive, placement)` accepting a transform - a primitive has no transform channel, and placement
  belongs to the consumer; adding it would give `BrepShape` a placement semantics `geometry` does not define (`G4`,
  `G8`).
- **D10**: Running `BRepCheck_Analyzer` after construction - a primitive with legal dimensions cannot produce a bad
  solid, so the cost of a full topology check buys no information (`G10`).
- **D11**: One public overload per primitive - no consumer needs to bypass RTTI today, so the documentation and test cost
  of five entry points is not paid yet (`G8`); the implementation is already split by type, so adding a public overload
  later changes no implementation.

## 8. Tests and Acceptance

| # | Criterion | Case |
|---|---|---|
| T1 | build without the backend: the capability query is false and the call returns a null mesh/projection | `tests/test_brep/TessellationTest.cpp` |
| T2 | a box tessellates into 12 triangles with unit-length normals in the direct mesh | `Tessellation.aBoxTessellatesIntoTwelveTrianglesWithUnitNormals` |
| T3 | a build without the backend answers a null mesh/projection and a false capability | `tests/test_brep/TessellationTest.cpp`, `tests/test_brep/ConstructionTest.cpp` |
| T4 | build without the backend: `hasBackend()` is false and `makeBrep()` returns an empty handle | `tests/test_brep/ConstructionTest.cpp` |
| T5 | for each of the five primitives, "build → tessellate → the bounding box equals the analytic size" (the ellipsoid within a tolerance) | `tests/test_brep/ConstructionTest.cpp` |
| T6 | an invalid size or an unknown type → an empty handle; `name()` is inherited | `tests/test_brep/ConstructionTest.cpp` |
| T7 | both the tessellation and the construction cases branch on the capability, so builds with and without the backend both pass (`P6`) | `tests/test_brep` |
| T8 | a one-body assembly projection has a root node plus one part-occurrence node over bounded face chunk entries paired with a per-body topology map listing six face and twelve edge records; face spans partition the face triangle stream; edge spans exist only when `edges` is true; `compute_normals == false` leaves no normals; edge-only output yields line chunks; face chunks group spatially separated faces into localized bounds | `Tessellation.aBoxProjectsIntoBoundedFaceChunksAndATopologyMap`, `Tessellation.theOptionsReachEveryFaceChunk`, `Tessellation.withoutFacesAndEdgesNothingIsProduced`, `Tessellation.anEdgeRequestProducesLineChunksAndEdgeSpans`, `Tessellation.anEdgeOnlyRequestProducesLineGeometryAndKeepsAllElementRecords`, `BrepStudioKitTest.TessellationPacksFaceChunksBySpatialLocality`; malformed-graph cases are `BrepSourceTest.TessellateAssemblyRejectsMalformedGraphs` |
| T9 | with faces and edges requested, every rendered edge segment coincides with an edge of the tessellated face mesh on a curved solid | `Tessellation.edgesCoincideWithTessellatedFaceBoundaries` |
| T10 | long tessellation reports progress through a borrowed `ProgressRange` and returns null when cancelled | `BrepSourceTest.TessellationReportsProgressAndStopsOnCancellation`, `tests/test_brep/TessellationTest.cpp` |
| T11 | an uninitialized (huge/out-of-box) triangulation node and an out-of-range triangle index are repaired in place with node/triangle counts unchanged; a clean triangulation is untouched | `Tessellation.anUninitializedTriangulationNodeIsRepairedWithoutChangingCounts`, `Tessellation.aTriangulationNamingANodeOutsideItsListIsRepaired` |

## 9. Status and Evolution

### 9.1 Current state

The module, the header contracts, the CMake detection and both branches (with and without OpenCASCADE). **The backend
branch has been compiled and verified in a build with OpenCASCADE 8.0.0 (vcpkg `x64-windows`) and 8.0.2 (Linux
install)**: `test_brep` and `test_brepio` all pass, including the round trips and bounding boxes of the five primitives
and the mesh round trip.

Building a solid from a primitive (F2) (`2.7`-`2.11`, `3.2`) shares that same detection and PRIVATE link with
tessellation; both sides were verified on one machine.

The structured rendering path is the assembly projection: `brep::tessellateToAssembly()` produces a generic model
over bounded face/edge chunk entries (spatially ordered within each body) paired with `AssemblyTopology` and
per-body `TopologyMap` records; BrepStudio's display builder partitions face chunks into the opaque scene and line
chunks into its forward-only scene through the filtered `sceneFromModel()` overload, each placement sharing its chunk
mesh's buffers (`brepstudio.md` 2.4). The editable source/cache/edit contracts built over
the same tessellation worker live in `brep-source.md`; the source's direct face offset uses the `FACE_EDIT` private
OpenCASCADE modules through `vn_link_opencascade` and `brep::offsetFace()`. `graphics::sceneFromModel()` still
converts an ordinary model entry by entry; the graphics image links no `vn::Brep` - element identity lives in the
`brep` topology sidecar consumed by BrepStudio. The former single-shape paired `TessellatedModel` result and
`tessellateToModel()` entry were removed once no product consumed them
(`ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md`).

`tessellateToMesh()` (F1) (`2.12`, `3.1`) is the same face triangulation pass serialized directly into one
`TriangleMesh`, for a consumer that wants triangles and no structure (e.g. the construction round trip's bounds).

### 9.2 Known gaps

- Booleans/sewing: see `../backlog/brep.md`, which carries the trigger conditions.
- Large-model benchmark thresholds are recorded with the product display/selection work (`brep-display.md` 8), not
  part of this module's contract.
- Deployment: `vn_link_opencascade` handles the OCCT runtime (Windows: copies its DLLs next to the backend targets;
  Unix: adds the OCCT library directory to their inherited `DT_RPATH`, see 2.2); deploying a release package
  (alongside `VineDeployQt.cmake`) is not written yet.

## 10. References

- Code: `cmake/VineOpenCASCADE.cmake`, `src/base/brep/`, `src/loaders/brepio/CMakeLists.txt`,
  `src/base/models/sdk/vine/models/BrepShape.hpp`.
- Design: `graphics-geometry.md` (storing shapes and meshes), `meshio-brepio-design.md` (reading and writing B-rep
  files), `geometry-primitives.md` (bounding boxes and OBBs).
- Decision: `../decisions/ADR-2026-11-03-brep-operations-module.md`.
- Tests: `tests/test_brep/TessellationTest.cpp`.
