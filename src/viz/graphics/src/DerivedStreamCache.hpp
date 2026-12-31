#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/geom/spatial/Bvh.hpp>
#include <vine/graphics/Geometry.hpp>

VN_GRAPHICS_NS_BEGIN

class Scene;

namespace detail
{

/// Segment count at or above which a scene line pick builds/uses the lazy segment BVH.
inline constexpr std::size_t kLazyPickTreeSegmentCount = 512u;

/**
 * @brief One node of the immutable local-space segment BVH (see DerivedStreamCache::segmentTree).
 *
 * @details
 * - A leaf has `count != 0`; its segment ordinals are `order[first .. first + count)`. An internal node has
 *   `count == 0` and names its two children (`left`, `right`).
 * - The tree is built over the valid segments only; the ordinals in @ref SegmentBvh::order keep the primitive's
 *   original segment numbering, including skipped invalid corners and odd/non-indexed slots.
 */
struct SegmentBvhNode {
    vn::geom::spatial::Aabbd bounds{};
    std::uint32_t             left{ 0 };
    std::uint32_t             right{ 0 };
    std::uint32_t             first{ 0 };
    std::uint32_t             count{ 0 };
};

/**
 * @brief An immutable, sealed segment BVH owned by @ref DerivedStreamCache.
 *
 * @details
 * - Built lazily on the first ray that reaches a large line primitive; never built at open. Nodes store local-space
 *   AABBs and leaves store original segment ordinals; the exact distance test and the reported ordinal still come
 *   from the line stream.
 */
struct SegmentBvh {
    std::vector<SegmentBvhNode> nodes{};
    std::vector<std::uint32_t>  order{};
};

/**
 * @brief The scene-owned shared derived-geometry cache: local bounds, lazy triangle BVHs and lazy segment BVHs.
 *
 * @details
 * - ENTRIES ARE KEYED BY EXACT STREAM IDENTITY. The key is the source buffer's address plus revision, the slice
 *   offset/count/components (raw and resolved), the primitive's index slice and topology. A geometry's own revision
 *   is deliberately NOT part of it: it counts edits on one leaf, not what the stream is, so two placements cloned
 *   from one immutable stream must share the entry whatever their edit histories were. Each entry also holds a WEAK
 *   lease of the source buffer(s); a lookup validates that every lease still locks to the key's buffer and revision
 *   before answering from it. A buffer destroyed and replaced by a new one at the same address with a restarted
 *   revision therefore cannot hit the old bounds or tree: the old lease is expired and the entry is dropped.
 * - OWNED BY THE SCENE PUBLISHER. Scene traversal, scene bounds baking and scene picks consult this cache through the
 *   internal scene context; public `Geometry::localBounds()` / `Geometry::bvh()` keep their per-object behaviour and
 *   the public Geometry/Scene layouts do not change.
 * - LAZY AND IMMUTABLE VALUES. Bounds are computed on the first need and shared across placements of one immutable
 *   stream. Triangle and segment trees are built only when a ray has already passed the placement's bounds gate; a
 *   built tree is immutable and shared (one reference count) across placements. Nothing is built at scene open.
 * - NOT THREAD-SAFE: it belongs to the content thread, like its owning ScenePublisher. A built tree itself is
 *   immutable and safe to read concurrently after publication.
 * - NO B-REP VOCABULARY AND NO PROCESS-GLOBAL STATE: this is a generic geometry-derived cache of one scene.
 */
class DerivedStreamCache final
{
  public:
    /// Structural witnesses of the cache's work (monotonic counters since construction).
    struct Stats {
        /// Vertex scans actually performed to derive a local box through this cache.
        std::uint64_t bounds_scans{ 0 };
        /// Local-box lookups answered by a validated live cache entry.
        std::uint64_t bounds_cache_hits{ 0 };
        /// Stale entries dropped because a source lease expired or its revision/pointer no longer matched.
        std::uint64_t stale_entries_dropped{ 0 };
        /// Triangle BVHs built through this cache.
        std::uint64_t triangle_tree_builds{ 0 };
        /// Triangle BVH lookups answered by a validated live cache entry.
        std::uint64_t triangle_tree_hits{ 0 };
        /// Segment BVHs built through this cache.
        std::uint64_t segment_tree_builds{ 0 };
        /// Segment BVH lookups answered by a validated live cache entry.
        std::uint64_t segment_tree_hits{ 0 };
        /// Exact segment distance tests run by scene line picks (tree or linear fallback).
        std::uint64_t segment_tests{ 0 };
        /// Scene line placements that used the segment tree.
        std::uint64_t segment_tree_queries{ 0 };
        /// Scene line placements that fell back to the exact linear walk (small/threshold or no tree).
        std::uint64_t linear_segment_walks{ 0 };
    };

  public:
    DerivedStreamCache();
    ~DerivedStreamCache();

    DerivedStreamCache(const DerivedStreamCache&)            = delete;
    DerivedStreamCache& operator=(const DerivedStreamCache&) = delete;

  public:
    /**
     * @brief Returns the local-space data box of @p geometry's position stream, scanning once per exact stream.
     *
     * @param geometry Geometry whose location-0 positions are bounded.
     * @return Local-space AABB (empty when no usable positions are present).
     */
    vn::geom::spatial::Aabbd localBounds(const Geometry& geometry);

    /**
     * @brief Returns (building lazily when missing) draw @p draw's shared triangle BVH.
     *
     * @param geometry Geometry to read.
     * @param draw     Primitive index.
     * @return The immutable tree, or null when the draw is not a triangle stream with usable triangles.
     */
    std::shared_ptr<const vn::geom::spatial::Bvh<double>> triangleTree(const Geometry& geometry, std::size_t draw);

    /**
     * @brief Returns (building lazily when missing) draw @p draw's shared segment BVH.
     *
     * @details
     * - A line primitive below @ref kLazyPickTreeSegmentCount has no tree (null is the answer).
     * - Invalid corners are skipped in the tree, but every leaf ordinal is the primitive's original segment ordinal.
     * - A segment with non-finite coordinates makes the stream unindexable: null is returned and the caller walks
     *   the stream linearly, preserving the exact linear semantics.
     *
     * @param geometry Geometry to read.
     * @param draw     Primitive index.
     * @return The immutable segment tree, or null for a small draw/unindexable stream/non-line draw.
     */
    std::shared_ptr<const SegmentBvh> segmentTree(const Geometry& geometry, std::size_t draw);

    /** @brief Returns a snapshot of the structural counters. */
    Stats stats() const noexcept;

    /** @brief Returns the number of vertex scans performed to derive local boxes through this cache. */
    std::uint64_t boundsScanCount() const noexcept;

    /** @brief Returns the number of triangle BVHs built through this cache. */
    std::uint64_t triangleTreeBuildCount() const noexcept;

    /** @brief Returns the number of segment BVHs built through this cache. */
    std::uint64_t segmentTreeBuildCount() const noexcept;

    /** @brief Returns the number of exact segment tests run by scene line picks. */
    std::uint64_t segmentTestCount() const noexcept;

    /** @brief Records one exact segment distance test. */
    void recordSegmentTest() noexcept;

    /** @brief Records one scene line placement query that used the segment tree. */
    void recordSegmentTreeQuery() noexcept;

    /** @brief Records one scene line placement walk that stayed linear. */
    void recordLinearSegmentWalk() noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief Returns @p geometry's local data box through @p cache (shared across placements of the same stream).
 *
 * @param geometry Geometry to bound.
 * @param cache    Scene-owned derived cache.
 * @return Local-space data box.
 */
vn::geom::spatial::Aabbd derivedLocalBounds(const Geometry& geometry, DerivedStreamCache& cache);

/**
 * @brief Returns @p geometry's local subtree box (data box expanded by visible instance placements) through @p cache.
 *
 * @param geometry Exact Geometry leaf.
 * @param cache    Scene-owned derived cache.
 * @return Local-frame subtree box.
 */
vn::geom::spatial::Aabbd derivedGeometrySubtreeBounds(const Geometry& geometry, DerivedStreamCache& cache);

/**
 * @brief Returns the scene-owned derived cache of @p scene, or null when the scene has no publisher.
 *
 * @param scene Scene to inspect.
 * @return Borrowed cache pointer; valid while the scene lives.
 */
DerivedStreamCache* sceneDerivedCache(const Scene& scene) noexcept;

/**
 * @brief Returns the derived cache active on this thread's current scene traversal, or null.
 *
 * @details
 * - The internal scene context hook: scene traversal and bounds baking install a scoped context around a walk so
 *   `Geometry::subtreeBounds()` (reached through `Node::subtreeBounds()` of a container) consults the scene-owned
 *   shared cache without changing the public Geometry/Scene headers. Direct calls outside such a walk see null and
 *   keep the per-object cache behavior.
 *
 * @return The active cache pointer, or null.
 */
DerivedStreamCache* activeDerivedStreamCache() noexcept;

/**
 * @brief Installs @p cache as the thread's active derived cache and returns the previous one.
 *
 * @param cache Cache to install (may be null).
 * @return The previous active cache pointer.
 */
DerivedStreamCache* exchangeDerivedStreamCache(DerivedStreamCache* cache) noexcept;

/**
 * @brief Installs a derived cache for the duration of one scope (the internal scene context).
 */
class ScopedDerivedStreamCache final
{
  public:
    /**
     * @brief Installs @p cache when non-null; a null cache leaves any outer context untouched.
     *
     * @param cache Borrowed cache pointer, or null.
     */
    explicit ScopedDerivedStreamCache(DerivedStreamCache* cache) noexcept
      : previous_(cache != nullptr ? exchangeDerivedStreamCache(cache) : nullptr)
      , active_(cache != nullptr)
    {}

    ~ScopedDerivedStreamCache()
    {
        if (active_) {
            (void)exchangeDerivedStreamCache(previous_);
        }
    }

    ScopedDerivedStreamCache(const ScopedDerivedStreamCache&)            = delete;
    ScopedDerivedStreamCache& operator=(const ScopedDerivedStreamCache&) = delete;

  private:
    DerivedStreamCache* previous_{ nullptr };
    bool                active_{ false };
};

} // namespace detail

VN_GRAPHICS_NS_END
