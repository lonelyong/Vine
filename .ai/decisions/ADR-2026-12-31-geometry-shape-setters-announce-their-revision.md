# ADR-2026-12-31: Geometry shape setters announce their own revision

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-geometry.md` §2.5 / F12 / F17 / F25 / N2 / N13 / D13 / T2,
  `../design/graphics-content-lifecycle.md` §6.5 / T10, `../design/vk-backend.md` §2.5,
  `../decisions/ADR-2026-12-31-graphics-identity-and-outcome-unification.md`; `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`,
  `src/viz/graphics/src/Geometry.cpp`, `src/viz/graphics/src/DerivedStreamCache.cpp`.

## Background

The previous graphics batch deferred the `Geometry` revision protocol to this round. Every other content object that
owns a cacheable value already announced itself: `Material` / `MaterialInstance` / `Light` / `ShaderProgram` bump their
revision from their setters (when the value actually differs), `Buffer` announces once when its `Edit` scope ends
(raw writes are unobservable, so the scope is the only write entry), and `Texture` announces from its fill/setLayer path.
`Geometry` was the outlier: its shape setters only advanced the Node content epoch and left `revision()` for the caller
to report through `setRevision()` / `bumpRevision()`.

That protocol had two failure shapes:

1. A caller who forgot the second call got stale backend fact rows. For example, `setInstanceTransforms` originally only
   advanced the content epoch, so swapping a primitive's instance slice without a following `bumpRevision()` left the
   backend geometry entry declaring the previous stream while commands named the new one; the picture stayed right and
   the stream was uploaded and swept every frame (`graphics-content-lifecycle.md` 6.5).
2. The content epoch advanced on every setter while the shape revision advanced only by hand, so two clocks that describe
   the same edits disagreed about who was responsible for announcing them.

The alternative considered was a common `IRevision` interface plus a unified `EditScope` across all revision-bearing
types.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep manual `Geometry` revision | No API change | A missed report is invisible; the content epoch and revision disagree; a settled caveat stays in the docs (`G11`) |
| B. A public `IRevision` interface + one `EditScope` type for every revision owner | One abstract spelling | Rejected (`G1` / `G4` / `G8` / `G10`): revision means four different things (bytes with atomic release/acquire, shape on the content thread, shading/program values, derived/immutable snapshots) with different bump side effects; no generic consumer exists; an interface adds a vtable/layout to `Geometry` (already a `Node`) and lets derived descriptions appear editable; an edit scope for observable setters is either optional (a setter outside it can still forget) or hides simple setters behind a handle, while `Buffer::Edit` exists precisely because raw pointer writes are unobservable |
| C. **Shape setters bump `Geometry::revision()` themselves**; no new public interface or scope | The ordinary edit announces itself; the content epoch and shape revision agree; explicit report stays as the escape hatch | Setters must distinguish a real shape change from a no-op; geometry-level defaults still do not move the revision (they are not part of the shape description) |

## Decision

Chose **C**.

1. `Geometry::revision()` is the revision of the immutable shape value `GeometryDescription` (the channels and the
   primitive list, including each primitive's own values). Every accepted shape setter that would change what
   `description()` builds bumps it once:
   - `addBuffer` / `removeBuffer` (the canonical `setPositions` / `setNormals` / `setTexcoords2` / `setTexcoords3` /
     `setColors` delegate to `addBuffer`);
   - `addPrimitive` / `setPrimitive` / `clearPrimitives`;
   - `setInstanceTransforms` when the slice actually changes;
   - `setInstanceCount` / `clearInstanceCount` when the primitive value changes.
   A call that states the same channel, assigns the same primitive, removes an absent channel, clears an empty list, or
   re-states the same slice/count is a no-op and announces nothing. Installing a POSITION channel on a primitive-less
   geometry still states the default draw and counts as one shape change. `setInstanceTransforms` with an unchanged slice
   still re-announces the content epoch (`invalidateBounds`), because the bytes behind the slice may have moved, but does
   not move the shape revision: bytes belong to `Buffer::revision()`.
2. `setMaterial()` / `setProgram()` geometry-level defaults are not part of `GeometryDescription`; they only advance the
   Node content epoch, like `Node` properties. A primitive's own material/program/instance values are part of the
   primitive value the description carries, so changing them through `setPrimitive()` moves the revision.
3. `setRevision()` and `bumpRevision()` remain as the explicit out-of-band report (for example a host mirroring an
   external model version). A shape setter afterwards bumps from whatever value that report left. Backlog T106 (a report
   may still lower the counter) is unchanged and does not gate this batch.
4. No `IRevision` interface and no unified `EditScope` were added. `Buffer::Edit` and `Scene::Edit` keep their distinct
   roles (unobservable raw writes; one publication batch). `models::Shape` still leaves its revision to its holder; it
   is outside this graphics-side batch and is tracked as backlog T122.
5. `Geometry::revision()` keeps its unqualified name, uniform with `Buffer` / `Material` / `Light` / `ShaderProgram` /
   `Shape`. Its contract names the scope in the first sentence: the shape description. `GeometryDescription::revision()`
   and `ContentRef::revision` are unchanged.
6. A derived-cache consequence surfaced while implementing this: `detail::DerivedStreamCache` keyed local bounds and
   pick trees with the leaf's `geometry_revision` in addition to the exact stream fields. That counter counts edits of
   one `Geometry` object, not what the stream is, so two placements cloned from one immutable stream whose construction
   sequences differed (for example the prototype installed and replaced the default draw while the clone cleared and
   re-added it) no longer shared one bounds scan or tree. The key now holds exact stream identity only (buffer address +
   buffer revision + slice fields + topology/index slice); the per-object `Geometry::localBounds()` / `Geometry::bvh()`
   caches still key on the geometry revision.

## Rejected options

- **Keep the manual protocol and only document it.** `G11`: the common path still depends on a caller remembering a
  second call, and the existing caveat (`graphics-content-lifecycle.md` 6.5) is that failure's own record.
- **`IRevision` as a public polymorphic interface.** `G1` / `G4` / `G8` / `G10`: "has a revision counter" is a structural
  trait, not one domain concept; its implementations have different thread contracts, bump side effects and read-only
  descriptions, and there is no generic consumer. A compile-time concept at a future consumer is the right shape if one
  ever appears.
- **One unified `EditScope` for Geometry and the other content types.** Setters are already observable; a scope would
  only merge several bumps into one, which no consumer observes (revision is compare-only and descriptions are built
  lazily). Making it mandatory would hide simple setters behind a handle; making it optional leaves the forgotten-call
  hole open.
- **Bump the revision from `setMaterial()` / `setProgram()` too.** Their values are not in `GeometryDescription`, so a
  new revision would create a new description identity with the same shape and force a needless backend row rebuild;
  the content epoch already carries command-list invalidation.

## Consequences

- Shape edits through the normal API announce themselves; callers only use `setRevision()` / `bumpRevision()` for an
  out-of-band report. The `setMaterial()` / `setProgram()` defaults remain content-epoch-only and are documented as not
  part of the shape description.
- `FpsOverlay::writePattern` relies on `setPositions()` and no longer calls `bumpRevision()`; vk test helpers likewise.
- `GeometryDescription` identity tracks exactly the shape description's changes; a primitive's own material/program/count
  changes count because the description carries the primitive value.
- `DerivedStreamCache` shares bounds and trees across identical streams regardless of each leaf's edit history.
- No public symbol, layout or ABI surface changed; `check_backend_abi.py` stays at 43u.

## Evidence

- `GeometryTest.NormalsChannelAndRevision` (channel add/re-add/remove and no-op),
  `GeometryTest.PrimitiveAndInstanceEditsAnnounceTheShapeChange` (primitives, instance slice/count, unchanged-slice content
  re-announce only), `GeometryTest.MaterialAndProgramAreGeometryDefaultsNotBatchWrites` (defaults move content epoch only;
  primitive-level setPrimitive moves revision), `GeometryTest.RevisionCanBeReportedByHand` (explicit report then setter
  bumps from it), `GeometryTest.TexcoordChannelUsesTheCanonicalLocation`, `GeometryTest.OpenAttributeChannelList`.
- `GraphicsDerivedCacheTest.SharedBoundsAndTriangleTreeAcrossModelPlacements` and
  `SegmentTreeBuildsOnceAcrossClonedPlacements` (stream sharing independent of leaf revision history).
- Suites: `test_graphics`, `test_vk`, `test_gui`, `test_appfw`; documentation and ABI gates.

## Amendment 2026-12-31

The shape-setter auto-bump decision stands. Two implementation details recorded above were refined by
`ADR-2026-12-31-graphics-live-rows-and-explicit-edit-contracts.md`: a same-slice `setInstanceTransforms()` is now a
true no-op (bytes are announced only on the buffer, and scene queries read live rows refreshed from the watches), and
T106 is closed by making `setRevision()` refuse a lower value with `std::invalid_argument` on `Geometry`, `Buffer` and
`Shape`. Per-primitive edit failures now throw instead of incrementing a side counter.

## Amendment 2026-12-31: model shapes follow the same rule

`models::Shape` value setters now announce their own revision too (`Box` / `Cone` / `Cylinder` / `Sphere` /
`Ellipsoid`, `Mesh`, `PointCloud`, `MixedMesh::setFaceOffsets()`), with `BrepShape` kept as the explicit exception whose
paired body revision is reported by its producer. `Mesh::set*Buffer()` became `void` + `std::invalid_argument`, and
value comparisons are defaulted on the descriptor types. See
`ADR-2026-12-31-models-shape-setters-announce-their-revision.md` and
`ADR-2026-12-31-value-equality-and-host-boundary-validation.md`.
