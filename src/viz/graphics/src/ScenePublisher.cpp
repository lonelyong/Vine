#include "ScenePublisher.hpp"

#include "DerivedStreamCache.hpp"
#include "DrawListBake.hpp"
#include "DrawListMemo.hpp"
#include "LineStream.hpp"
#include "TriangleStream.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/geom/spatial/BvhBuilder.hpp>
#include <vine/geom/spatial/TriangleBvh.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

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
    std::unordered_map<LocalBoundsKey, BoundsEntry, LocalBoundsKeyHash> bounds_entries{};
    std::unordered_map<StreamTreeKey, TreeEntry, StreamTreeKeyHash>     triangle_entries{};
    std::unordered_map<StreamTreeKey, SegmentEntry, StreamTreeKeyHash>  segment_entries{};
    DerivedStreamCache::Stats                                           stats{};
    std::uint64_t bound_inserts{ 0 };
    std::uint64_t triangle_inserts{ 0 };
    std::uint64_t segment_inserts{ 0 };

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
    auto  found   = entries.find(*key);
    if (found != entries.end()) {
        if (sourceLeaseMatches(found->second.positions, key->buffer, key->buffer_revision, true)) {
            ++impl_->stats.bounds_cache_hits;
            return found->second.box;
        }
        entries.erase(found);
        ++impl_->stats.stale_entries_dropped;
    }
    const std::uint64_t scans_before = geometry.localBoundsComputationCount();
    const Aabbd         box          = geometry.localBounds();
    if (geometry.localBoundsComputationCount() != scans_before) {
        ++impl_->stats.bounds_scans;
    }
    entries.emplace(*key, BoundsEntry{ wptr<const vn::Buffer<float>>(positions->values), box });
    if (Impl::pruneDue(entries.size(), impl_->bound_inserts)) {
        for (auto it = entries.begin(); it != entries.end();) {
            if (!sourceLeaseMatches(it->second.positions, it->first.buffer, it->first.buffer_revision, true)) {
                it = entries.erase(it);
                ++impl_->stats.stale_entries_dropped;
                continue;
            }
            ++it;
        }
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
    auto  found   = entries.find(*key);
    if (found != entries.end()) {
        const bool positions_live =
          sourceLeaseMatches(found->second.positions, key->positions, key->positions_revision, true);
        const bool indices_live = sourceLeaseMatches(found->second.indices, key->indices, key->indices_revision,
                                                     key->indices != nullptr);
        if (positions_live && indices_live) {
            ++impl_->stats.triangle_tree_hits;
            return found->second.tree;
        }
        entries.erase(found);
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
    entries.emplace(*key, std::move(entry));
    ++impl_->stats.triangle_tree_builds;
    if (Impl::pruneDue(entries.size(), impl_->triangle_inserts)) {
        for (auto it = entries.begin(); it != entries.end();) {
            const bool positions_live =
              sourceLeaseMatches(it->second.positions, it->first.positions, it->first.positions_revision, true);
            const bool indices_live = sourceLeaseMatches(it->second.indices, it->first.indices,
                                                         it->first.indices_revision, it->first.indices != nullptr);
            if (!positions_live || !indices_live) {
                it = entries.erase(it);
                ++impl_->stats.stale_entries_dropped;
                continue;
            }
            ++it;
        }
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
    auto  found   = entries.find(*key);
    if (found != entries.end()) {
        const bool positions_live =
          sourceLeaseMatches(found->second.positions, key->positions, key->positions_revision, true);
        const bool indices_live = sourceLeaseMatches(found->second.indices, key->indices, key->indices_revision,
                                                     key->indices != nullptr);
        if (positions_live && indices_live) {
            ++impl_->stats.segment_tree_hits;
            return found->second.tree;
        }
        entries.erase(found);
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
    entries.emplace(*key, std::move(entry));
    ++impl_->stats.segment_tree_builds;
    if (Impl::pruneDue(entries.size(), impl_->segment_inserts)) {
        for (auto it = entries.begin(); it != entries.end();) {
            const bool positions_live =
              sourceLeaseMatches(it->second.positions, it->first.positions, it->first.positions_revision, true);
            const bool indices_live = sourceLeaseMatches(it->second.indices, it->first.indices,
                                                         it->first.indices_revision, it->first.indices != nullptr);
            if (!positions_live || !indices_live) {
                it = entries.erase(it);
                ++impl_->stats.stale_entries_dropped;
                continue;
            }
            ++it;
        }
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

std::shared_ptr<const std::vector<vn::graphics::DrawItem>> noCommands()
{
    static const auto kNoCommands = std::make_shared<const std::vector<vn::graphics::DrawItem>>();
    return kNoCommands;
}

/**
 * @brief The one empty publication ("nothing to draw"), shared rather than built.
 *
 * @details
 * - What a mid-batch query answers before the scene ever published: `publish()` reports an empty handle there (nothing
 *   was `Posted`), and selecting from this value answers the same "nothing". One allocation for the whole process,
 *   like `noCommands`.
 *
 * @return The shared empty publication.
 */
SceneSnapshotPtr emptyPublication()
{
    static const auto kEmpty = std::make_shared<const SceneSnapshot>();
    return kEmpty;
}

namespace
{
/**
 * @brief Bumps every bounds stamp in @p node's subtree (a scene-level invalidation).
 *
 * One call per scene edit is rare enough that the O(nodes x depth) propagation invalidateBounds()
 * performs per node is not worth a second bump path.
 */
void invalidateBoundsUnder(Node& node)
{
    node.invalidateBounds();
    if (const auto* group = obj_cast<Group>(&node)) {
        for (const auto& child : group->children()) {
            invalidateBoundsUnder(*child);
        }
    }
}

} // namespace

ScenePublisher::ScenePublisher(vn::graphics::Scene& scene)
  : scene_(scene)
  , derived_cache_(std::make_unique<DerivedStreamCache>())
{}

ScenePublisher::~ScenePublisher() = default;

DerivedStreamCache& ScenePublisher::derivedCache() const noexcept
{
    return *derived_cache_;
}

DerivedStreamCache* ScenePublisher::cacheOf(const vn::graphics::Scene& scene) noexcept
{
    return scene.publisher_ != nullptr ? scene.publisher_->derived_cache_.get() : nullptr;
}

DerivedStreamCache* sceneDerivedCache(const vn::graphics::Scene& scene) noexcept
{
    return ScenePublisher::cacheOf(scene);
}

std::shared_ptr<const std::vector<vn::graphics::DrawItem>>
ScenePublisher::collectDrawItems(const vn::graphics::View& view) const
{
    // THE EMPTY ANSWER, SHARED rather than built: an empty scene asks for nothing, and paying an allocation for
    // "nothing" would make the cheap case the expensive one. A root that is no longer a ROOT is the same answer,
    // and the check runs BEFORE any cache lookup on purpose: a list built while the node was still this scene's
    // root must not answer for a scene that no longer draws it (see Scene::setRoot).
    //
    // NOT INSIDE AN EDIT BATCH: there the answer is the previous PUBLICATION (see snapshot), whatever the live flags
    // say - the batch holds every edit back, a root swap and a hide included, exactly as `publish()` reports it.
    if (edit_depth_ == 0 && (!scene_.visible_ || !scene_.hasRootedRoot() || !scene_.root_->isVisible())) {
        return noCommands();
    }

    // ONE SELECTION RULE. The content query answers from the SAME immutable publication a frame draws: the snapshot
    // is brought up to date (rows, boxes and the values a row carries) and `selectSnapshot` is THE view half - the
    // function the frame's source also runs. The direct walk (`selectFromBake` over the live rows) is gone, so a
    // rule change is one edit, not two (G1 / G5).
    //
    // INSIDE AN EDIT BATCH the answer is the previous publication, exactly as `publish()` reports it: one publication
    // per batch is the contract a frame rests on, and the content query says the same thing.
    const SceneSnapshotPtr current = snapshot();

    // The memo is the same `DrawListMemo` the frame's source uses, keyed by the publication's revision: a new
    // snapshot (an edit, a moved box, a value that moved) is a new key, so invalidation is the snapshot's own
    // rule rather than a second epoch to compare.
    const bool  memoising = content_frame_ != 0; // nothing is memoised until a frame is open (a caller drives it)
    if (memoising && content_memo_ == nullptr) {
        content_memo_ = std::make_unique<DrawListMemo>();
    }
    if (memoising) {
        if (DrawListMemo::Entry* hit = content_memo_->find(view.camera, view.viewport, view.layer_mask, current->revision)) {
            ++content_reuse_count_;
            hit->last_used_frame = content_frame_;
            return hit->commands;
        }
    }
    ++content_collect_count_;

    Selection selection = selectSnapshot(*current, view);
    // Into the shared list by MOVE: the selection's result is the only copy that ever exists.
    auto shared = std::make_shared<const std::vector<vn::graphics::DrawItem>>(std::move(selection.commands));
    if (memoising) {
        (void)content_memo_->store(view.camera, view.viewport, view.layer_mask, selection.viewport_used, current->revision, shared, content_frame_);
    }
    return shared;
}

vn::graphics::ScenePublishResult ScenePublisher::publish()
{
    // A BATCH HOLDS THE PUBLICATION BACK (see Scene::beginEdit): the previous snapshot stays the answer, so a frame that
    // lands mid-batch draws the state the batch started from - and the answer says which picture that is.
    if (edit_depth_ > 0) {
        return vn::graphics::ScenePublishResult{ vn::graphics::ScenePublishStatus::InsideBatch, published_snapshot_ };
    }

    // `snapshot` is the one builder: it brings the rows up to date, shares unchanged chunks with the previous
    // publication, and returns the cached value when nothing moved. Its revision is the publication id, so the
    // question "is this a new publication" is one comparison on the handle the caller already holds.
    const SceneSnapshotPtr published = snapshot();
    if (!published_snapshot_.valid() || published_snapshot_.revision() != published->revision) {
        published_snapshot_ = vn::graphics::SceneSnapshotRef{ published };
        return vn::graphics::ScenePublishResult{ vn::graphics::ScenePublishStatus::Posted, published_snapshot_ };
    }
    return vn::graphics::ScenePublishResult{ vn::graphics::ScenePublishStatus::Unchanged, published_snapshot_ };
}

const vn::graphics::SceneSnapshotRef& ScenePublisher::publishedSnapshot() const noexcept
{
    return published_snapshot_;
}

void ScenePublisher::beginEdit()
{
    // A COUNTER, not a flag: a helper that opens its own batch must compose with the caller's (see Scene::beginEdit).
    ++edit_depth_;
}

void ScenePublisher::endEdit()
{
    if (edit_depth_ > 0) {
        --edit_depth_;
    }
    // The version is NOT forced up here: nothing has been collected yet, so `bake_epoch_` may be behind the graph. The
    // next collection catches the published version up (see ensureRows) - and that collection is the one a frame's
    // publication reads, which is exactly where the whole batch has to be visible.
}

void ScenePublisher::setContentFrame(std::uint64_t frame)
{
    if (content_frame_ == frame) {
        return; // idempotent: every pass of a frame may announce the same token
    }
    const std::uint64_t previous = content_frame_;
    content_frame_               = frame;
    if (content_memo_ == nullptr) {
        return;
    }
    // ONE FRAME OF GRACE, then the entry goes (see DrawListMemo::beginFrame): this is what replaced "clear everything at
    // every frame boundary" - a list is kept while some view keeps asking for it.
    content_memo_->beginFrame(previous);
}

void ScenePublisher::invalidateContent()
{
    if (scene_.root_ != nullptr) {
        // WHAT THIS VERB IS FOR: an edit no setter could see (bytes written through a buffer, a custom node's own
        // state), plus the scene-level facts a REBUILD reads from the authored side - the scene's opacity is folded
        // into the table at build time. It is NOT needed for the two facts the derived side reads itself: the root
        // (the identity guard, see ensureRows) and the scene's visibility (read where the table is built), and
        // announcing for those would invalidate every node's box for a switch no node states.
        scene_.root_->announceContentChange();
        // The bounds caches are per node and keyed by ANNOUNCEMENTS, and the built-in setters already announce - so
        // what this reaches is the edit they could not see: data written through a buffer, a custom node's own state.
        // Bumping every stamp makes the next collect recompute every box once (and re-cache), which is what "picked
        // up at once" has to mean for the culling cache too.
        invalidateBoundsUnder(*scene_.root_);
    }
}

SceneSnapshotPtr ScenePublisher::snapshot() const
{
    // INSIDE AN EDIT BATCH THE ANSWER IS THE PREVIOUS PUBLICATION - one value, the one `publish()` answers
    // `InsideBatch` with - so a query, a frame source and a frame agree on "the state the batch started from" no matter
    // what the batch has edited so far. Building from the live rows here used to let a clear or a
    // root swap inside the batch discard the cache, and the query then answered the half-edited tree.
    if (edit_depth_ > 0) {
        return published_snapshot_.valid() ? published_snapshot_.published() : emptyPublication();
    }

    // Ensuring the rows is what makes the answer CURRENT: the build is keyed by the version, and the refresh is what
    // notices a box or material value that moved under it. The version compared is the PUBLISHED one, and that is
    // what keeps the edit batch's promise: it only advances outside a batch (see ensureRows).
    (void)ensureRows();
    const RowsVersion version = published_version_;

    SceneBake* rows = content_bake_.get();
    if (rows == nullptr) {
        return makeSceneSnapshot(SceneBake{}, version, nullptr);
    }
    const SceneSnapshotPtr& cached = publication_cache_;
    if (cached != nullptr && cached->version == version) {
        return cached; // nothing moved: the previous publication is still the answer
    }

    SceneSnapshotPtr published = makeSceneSnapshot(*rows, version, cached);
    publication_cache_         = published;
    return published;
}

const SceneBake& ScenePublisher::ensureRows() const
{
    // A SCENE THAT DRAWS NOTHING HAS AN EMPTY TABLE, and "nothing" is two states with ONE answer:
    // no rooted root (see Scene::setRoot) and a scene whose own visibility is off. The flag is read HERE - where the
    // table is built - so the publication a frame draws and the content query say the same thing about it: a hidden
    // scene's next publication is empty, and because the live objects keep their own share of every description,
    // becoming visible again retransmits nothing (graphics-content-lifecycle.md F27 / F28).
    if (!scene_.visible_ || !scene_.hasRootedRoot() || !scene_.root_->isVisible()) {
        return resetToEmpty();
    }

    // WHICH TABLE IS THIS - THE ROOT'S IDENTITY, NOT ITS COUNTER. A content epoch is a number the
    // described tree owns: it starts at 0 for every node, and two trees built by the same builder reach the same value
    // - so a scene that adopts a new tree would be served the previous tree's rows, through raw node pointers that
    // tree no longer owns. With the identity matched, the epoch is the cheap "did a node announce" clock, and the two
    // generations below cover the edits no node announced.
    const NodeId        root  = scene_.root_->id();
    const std::uint64_t epoch = scene_.root_->contentEpoch();
    // THE SCENE'S OWN OPACITY IS A FOLD INPUT THAT NO NODE EPOCH CARRIES: Scene::setOpacity bumps the tree's epochs
    // (invalidateContent), so an incremental refresh would re-fold rows from the old parent_opacity. A change in the
    // root's opacity therefore takes the rebuild path, which re-seeds bake.parent_opacity from the scene.
    if (content_bake_ == nullptr || baked_root_ != root || content_bake_->parent_opacity != scene_.opacity_) {
        // A DIFFERENT TREE IS A DIFFERENT TABLE: there is nothing to bring up to date in place, so the incremental
        // path is not even asked (its node record describes the old tree).
        rebuildRows();
        bake_epoch_ = epoch;
        ++content_bake_count_;
    }
    else if (bake_epoch_ != epoch) {
        // THE INCREMENTAL PATH FIRST, and the full build only when it cannot account for the edit (see
        // refreshChangedRows: it never guesses).
        if (!refreshChangedRows()) {
            rebuildRows();
        }
        bake_epoch_ = epoch;
        ++content_bake_count_;
    }
    // Byte content announces itself on the buffer, not on the graph, so the boxes that depend on it are re-read here -
    // the ONE step of a collection that still needs this thread (see refreshBoxes). A box that moved is a change the
    // EPOCH cannot see, so it moves the rows' version too: a reader that publishes these rows compares that version,
    // and would otherwise keep a stale box forever (see snapshot).
    if (refreshBoxes(*content_bake_, derived_cache_.get()) > 0U) {
        ++box_generation_;
    }
    // WHAT A PUBLICATION IS TOLD. The generations above are this scene's own (a query wants them current); the version
    // below is the one a publication compares, and it only advances OUTSIDE an edit batch (see beginEdit): a frame
    // that lands in the middle of one publishes nothing, so the publication keeps the state the batch started from,
    // and the whole batch becomes ONE publication in the frame after the outermost endEdit.
    if (edit_depth_ == 0 && refreshValues(*content_bake_) > 0U) {
        // The values a row carries moved (see refreshValues): nothing on the graph announced it, so the version a
        // publication compares moves here, and the publication built from it is a new memo key for both readers.
        ++value_generation_;
    }
    if (edit_depth_ == 0) {
        published_version_ = RowsVersion{ table_generation_, bake_epoch_, box_generation_, value_generation_ };
    }
    return *content_bake_;
}

const SceneBake& ScenePublisher::resetToEmpty() const
{
    if (content_bake_ == nullptr) {
        content_bake_ = std::make_unique<SceneBake>();
    }
    // AN ALREADY EMPTY TABLE STAYS WHERE IT IS. A hidden (or rootless) scene is asked on every collect, and moving the
    // version each time would build a new empty publication per frame - an allocation and a memo key that never
    // repeats. The steady state of "nothing to draw" must be free, exactly like an unchanged visible scene.
    if (content_bake_->rows.empty() && content_bake_->nodes.empty() && baked_root_.isNull()) {
        return *content_bake_;
    }
    content_bake_->rows.clear();
    content_bake_->nodes.clear();
    content_bake_->node_epochs.clear();
    // The previous publication must not answer for an empty table: a scene that stopped drawing hands out an empty
    // picture, not the last one it had.
    publication_cache_.reset();
    // AN EMPTY TABLE IS A TABLE OF ITS OWN: the generation moves and the recorded root is forgotten, so a scene that
    // is cleared (or hidden) and then re-rooted cannot inherit "nothing to draw" - the identity guard in ensureRows
    // rebuilds, and the version moves for every reader (the cleared-scene variant).
    ++table_generation_;
    baked_root_ = NodeId{};
    return *content_bake_;
}

ScenePublisher::GraphScan ScenePublisher::rowsStillMatchTheGraph() const
{
    GraphScan scan;
    // THE TABLE'S ROOT is not re-checked here: `ensureRows` owns that answer (`baked_root_`), so
    // this scan only asks whether the SHAPE below that root still lines up with the graph.
    if (content_bake_ == nullptr || content_bake_->rows.empty() ||
        content_bake_->nodes.size() != content_bake_->rows.size() ||
        content_bake_->node_epochs.size() != content_bake_->rows.size()) {
        return scan;
    }

    scan.matches = true;
    for (std::uint32_t index = 0; index < content_bake_->rows.size(); ++index) {
        const Row&  row  = content_bake_->rows[index];
        const Node* node = content_bake_->nodes[index].get();
        if (node == nullptr || node->id() != row.identity || !node->isVisible()) {
            scan.matches = false;
            break;
        }
        const Node* expected_parent =
            row.links.parent == RowLinks::kNoParent ? nullptr : content_bake_->nodes[row.links.parent].get();
        if (node->parent() != expected_parent) {
            scan.matches = false;
            break;
        }
        if (row.links.child_count != 0U) {
            const auto* group = obj_cast<Group>(node);
            if (group == nullptr || group->children().size() != row.links.child_count) {
                scan.matches = false;
                break;
            }
            // The row table's walk order IS the child order: checking the identities here catches a reorder or
            // a same-count child swap, which no child count can see (and which the hot path must not accept).
            std::uint32_t cursor      = index + 1U;
            bool          children_ok = true;
            for (const auto& child : group->children()) {
                if (!child->isVisible()) {
                    continue; // an invisible child states no row (see bakeSubtree)
                }
                if (cursor >= row.links.end || content_bake_->nodes[cursor] != child) {
                    children_ok = false;
                    break;
                }
                cursor = content_bake_->rows[cursor].links.end;
            }
            if (!children_ok || cursor != row.links.end) {
                scan.matches = false;
                break;
            }
        }
        if (node->contentEpoch() != content_bake_->node_epochs[index]) {
            scan.changed.push_back(index);
        }
    }
    if (!scan.matches) {
        scan.changed.clear(); // a partial list would invite a caller to use it against a shape it does not describe
    }
    return scan;
}

bool ScenePublisher::refreshChangedRows() const
{
    // A node edit bumps its own epoch and every ancestor's, so the rows whose epochs moved are the edited rows plus
    // their ancestors. When the structure did not change and every edited row changed only its placement set
    // (placement / opacity / layers / order / view placement), re-read those rows and re-fold only their topmost
    // subtrees. Anything else - a child insert / remove, a state or geometry change, a material whose values moved -
    // answers false and the caller rebuilds; the fast path must never guess.
    const GraphScan scan = rowsStillMatchTheGraph();
    if (!scan.matches || scan.changed.empty()) {
        return false;
    }

    std::vector<std::uint32_t> placement_changed;
    for (const std::uint32_t index : scan.changed) {
        const RowRefresh answer = refreshRow(*content_bake_, index, derived_cache_.get());
        if (answer == RowRefresh::RebuildTable) {
            return false;
        }
        if (answer == RowRefresh::RefoldSubtree) {
            placement_changed.push_back(index);
        }
    }
    if (placement_changed.empty()) {
        return false; // every changed row answered "nothing to re-fold": no reason to keep the old table for that
    }
    // Only the TOPMOST placement-changed row of a chain folds: an outer fold already re-derives everything beneath
    // it, so folding a scheduled descendant as well would fold the same subtree twice.
    for (const std::uint32_t index : placement_changed) {
        bool has_placement_ancestor = false;
        for (std::uint32_t above = content_bake_->rows[index].links.parent; above != RowLinks::kNoParent;
             above = content_bake_->rows[above].links.parent) {
            if (std::find(placement_changed.begin(), placement_changed.end(), above) != placement_changed.end()) {
                has_placement_ancestor = true;
                break;
            }
        }
        if (!has_placement_ancestor) {
            (void)resolveSubtree(*content_bake_, index);
        }
    }
    for (const std::uint32_t index : scan.changed) {
        content_bake_->node_epochs[index] = content_bake_->nodes[index]->contentEpoch();
    }
    return true;
}

void ScenePublisher::rebuildRows() const
{
    // A FRESH TABLE SAYS SO TWICE: its generation moves, so a publication built from it can never be mistaken for the
    // previous table's (see RowsVersion); and it records WHICH root it describes, so the next collect can tell "the
    // same tree, edited" from "a different tree".
    ++table_generation_;
    baked_root_ = scene_.root_->id();
    // The serial counter is carried across the rebuild: a fresh table must not hand out numbers the last publication
    // already used for other values (see SceneBake::next_serial). The previous publication stays where it is - it
    // belongs to the publisher, not to the table that is being replaced.
    const std::uint64_t next_serial = content_bake_ != nullptr ? content_bake_->next_serial : 1U;
    content_bake_                   = std::make_unique<SceneBake>();
    content_bake_->next_serial      = next_serial;
    // The build leaves a coherent table: rows, the node each was read from, and the epoch it was read at.
    buildRows(scene_.root_, *content_bake_, scene_.opacity_, derived_cache_.get());
}

std::uint64_t ScenePublisher::collectCount() const noexcept
{
    return content_collect_count_;
}

std::uint64_t ScenePublisher::reuseCount() const noexcept
{
    return content_reuse_count_;
}

std::uint64_t ScenePublisher::bakeCount() const noexcept
{
    return content_bake_count_;
}

} // namespace detail

VN_GRAPHICS_NS_END
