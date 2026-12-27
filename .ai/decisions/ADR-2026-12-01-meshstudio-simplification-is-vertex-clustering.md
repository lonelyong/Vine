# ADR-2026-12-01: Mesh Studio simplifies by vertex clustering

- Status: accepted
- Date: 2026-12-01
- Related: `../design/meshstudio.md`, `../design/appfw-command-arguments.md`,
  `../decisions/ADR-2026-12-01-meshstudio-cli-and-operations.md`

## Background

`ADR-2026-12-01-meshstudio-cli-and-operations.md` settled the operation surface and declared simplification and
normal generation without implementing them. This decision records the algorithms that now fill those two
entries; it supersedes that ADR's "declared skeleton" clause and leaves the rest of it standing.

Two questions had to be answered before writing the bodies:

1. Which decimation algorithm? The obvious answer is quadric-error edge collapse, the classical simplification
   (Garland & Heckbert). The alternatives are mesh coarsening by vertex clustering, or not simplifying at all.
2. What does `--ratio` mean? An exact triangle budget, or a target the algorithm aims at?

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Quadric-error edge collapse | Closer to the requested ratio and better shaped triangles | Needs adjacency (half-edge or equivalent), a validity check per candidate (no flipped faces, no non-manifold edge), a priority queue with a stable tie-break, and a bisection for non-manifold input; a long first implementation with many ways to be subtly wrong (G10, G11) |
| B. Vertex clustering on a grid (chosen) | Linear in the input, deterministic, cannot flip a triangle or create a non-manifold edge, ~80 lines including the resolution search | The ratio is approximate; cells cut through thin features; texture coordinates are not re-parameterised |
| C. Do not simplify; keep `implemented = false` | Nothing to maintain | The product's stated purpose includes simplification, and a declared-but-empty feature in the shipping product is worse than an approximate one (G8 does not apply: the capability is asked for) |

## Decision

- `ops::simplify()` clusters each mesh's vertices into a grid spanning its bounding box. Every occupied cell becomes
  one vertex (the average of the vertices in it); triangles that collapse onto a cell, and repeats of the same
  three clusters, are dropped.
- The grid resolution is chosen by measuring the triangle count at three candidate resolutions around
  `sqrt(target)` and keeping the one closest to the target (a tie keeps the finer grid). That makes the ratio a
  TARGET the geometry can reach, which is what `SimplifyOptions::ratio`'s comment now says.
- A mesh whose count cannot be reduced without destroying it (a two-triangle quad, for instance) is left untouched;
  if no mesh was reduced the operation answers `ok` with `changed == false`, so the document is not marked dirty.
- A reduced mesh keeps the source's texture coordinates and colours from each cluster's representative vertex; a
  mapping is a place on the surface, not a point in space, so it is not averaged. A source that carried normals
  gets them re-authored on the reduced triangles (the old ones describe triangles that no longer exist).
- `ops::generateNormals()` authors the channel in one of two modes: smooth (area-weighted per-vertex normals,
  reusing `ops::smoothNormals()`) or flat (a triangle soup with one corner normal). `smoothNormals()` is the one
  implementation of the smooth channel: the command, `simplify`'s reduced result and `MeshFileOpener`'s
  "a source without normals still needs some to be drawn" all call it, so the product has one smooth-normal
  algorithm.
- The batch chain in `convert` runs the steps in the fixed order simplify then normals, because authoring normals
  against the triangles that survive is the only order that describes the written file.

## Consequences

- Good: the first simplification is safe. Clustering cannot introduce a self-intersection, a flipped triangle or a
  non-manifold edge that was not there before, and the same input and ratio always produce the same mesh, so a test
  can assert a count rather than a tolerance.
- Good: the ratio is honest about what it is. A user who asks for 0.5 gets the closest count the grid offers, and a
  mesh too small to coarsen says so (`changed == false`) instead of being silently replaced.
- Good: normal generation does not change what the panel counts (smooth) and, when it must (flat), it says so in
  its documentation and in the parameter's description.
- Bad / cost: the ratio is not an exact budget, and thin features thinner than a cell disappear at coarse ratios.
- Bad / cost: texture coordinates survive but are not re-parameterised, so a textured model needs a high ratio.
- Bad / cost: clustering is a whole-mesh pass, not a local operator; incremental editing or a ratio that must be
  hit exactly needs the edge-collapse replacement.
- Trigger (when to reopen): a measurable need for an exact triangle budget, a model whose shape clustering damages
  visibly, or simplification becoming an interactive preview. The replacement lands behind the same
  `ops::simplify(Model&, const SimplifyOptions&)` contract, so the commands, the chain and the tests keep their
  shape.

## Evidence

- `src/apps/meshstudio/plugins/meshstudio/src/ops/MeshOperations.hpp`: `detail::chooseResolution`,
  `detail::clusterTriangles`, `detail::buildClusteredMesh`, `smoothNormals`, `simplify`, `generateNormals`.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshFileOpener.hpp`: `ensureSmoothNormals` calls
  `ops::smoothNormals()` instead of carrying a second copy of the algorithm.
- `tests/test_meshstudio/MeshOperationsTest.cpp`: determinism, the reduced count, the source box, the normal
  channel and the refusals (`SimplificationIsDeterministic`, `SimplificationReducesTheTriangleCount`,
  `SimplificationKeepsTheNormalChannelTheSourceHad`, `SimplificationRefusesARatioOutsideTheRange`,
  `SimplificationOfATwoTriangleQuadChangesNothing`).
- `tests/test_cli/MeshstudioActions.cmake` / `MeshstudioConvert.cmake`: standalone processing actions and conversion-only refusal (the old batch-chain harness was removed with the processing chain).

## Erratum (2026-12-27)

The batch-chain clause is withdrawn: `convert` is format/encoding conversion only, and simplification and normal
generation are separate standalone CLI actions (`simplify`, `generate-normals`) and separate kit file helpers
(`simplifyFile()`, `generateNormalsFile()`), not options of `convert`
(`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`). The clustering and normal algorithms themselves
stand.
