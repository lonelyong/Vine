# ADR-2026-12-31: Models shape setters announce their own revision

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-geometry.md` §2.5 / F25 / N13 / T9, `../design/geometry-parametric.md` N3 / P2,
  `../design/meshstudio-editing.md` 4, `ADR-2026-12-31-geometry-shape-setters-announce-their-revision.md`;
  `src/base/models/sdk/vine/models/Shape.hpp`, `Mesh.hpp`, `PointCloud.hpp`, `Primitive.hpp`, `BrepShape.hpp`.

## Background

`Geometry`'s shape setters already announce their own revision: an accepted value change bumps `revision()` once and
a no-op assignment leaves it alone (`ADR-2026-12-31-geometry-shape-setters-announce-their-revision.md`). The model-side
shapes in `vn::models` still kept the old holder-report convention: `Mesh` / `PointCloud` / the five analytic primitives
replaced their storage silently and the holder had to call `Shape::bumpRevision()` afterwards. A geometry converted
from a mesh shares the mesh's buffers, so a byte edit was announced by `Buffer::Edit`, but replacing a mesh channel
left the shape revision untouched. `MeshBinSource::intact()` already relies on that revision to detect a mesh edited
after it was handed to a package writer, and `PkgIOTest.EditedMeshIsRefusedWhenThePackageIsFinallyWritten` carried a
manual `bumpRevision()` that a host could forget.

The same API also had two other boundary defects: `setPositionsBuffer()` and siblings encoded a contract violation
(null or mis-sized buffer) as a `bool` return value, and `Primitive` dimensions offered no no-op distinction because
every setter wrote unconditionally.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep holder-reported revisions on `models::Shape` | No API change | A forgotten report leaves a stale revision; the manual step is still tested as the normal path; `MeshBinSource` depends on a promise the setters do not keep |
| B. Introduce a shared `IRevision` interface / edit scope | One abstract spelling | Already rejected for `Geometry` (`G1` / `G4` / `G8` / `G10`): revision means bytes with atomic release/acquire, shape values on the content thread, shading values and derived snapshots with different writers, side effects and thread contracts |
| C. **Model shape value setters bump `revision()` themselves, with `BrepShape` as the explicit exception** | The ordinary edit announces itself; `Mesh` / `PointCloud` / `Primitive` share `Geometry`'s rule; explicit report remains for out-of-band versions | Each setter must distinguish a real change from a no-op and own its cache invalidation |

## Decision

Chose **C**.

1. `Box` / `Cone` / `Cylinder` / `Sphere` / `Ellipsoid` compare each dimension before writing: a changed value bumps
   `revision()` once and a repeated value is a no-op.
2. `Mesh` and `PointCloud` compare packed channel bytes before replacing a buffer: an array setter that packs to the
   stored bytes leaves both the revision and the buffer handle untouched, and only a changed positions channel clears
   the cached box; only a changed positions/indices/topology channel clears the cached triangle tree. `MixedMesh`
   `setFaceOffsets()` follows the same rule for both the owning-array and shared-buffer overloads.
3. `Mesh::setPositionsBuffer()` / `setNormalsBuffer()` / `setTexcoordsBuffer()` / `setColorsBuffer()` return `void`: a
   null or mis-sized buffer is a caller error and throws `std::invalid_argument` instead of returning `false`. Adopting
   the current handle is a no-op; adopting a different handle changes the channel even when its bytes agree, because
   the handle is what a geometry shares.
4. Cache writes (`Mesh::setAabb()`, `computeAabb()`, `setBvh()`, `buildBvh()`, `restoreBvh()`, `clearBvh()`,
   `PointCloud::setAabb()`, `computeAabb()`) are derived state and never move `revision()`. `Shape::setName()` is
   diagnostics, not content, and never moves it either.
5. `BrepShape` stays the one explicit exception: its revision identifies an immutable backend body revision, so
   `setShape()` installs the handle and the producer states the paired revision with `setRevision()` (as
   `brep::deleteFaces` / `offsetFace` do). Construction results still start at 0.
6. `setRevision()` and `bumpRevision()` remain the escape hatch for an out-of-band report and stay monotonic.

## Consequences

- `Mesh`, `PointCloud` and every analytic primitive now follow the same edit contract as `Geometry`; a caller no
  longer has to remember a second `bumpRevision()` after a setter. The holder's report remains only for an externally
  imposed revision or a change no setter can see.
- `PkgIOTest.EditedMeshIsRefusedWhenThePackageIsFinallyWritten` and the test helpers rely on the setters alone; the
  old manual bumps are removed. A no-op array assignment keeps the shared buffer handle, which also preserves derived
  geometry caches downstream.
- `Mesh`'s buffer-adoption entry points change from `bool` to `void` + `std::invalid_argument`; in-tree callers drop
  their `(void)` casts. This removes the last `bool` mutators on the model shape path (`G4`).
- No shared ABI surface changes; the backend contract revision is unaffected by this ADR alone.

## Evidence

- `MeshShapeTest.ChannelSettersAnnounceTheirOwnRevision`,
  `MeshShapeTest.BufferAdoptionIsValidatedAndAnnouncesItself`,
  `MeshShapeTest.MixedMeshOffsetsAnnounceTheirOwnRevision`,
  `MeshShapeTest.PrimitiveAndPointCloudSettersAnnounceTheirOwnRevision`,
  `PointCloudTest.ChannelSettersAnnounceTheirOwnRevision`,
  `MeshBvhTest.ASetterThatMovesGeometryDropsTheTreeAndASetterThatDoesNotKeepsIt`,
  `PkgIOTest.EditedMeshIsRefusedWhenThePackageIsFinallyWritten`.
- Suites: `test_graphics`, `test_geom_spatial`, `test_robotics_io`, `test_meshstudio`, `test_gui`.
