#include "SceneChangeFeed.hpp"

#include <algorithm>
#include <utility>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

SceneChangeFeed::~SceneChangeFeed()
{
    reset();
}

void SceneChangeFeed::observe(const sptr<Node>& root)
{
    if (root_.get() == root.get()) {
        return;
    }
    subscription_ = NodeSubscription();
    root_         = root;
    if (root_ != nullptr) {
        subscription_ = NodeSubscription::attach(*root_, *this);
    }
    changed_nodes_.clear();
    node_inbox_overflow_  = false;
    observed_value_epoch_ = contentValueEpoch();
}

void SceneChangeFeed::reset() noexcept
{
    subscription_ = NodeSubscription();
    root_.reset();
    changed_nodes_.clear();
    node_inbox_overflow_  = false;
    observed_value_epoch_ = contentValueEpoch();
    buffer_watches_.clear();
}

void SceneChangeFeed::nodeChanged(const NodeId node) noexcept
{
    if (node_inbox_overflow_) {
        return;
    }
    try {
        changed_nodes_.push_back(node);
    }
    catch (...) {
        // The callback runs inside a `noexcept` mutator; losing ids must not terminate, and the overflow flag makes
        // the publisher rebuild the whole table instead of missing the edit.
        changed_nodes_.clear();
        node_inbox_overflow_ = true;
    }
}

std::vector<NodeId> SceneChangeFeed::takeNodeChanges(bool* const overflowed)
{
    if (overflowed != nullptr) {
        *overflowed = node_inbox_overflow_;
    }
    node_inbox_overflow_ = false;
    std::vector<NodeId> out;
    out.swap(changed_nodes_);
    if (out.size() > 1U) {
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
    return out;
}

void SceneChangeFeed::syncAfterRebuild() noexcept
{
    changed_nodes_.clear();
    node_inbox_overflow_  = false;
    observed_value_epoch_ = contentValueEpoch();
}

bool SceneChangeFeed::takeValueChange() noexcept
{
    const std::uint64_t epoch = contentValueEpoch();
    if (epoch == observed_value_epoch_) {
        return false;
    }
    observed_value_epoch_ = epoch;
    return true;
}

void SceneChangeFeed::watchGeometry(const Geometry& geometry)
{
    const auto watch = [this](const sptr<const vn::Buffer<float>>& buffer) {
        if (buffer == nullptr) {
            return;
        }
        const void* const key    = buffer.get();
        const auto        found  = buffer_watches_.find(key);
        if (found != buffer_watches_.end()) {
            // A recycled address can name a NEW buffer while the old watch is still pending its sweep: refresh the
            // expired weak handle/revision so the new buffer is watched; a live handle is the same buffer and keeps
            // its old revision shadow so an unobserved edit still reports as moved.
            if (found->second.buffer.lock() == nullptr) {
                found->second.buffer   = wptr<const vn::Buffer<float>>(buffer);
                found->second.revision = buffer->revision();
            }
            return;
        }
        (void)buffer_watches_.emplace(key, BufferWatch{ wptr<const vn::Buffer<float>>(buffer), buffer->revision() });
    };
    if (const AttributeChannel* positions = geometry.buffer(attributeLocation(VertexAttribute::Position)); positions != nullptr) {
        watch(positions->values);
    }
    const std::size_t primitives = geometry.primitiveCount();
    for (std::size_t index = 0; index < primitives; ++index) {
        const Primitive* primitive = geometry.primitive(index);
        if (primitive != nullptr) {
            watch(primitive->instance_transforms.values);
        }
    }
}

void SceneChangeFeed::clearWatches() noexcept
{
    buffer_watches_.clear();
}

bool SceneChangeFeed::buffersMoved() noexcept
{
    bool moved = false;
    for (auto it = buffer_watches_.begin(); it != buffer_watches_.end();) {
        const sptr<const vn::Buffer<float>> live = it->second.buffer.lock();
        if (live == nullptr) {
            it = buffer_watches_.erase(it);
            continue;
        }
        const std::uint64_t revision = live->revision();
        if (revision != it->second.revision) {
            it->second.revision = revision;
            moved               = true;
        }
        ++it;
    }
    return moved;
}

} // namespace detail

VN_GRAPHICS_NS_END
