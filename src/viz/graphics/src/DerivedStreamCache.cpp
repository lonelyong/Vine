#include "DerivedStreamCache.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/geom/spatial/BvhBuilder.hpp>
#include <vine/geom/spatial/TriangleBvh.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

#include "FlatIndex.hpp"
#include "LineStream.hpp"
#include "TriangleStream.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

namespace
{

using vn::geom::spatial::Aabbd;
using vn::geom::spatial::Bvh;
using vn::geom::spatial::BvhBuilder;
using vn::math::Vec3d;

std::size_t hashCombine(std::size_t seed, std::size_t value) noexcept
{
    return seed ^ (value + static_cast<std::size_t>(0x9E3779B97F4A7C15ULL) + (seed << 6U) + (seed >> 2U));
}

std::size_t hashPointer(const void* pointer) noexcept
{
    return std::hash<const void*>{}(pointer);
}

/// The exact source-stream identity of a local-bounds entry.
struct LocalBoundsKey {
    const void*   buffer{ nullptr };
    std::uint64_t buffer_revision{ 0 };
    std::size_t   offset{ 0 };
    std::size_t   scalar_count{ 0 };
    std::uint32_t components{ 0 };
    std::size_t   first_vertex{ 0 };
    std::size_t   vertex_count{ 0 };
    std::uint64_t geometry_revision{ 0 };

    bool operator==(const LocalBoundsKey& other) const noexcept = default;
};

struct LocalBoundsKeyHash {
    std::size_t operator()(const LocalBoundsKey& key) const noexcept
    {
        std::size_t seed = hashPointer(key.buffer);
        seed             = hashCombine(seed, static_cast<std::size_t>(key.buffer_revision));
        seed             = hashCombine(seed, key.offset);
        seed             = hashCombine(seed, key.scalar_count);
        seed             = hashCombine(seed, key.components);
        seed             = hashCombine(seed, key.first_vertex);
        seed             = hashCombine(seed, key.vertex_count);
        seed             = hashCombine(seed, static_cast<std::size_t>(key.geometry_revision));
        return seed;
    }
};

/// The exact source-stream identity of a triangle or segment tree entry.
struct StreamTreeKey {
    const void*   positions{ nullptr };
    std::uint64_t positions_revision{ 0 };
    std::size_t   positions_offset{ 0 };
    std::size_t   positions_scalar_count{ 0 };
    std::uint32_t positions_components{ 0 };
    std::size_t   first_vertex{ 0 };
    std::size_t   vertex_count{ 0 };
    const void*   indices{ nullptr };
    std::uint64_t indices_revision{ 0 };
    std::size_t   indices_first_raw{ 0 };
    std::size_t   indices_count_raw{ 0 };
    std::size_t   first_index{ 0 };
    std::size_t   index_count{ 0 };
    Topology      topology{ Topology::Triangles };
    std::uint64_t geometry_revision{ 0 };

    bool operator==(const StreamTreeKey& other) const noexcept = default;
};

struct StreamTreeKeyHash {
    std::size_t operator()(const StreamTreeKey& key) const noexcept
    {
        std::size_t seed = hashPointer(key.positions);
        seed             = hashCombine(seed, static_cast<std::size_t>(key.positions_revision));
        seed             = hashCombine(seed, key.positions_offset);
        seed             = hashCombine(seed, key.positions_scalar_count);
        seed             = hashCombine(seed, key.positions_components);
        seed             = hashCombine(seed, key.first_vertex);
        seed             = hashCombine(seed, key.vertex_count);
        seed             = hashCombine(seed, hashPointer(key.indices));
        seed             = hashCombine(seed, static_cast<std::size_t>(key.indices_revision));
        seed             = hashCombine(seed, key.indices_first_raw);
        seed             = hashCombine(seed, key.indices_count_raw);
        seed             = hashCombine(seed, key.first_index);
        seed             = hashCombine(seed, key.index_count);
        seed             = hashCombine(seed, static_cast<std::size_t>(key.topology));
        seed             = hashCombine(seed, static_cast<std::size_t>(key.geometry_revision));
        return seed;
    }
};

std::optional<LocalBoundsKey> makeLocalBoundsKey(const Geometry& geometry, const AttributeChannel*& positions)
{
    positions = geometry.buffer(attributeLocation(VertexAttribute::Position));
    if (positions == nullptr || positions->values == nullptr || positions->components < 3u || positions->empty()) {
        return std::nullopt;
    }
    LocalBoundsKey key;
    key.buffer            = positions->values.get();
    key.buffer_revision   = positions->values->revision();
    key.offset            = positions->offset;
    key.scalar_count      = positions->scalarCount;
    key.components        = positions->components;
    key.first_vertex      = positions->offset / positions->components;
    key.vertex_count      = positions->vertexCount();
    key.geometry_revision = geometry.revision();
    return key;
}

std::optional<StreamTreeKey> makeStreamTreeKey(const Geometry& geometry, std::size_t draw, bool triangle)
{
    const Primitive* primitive = geometry.primitive(draw);
    if (primitive == nullptr) {
        return std::nullopt;
    }
    if (triangle) {
        if (!isTriangleTopology(primitive->topology)) {
            return std::nullopt;
        }
    }
    else if (primitive->topology != Topology::Lines && primitive->topology != Topology::LineStrip) {
        return std::nullopt;
    }
    const AttributeChannel* positions = geometry.buffer(attributeLocation(VertexAttribute::Position));
    if (positions == nullptr || positions->values == nullptr || positions->components < 3u || positions->empty()) {
        return std::nullopt;
    }
    StreamTreeKey key;
    key.positions              = positions->values.get();
    key.positions_revision     = positions->values->revision();
    key.positions_offset       = positions->offset;
    key.positions_scalar_count = positions->scalarCount;
    key.positions_components   = positions->components;
    key.first_vertex           = positions->offset / positions->components;
    key.vertex_count           = positions->vertexCount();
    if (primitive->indices.values != nullptr) {
        key.indices             = primitive->indices.values.get();
        key.indices_revision    = primitive->indices.values->revision();
        key.indices_first_raw   = primitive->indices.first;
        key.indices_count_raw   = primitive->indices.count;
        key.first_index         = primitive->indices.begin();
        key.index_count         = primitive->indices.size();
    }
    key.topology          = primitive->topology;
    key.geometry_revision = geometry.revision();
    return key;
}

template <typename T>
bool sourceLeaseMatches(const wptr<const vn::Buffer<T>>& lease, const void* buffer, std::uint64_t revision, bool present)
{
    if (!present) {
        return lease.expired(); // an entry without a source holds no lease
    }
    const sptr<const vn::Buffer<T>> live = lease.lock();
    return live != nullptr && live.get() == buffer && live->revision() == revision;
}

struct BoundsEntry {
    wptr<const vn::Buffer<float>> positions{};
    Aabbd                         box{};
};

struct TreeEntry {
    wptr<const vn::Buffer<float>>        positions{};
    wptr<const vn::Buffer<std::uint32_t>> indices{};
    std::shared_ptr<const Bvh<double>>   tree{};
};

struct SegmentEntry {
    wptr<const vn::Buffer<float>>        positions{};
    wptr<const vn::Buffer<std::uint32_t>> indices{};
    std::shared_ptr<const SegmentBvh>    tree{};
};

struct SegmentBuildItem {
    Aabbd         bounds{};
    std::uint32_t ordinal{ 0 };
};

constexpr std::uint32_t kSegmentTreeLeafSize = 8u;

std::uint32_t buildSegmentTree(std::vector<SegmentBuildItem>& items, std::vector<SegmentBvhNode>& nodes,
                               std::vector<std::uint32_t>& order, std::uint32_t begin, std::uint32_t end)
{
    Aabbd bounds = Aabbd::empty();
    for (std::uint32_t index = begin; index < end; ++index) {
        bounds.expandBy(items[index].bounds);
    }
    const std::uint32_t node_index = static_cast<std::uint32_t>(nodes.size());
    nodes.push_back(SegmentBvhNode{});
    if (end - begin <= kSegmentTreeLeafSize) {
        SegmentBvhNode node;
        node.bounds = bounds;
        node.first  = static_cast<std::uint32_t>(order.size());
        node.count  = end - begin;
        for (std::uint32_t index = begin; index < end; ++index) {
            order.push_back(items[index].ordinal);
        }
        nodes[node_index] = node;
        return node_index;
    }
    const auto size = bounds.size();
    int        axis = 0;
    if (size.y > size.x) {
        axis = 1;
    }
    if ((axis == 0 ? size.x : size.y) < size.z) {
        axis = 2;
    }
    const auto center_on_axis = [axis](const SegmentBuildItem& item) {
        const auto minimum = item.bounds.min();
        const auto maximum = item.bounds.max();
        switch (axis) {
        case 0: return 0.5 * (minimum.x + maximum.x);
        case 1: return 0.5 * (minimum.y + maximum.y);
        default: return 0.5 * (minimum.z + maximum.z);
        }
    };
    const std::uint32_t middle = begin + (end - begin) / 2u;
    std::nth_element(items.begin() + begin, items.begin() + middle, items.begin() + end,
                     [&](const SegmentBuildItem& lhs, const SegmentBuildItem& rhs) {
                         return center_on_axis(lhs) < center_on_axis(rhs);
                     });
    const std::uint32_t left  = buildSegmentTree(items, nodes, order, begin, middle);
    const std::uint32_t right = buildSegmentTree(items, nodes, order, middle, end);
    SegmentBvhNode      node;
    node.bounds = bounds;
    node.left   = left;
    node.right  = right;
    nodes[node_index] = node;
    return node_index;
}

} // namespace

struct DerivedStreamCache::Impl {
    FlatIndex<LocalBoundsKey, BoundsEntry, LocalBoundsKeyHash> bounds_entries{};
    FlatIndex<StreamTreeKey, TreeEntry, StreamTreeKeyHash>     triangle_entries{};
    FlatIndex<StreamTreeKey, SegmentEntry, StreamTreeKeyHash>  segment_entries{};
    DerivedStreamCache::Stats                                  stats{};
    std::uint64_t                                              bound_inserts{ 0 };
    std::uint64_t                                              triangle_inserts{ 0 };
    std::uint64_t                                              segment_inserts{ 0 };

    static bool pruneDue(std::size_t size, std::uint64_t& insert_count) noexcept
    {
        ++insert_count;
        // Small scenes sweep eagerly (tests/editing see stale leases drop at once); large scenes amortise the sweep.
        return size <= 64u || (insert_count & 63u) == 0u;
    }
};

namespace
{
thread_local DerivedStreamCache* s_active_derived_cache = nullptr;
}

DerivedStreamCache* activeDerivedStreamCache() noexcept
{
    return s_active_derived_cache;
}

DerivedStreamCache* exchangeDerivedStreamCache(DerivedStreamCache* cache) noexcept
{
    DerivedStreamCache* previous = s_active_derived_cache;
    s_active_derived_cache       = cache;
    return previous;
}

DerivedStreamCache::DerivedStreamCache()
  : impl_(std::make_unique<Impl>())
{}

DerivedStreamCache::~DerivedStreamCache() = default;

Aabbd DerivedStreamCache::localBounds(const Geometry& geometry)
{
    const AttributeChannel* positions = nullptr;
    const std::optional<LocalBoundsKey> key = makeLocalBoundsKey(geometry, positions);
    if (!key.has_value()) {
        return Aabbd::empty();
    }
    auto& entries = impl_->bounds_entries;
    if (BoundsEntry* const found = entries.find(*key)) {
        if (sourceLeaseMatches(found->positions, key->buffer, key->buffer_revision, true)) {
            ++impl_->stats.bounds_cache_hits;
            return found->box;
        }
        (void)entries.erase(*key);
        ++impl_->stats.stale_entries_dropped;
    }
    const std::uint64_t scans_before = geometry.localBoundsComputationCount();
    const Aabbd         box          = geometry.localBounds();
    if (geometry.localBoundsComputationCount() != scans_before) {
        ++impl_->stats.bounds_scans;
    }
    (void)entries.insertOrAssign(*key, BoundsEntry{ wptr<const vn::Buffer<float>>(positions->values), box });
    if (Impl::pruneDue(entries.size(), impl_->bound_inserts)) {
        (void)entries.eraseIf([this](const LocalBoundsKey& entry_key, const BoundsEntry& entry) {
            if (sourceLeaseMatches(entry.positions, entry_key.buffer, entry_key.buffer_revision, true)) {
                return false;
            }
            ++impl_->stats.stale_entries_dropped;
            return true;
        });
    }
    return box;
}

std::shared_ptr<const Bvh<double>> DerivedStreamCache::triangleTree(const Geometry& geometry, std::size_t draw)
{
    const std::optional<StreamTreeKey> key = makeStreamTreeKey(geometry, draw, true);
    if (!key.has_value()) {
        return {};
    }
    auto& entries = impl_->triangle_entries;
    if (TreeEntry* const found = entries.find(*key)) {
        const bool positions_live = sourceLeaseMatches(found->positions, key->positions, key->positions_revision, true);
        const bool indices_live   = sourceLeaseMatches(found->indices, key->indices, key->indices_revision, key->indices != nullptr);
        if (positions_live && indices_live) {
            ++impl_->stats.triangle_tree_hits;
            return found->tree;
        }
        (void)entries.erase(*key);
        ++impl_->stats.stale_entries_dropped;
    }
    DrawTriangleStream view(geometry, draw);
    if (!view.valid() || view.stream().triangleCount() == 0u) {
        return {};
    }
    auto tree = std::make_shared<Bvh<double>>();
    if (!vn::geom::spatial::buildTriangleBvh(*tree, view.stream(), pickTreeBuilder())) {
        return {};
    }
    tree->seal();
    std::shared_ptr<const Bvh<double>> shared = tree;
    const AttributeChannel*            positions = geometry.buffer(attributeLocation(VertexAttribute::Position));
    const Primitive*                   primitive = geometry.primitive(draw);
    TreeEntry                          entry;
    if (positions != nullptr && positions->values != nullptr) {
        entry.positions = wptr<const vn::Buffer<float>>(positions->values);
    }
    if (primitive != nullptr && primitive->indices.values != nullptr) {
        entry.indices = wptr<const vn::Buffer<std::uint32_t>>(primitive->indices.values);
    }
    entry.tree = shared;
    (void)entries.insertOrAssign(*key, std::move(entry));
    ++impl_->stats.triangle_tree_builds;
    if (Impl::pruneDue(entries.size(), impl_->triangle_inserts)) {
        (void)entries.eraseIf([this](const StreamTreeKey& entry_key, const TreeEntry& entry) {
            const bool positions_live = sourceLeaseMatches(entry.positions, entry_key.positions, entry_key.positions_revision, true);
            const bool indices_live   = sourceLeaseMatches(entry.indices, entry_key.indices, entry_key.indices_revision, entry_key.indices != nullptr);
            if (positions_live && indices_live) {
                return false;
            }
            ++impl_->stats.stale_entries_dropped;
            return true;
        });
    }
    return shared;
}

std::shared_ptr<const SegmentBvh> DerivedStreamCache::segmentTree(const Geometry& geometry, std::size_t draw)
{
    const std::optional<StreamTreeKey> key = makeStreamTreeKey(geometry, draw, false);
    if (!key.has_value()) {
        return {};
    }
    const LineSegmentView view(geometry, draw);
    if (!view.valid() || view.segmentCount() < kLazyPickTreeSegmentCount ||
        view.segmentCount() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        return {};
    }
    auto& entries = impl_->segment_entries;
    if (SegmentEntry* const found = entries.find(*key)) {
        const bool positions_live = sourceLeaseMatches(found->positions, key->positions, key->positions_revision, true);
        const bool indices_live   = sourceLeaseMatches(found->indices, key->indices, key->indices_revision, key->indices != nullptr);
        if (positions_live && indices_live) {
            ++impl_->stats.segment_tree_hits;
            return found->tree;
        }
        (void)entries.erase(*key);
        ++impl_->stats.stale_entries_dropped;
    }
    std::vector<SegmentBuildItem> items;
    items.reserve(view.segmentCount());
    for (std::size_t ordinal = 0; ordinal < view.segmentCount(); ++ordinal) {
        Vec3d a;
        Vec3d b;
        if (!view.segmentAt(ordinal, a, b)) {
            continue; // invalid corner: skip without renumbering later segments
        }
        if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z) || !std::isfinite(b.x) ||
            !std::isfinite(b.y) || !std::isfinite(b.z)) {
            return {}; // unindexable stream: preserve the exact linear walk
        }
        SegmentBuildItem item;
        item.ordinal = static_cast<std::uint32_t>(ordinal);
        item.bounds  = Aabbd::empty();
        item.bounds.expandBy(a);
        item.bounds.expandBy(b);
        items.push_back(item);
    }
    if (items.empty()) {
        return {};
    }
    auto tree = std::make_shared<SegmentBvh>();
    tree->nodes.reserve(items.size() * 2u);
    tree->order.reserve(items.size());
    (void)buildSegmentTree(items, tree->nodes, tree->order, 0u, static_cast<std::uint32_t>(items.size()));
    std::shared_ptr<const SegmentBvh> shared = tree;
    const AttributeChannel*           positions = geometry.buffer(attributeLocation(VertexAttribute::Position));
    const Primitive*                  primitive = geometry.primitive(draw);
    SegmentEntry                      entry;
    if (positions != nullptr && positions->values != nullptr) {
        entry.positions = wptr<const vn::Buffer<float>>(positions->values);
    }
    if (primitive != nullptr && primitive->indices.values != nullptr) {
        entry.indices = wptr<const vn::Buffer<std::uint32_t>>(primitive->indices.values);
    }
    entry.tree = shared;
    (void)entries.insertOrAssign(*key, std::move(entry));
    ++impl_->stats.segment_tree_builds;
    if (Impl::pruneDue(entries.size(), impl_->segment_inserts)) {
        (void)entries.eraseIf([this](const StreamTreeKey& entry_key, const SegmentEntry& entry) {
            const bool positions_live = sourceLeaseMatches(entry.positions, entry_key.positions, entry_key.positions_revision, true);
            const bool indices_live   = sourceLeaseMatches(entry.indices, entry_key.indices, entry_key.indices_revision, entry_key.indices != nullptr);
            if (positions_live && indices_live) {
                return false;
            }
            ++impl_->stats.stale_entries_dropped;
            return true;
        });
    }
    return shared;
}

DerivedStreamCache::Stats DerivedStreamCache::stats() const noexcept
{
    return impl_->stats;
}

std::uint64_t DerivedStreamCache::boundsScanCount() const noexcept
{
    return impl_->stats.bounds_scans;
}

std::uint64_t DerivedStreamCache::triangleTreeBuildCount() const noexcept
{
    return impl_->stats.triangle_tree_builds;
}

std::uint64_t DerivedStreamCache::segmentTreeBuildCount() const noexcept
{
    return impl_->stats.segment_tree_builds;
}

std::uint64_t DerivedStreamCache::segmentTestCount() const noexcept
{
    return impl_->stats.segment_tests;
}

void DerivedStreamCache::recordSegmentTest() noexcept
{
    ++impl_->stats.segment_tests;
}

void DerivedStreamCache::recordSegmentTreeQuery() noexcept
{
    ++impl_->stats.segment_tree_queries;
}

void DerivedStreamCache::recordLinearSegmentWalk() noexcept
{
    ++impl_->stats.linear_segment_walks;
}

Aabbd derivedLocalBounds(const Geometry& geometry, DerivedStreamCache& cache)
{
    return cache.localBounds(geometry);
}

Aabbd derivedGeometrySubtreeBounds(const Geometry& geometry, DerivedStreamCache& cache)
{
    const Aabbd data_box = cache.localBounds(geometry);
    const std::span<const Primitive> primitives = geometry.primitives();
    if (primitives.empty()) {
        return data_box;
    }
    Aabbd box = Aabbd::empty();
    for (const Primitive& primitive : primitives) {
        if (!primitive.hasInstances()) {
            box.expandBy(data_box);
            continue;
        }
        const std::size_t instances = primitive.instanceCount();
        for (std::size_t instance = 0u; instance < instances; ++instance) {
            const std::optional<vn::math::Mat4d> matrix = primitive.instanceMatrix(instance);
            if (matrix.has_value()) {
                box.expandBy(data_box.transformed(*matrix));
            }
        }
    }
    return box;
}

} // namespace detail

VN_GRAPHICS_NS_END
