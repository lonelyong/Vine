# ADR-2026-12-31: One stream identity value for per-object and scene caches

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-geometry.md` 2.6 / F24 / F33 / C10 / T12;
  `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `src/viz/graphics/src/Geometry.cpp`,
  `src/viz/graphics/src/DerivedStreamCache.cpp`.

## Background

Two sets of cache keys described the same "exact stream identity" rule: `Geometry`'s private `LocalBoundsCache` /
`TriangleIndexKey` (per-object bounds and prepared trees) and `DerivedStreamCache`'s `LocalBoundsKey` /
`StreamTreeKey` (scene-shared bounds and lazy trees). They were written twice and had already drifted in shape:

- the per-object triangle key stored resolved `first_vertex` / `vertex_count` / `first_index` / `index_count`, while
  the scene key stored raw `offset` / `scalar_count` / `first` / `count`;
- both had to repeat the same validity rule (`positions != null && components >= 3 && !empty`);
- any future field of a stream identity (a stride rule, a new slice field) had to be added to four places and could
  miss one silently (`G1` / `G12`).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Leave the two key families as they are | No layout change | Two definitions of one identity rule; field drift is silent and already present |
| B. Put a private `StreamIdentity.hpp` under `src/` and keep keys by value in `Geometry` | Clean private header | `Geometry.hpp` is installed/public and cannot include a `src/` header; keeping keys in `Geometry` layout would need a public duplicate anyway |
| C. **Expose the shared identity values in `Geometry.hpp` `detail` and use them in both caches** | One definition of the fields, validity and composition; both caches compare the same values | Adds three documented `detail` values/three helpers to a public SDK header; `Geometry`'s private key slot grows for `DrawStreamIdentity` (raw slice fields) and ABI moves once |

## Decision

Chose **C**.

1. `vn::graphics::detail` defines:
   - `ChannelStreamIdentity{ buffer, revision, offset, scalar_count, components }`,
   - `IndexStreamIdentity{ buffer, revision, first, count }`,
   - `DrawStreamIdentity{ positions, indices, topology }`,
   with defaulted equality, plus `positionStreamIdentity(const AttributeChannel*)`,
   `indexStreamIdentity(const Primitive&)` and `drawStreamIdentity(const ChannelStreamIdentity&, const Primitive&)`.
   `positionStreamIdentity` owns the one validity rule (channel present, buffer present, `components >= 3`, non-empty).
2. `Geometry::LocalBoundsCache` embeds `detail::ChannelStreamIdentity`; `Geometry::TriangleTreeSlot` embeds
   `detail::DrawStreamIdentity` (the old nested `LocalBoundsCache` field list and `TriangleIndexKey` are gone).
   `Geometry::triangleIndexKey()` composes the same identity helper the scene cache uses.
3. `DerivedStreamCache` deletes its `LocalBoundsKey` / `StreamTreeKey` structs and `make*Key` builders and indexes its
   `FlatIndex` tables by `ChannelStreamIdentity` / `DrawStreamIdentity`; only its hash functors stay local because
   hashing is a cache-table concern, not the identity value's contract. Lease validation reads
   `key.positions.buffer` / `.revision` and `key.indices.buffer` / `.revision`.
4. The key stays ownership-free: a pointer plus the buffer's revision, slice and stride. Weak leases remain beside it in
   the scene cache; the per-object cache is owned by the Geometry whose channel already holds the buffer.
5. No geometry revision enters either key; bytes belong to `Buffer::revision()`, shape belongs to
   `Geometry::revision()`. All key fields are raw slice fields, so `scalar_count == 0` keeps its "to the end" rule and
   a growing buffer is caught by its revision.

## Consequences

- Adding a slice/stride field or changing the usability rule is one edit in `Geometry.hpp`, consumed by both caches.
- Both caches miss and hit on exactly the same stream changes; the scene cache and per-object cache keys are the same
  value for the same draw.
- `Geometry`'s private `TriangleTreeSlot` layout grows by 8 bytes because the shared `DrawStreamIdentity` keeps raw
  slice fields; `VN_RENDER_BACKEND_ABI_VERSION` covers that move (46u together with the row-box/layer-cache removal).
- `DerivedStreamCache`'s hash functors stay local implementation detail; no public hashing API is added.

## Evidence

- `GeometryTest.AHandBuiltDrawPreparesItsOwnTree`, `GeometryTest.MovingTheStreamDropsThePreparedTree`,
  `GeometryTest.TwoDrawsOverOneIndexStreamShareOneTree`, `GeometryTest.TwoDrawsOverTheSameStreamShareOneTree`,
  `SceneTest.TheLocalDataBoxCacheKeysOnTheChannelStride`,
  `GraphicsDerivedCacheTest.BoundsRecomputeOnRevisionSliceAndNewBuffer`,
  `GraphicsDerivedCacheTest.SharedBoundsAndTriangleTreeAcrossModelPlacements`,
  `GraphicsDerivedCacheTest.SegmentTreeBuildsOnceAcrossClonedPlacements`.
- Suites: `test_graphics`, `test_vk`, `test_gui`; ABI gate at 46u.
