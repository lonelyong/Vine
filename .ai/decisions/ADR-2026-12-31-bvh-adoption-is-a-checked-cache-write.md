# ADR-2026-12-31: Adopting a BVH is a checked cache write; building a cache is a data attempt

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-geometry.md` 2.9 / 2.10 / F32 / F33 / C9 / T11 / T12,
  `../design/geometry-bvh.md`, `../memory/geometry.md`; `src/base/models/sdk/vine/models/Mesh.hpp`,
  `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `src/viz/graphics/src/Geometry.cpp`,
  `src/viz/graphics/src/RayIntersection.cpp`.

## Background

The two triangle-tree owners had the same admission rule but three different ways of reporting it:
`Mesh::setBvh()` returned `bool` for an unbuilt tree, a wrong triangle count or an invalid mesh; `Mesh::buildBvh()` and
`Mesh::restoreBvh()` returned `bool` for content or stored-shape conditions; and `Geometry::adoptBvh()` returned `bool`
for a missing primitive, a null/unbuilt tree, a non-triangle draw or a count mismatch. The two internal adoption sites
(`geometryFromMesh()` and `RayIntersection`) already discarded the answer with `(void)`, so a failed adoption was silent
even when the caller's premise - "this is the tree of that stream" - was false.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `bool` on all four calls | No client changes | A caller reading `false` still cannot tell a bad tree/handle from "this draw has no triangle stream"; the internal `(void)` calls swallow a broken identity contract (`G4` / `G11`) |
| B. Throw from every cache write including `buildBvh()` / `restoreBvh()` / `prepareBvh()` | One rule everywhere | An invalid mesh, a non-finite vertex or a stale `.vbtp` shape is ordinary content/cache data, not a host contract violation; a loader restoring an optional cache would have to catch an exception for "no cache" |
| C. **Checked adoption throws; content/data cache attempts keep `bool`** | The two kinds of answer match what the caller can act on: bad adoption input is a host bug and throws; whether a content stream or stored shape yields a cache is a single yes/no data result | `Mesh::setBvh()` and `Geometry::adoptBvh()` change signature (`bool` to `void`), and tests that asserted `false` become `EXPECT_THROW` |

## Decision

Chose **C**.

1. `Mesh::setBvh(Bvh)` returns `void` and throws `std::invalid_argument` unless the mesh is valid, the tree is built, and
   `tree.primCount() == triangleCount()`; a rejected tree leaves the previously cached tree and its shared handle
   unchanged. `Mesh::buildBvh()` and both `restoreBvh()` overloads keep `bool`: an invalid mesh, a non-finite corner or a
   stale/foreign stored shape produces "no tree cached", which is the same caller move (fall back to a linear walk or
   rebuild) and is observable by `hasBvh()`. `Geometry::prepareBvh()` keeps the same data-result contract because a line
   or point draw, an empty draw or a non-finite stream simply has no usable tree.
2. `Geometry::adoptBvh(draw, tree)` returns `void`; an index past `primitiveCount()` throws `std::out_of_range`, and a
   null/unbuilt tree, a non-triangle draw, an invalid stream or a primitive count different from the draw's triangle
   count throws `std::invalid_argument`, leaving the draw's previous tree in place. `RayIntersection`'s shared-cache
   adoption no longer discards a result; `geometryFromMesh()` adopts only when the mesh has a tree.
3. `Mesh::setBvh()` also rejects an invalid mesh even when a tree's primitive count happens to match: the mesh must be
   able to name its triangles before a tree can be admitted as describing them.
4. No new outcome type is introduced: `AdoptBvh()`'s causes are all contract violations or a single "no tree" result, and
   each has one immediate caller move.

## Consequences

- A caller that builds its own tree with `Mesh::setBvh()` or adopts a mesh/shared tree through `Geometry::adoptBvh()`
  gets a loud failure on a mismatch and a strong guarantee that the previous cache remains live.
- `buildBvh()` / `restoreBvh()` / `prepareBvh()` callers still branch on `bool` (or `hasBvh()`); optional persisted
  caches keep treating a corrupt/foreign `.vbtp` shape as "no cache" rather than an exception.
- `Geometry::adoptBvh()`'s non-virtual signature changes; `scripts/check_backend_abi.py` stays at 47u because the
  backend contract surface does not hash non-virtual methods.

## Evidence

- `MeshBvhTest.AnAdoptedTreeIsUsedAsIs`,
  `MeshBvhTest.AnAdoptedTreeThatCoversAnotherTriangleCountIsRejected` (foreign/unbuilt/invalid-mesh rejection and
  cache-preservation cases), `GeometryTest.AdoptingATreeThatDoesNotDescribeTheDrawThrowsAndKeepsTheCache`,
  `GeometryTest.MeshSourceGeometryAdoptsTheMeshesTree`,
  `GeometryTest.ATriangulatedQuadMeshAdoptsNothing`; `test_geom_spatial`, `test_graphics`, `test_vk`.
