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
    // A table rebuild replaces the content table that kept the watched descriptions alive; drop the watch table before
    // the old bake is destroyed, even when the root did not change. The rebuild reads the live tree, so pending
    // node/value facts are stale by construction as well.
    clearWatches();
    clearNodeSignals();
    if (root_.get() == root.get()) {
        observed_value_epoch_ = contentValueEpoch();
        return;
    }
    subscription_ = NodeSubscription();
    root_         = root;
    if (root_ != nullptr) {
        subscription_ = NodeSubscription::attach(*root_, *this);
    }
    observed_value_epoch_ = contentValueEpoch();
}

void SceneChangeFeed::reset() noexcept
{
    subscription_ = NodeSubscription();
    root_.reset();
    clearNodeSignals();
    observed_value_epoch_ = contentValueEpoch();
    clearWatches();
}

void SceneChangeFeed::clearNodeSignals() noexcept
{
    changed_nodes_.clear();
    node_inbox_overflow_    = false;
    hidden_subtree_changed_ = false;
    subtree_invalidated_    = false;
}

void SceneChangeFeed::nodeChanged(const NodeId node, const bool visible_subtree) noexcept
{
    if (!visible_subtree) {
        hidden_subtree_changed_ = true;
        return;
    }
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

void SceneChangeFeed::subtreeInvalidated() noexcept
{
    subtree_invalidated_ = true;
}

void SceneChangeFeed::takeNodeChanges(std::vector<NodeId>& out, NodeChangeFlags& flags)
{
    flags.overflowed          = node_inbox_overflow_;
    flags.hidden_subtree      = hidden_subtree_changed_;
    flags.subtree_invalidated = subtree_invalidated_;
    node_inbox_overflow_      = false;
    hidden_subtree_changed_   = false;
    subtree_invalidated_      = false;
    out.clear();
    out.swap(changed_nodes_);
    if (out.size() > 1U) {
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
}

void SceneChangeFeed::syncAfterRebuild() noexcept
{
    clearNodeSignals();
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

void SceneChangeFeed::clearWatches() noexcept
{
    watch_index_.clear();
    watches_.clear();
    links_.clear();
    row_heads_.clear();
    row_marks_.clear();
    row_mark_epoch_    = 1U;
    watch_mark_epoch_  = 1U;
    free_watch_head_   = kNoLink;
    free_link_head_    = kNoLink;
}

void SceneChangeFeed::beginWatchingRows(const std::size_t row_count)
{
    clearWatches();
    row_heads_.assign(row_count, kNoLink);
    row_marks_.assign(row_count, 0U);
}

void SceneChangeFeed::watchRow(const std::uint32_t row, const GeometryDescription& description)
{
    if (row >= row_heads_.size()) {
        return;
    }
    // Re-stating a row's description replaces its dependencies: the caller refreshes a geometry by dropping the old
    // watch before replacing its content slot, and this keeps a repeated call idempotent.
    unwatchRow(row);
    ++watch_mark_epoch_;
    if (watch_mark_epoch_ == 0U) {
        for (BufferWatch& watch : watches_) {
            watch.mark = 0U;
        }
        watch_mark_epoch_ = 1U;
    }
    const auto link_buffer = [this, row](const vn::Buffer<float>* const buffer) {
        if (buffer == nullptr) {
            return;
        }
        std::uint32_t* const existing = watch_index_.find(buffer);
        std::uint32_t        watch    = existing != nullptr ? *existing : kNoLink;
        if (watch == kNoLink) {
            if (free_watch_head_ != kNoLink) {
                watch            = free_watch_head_;
                free_watch_head_ = watches_[watch].free_next;
                watches_[watch]  = BufferWatch{};
            }
            else {
                watch = static_cast<std::uint32_t>(watches_.size());
                watches_.emplace_back();
            }
            watches_[watch].buffer    = buffer;
            watches_[watch].revision  = buffer->revision();
            watches_[watch].head      = kNoLink;
            watches_[watch].rows      = 0U;
            watches_[watch].free_next = kNoLink;
            (void)watch_index_.insertOrAssign(static_cast<const void*>(buffer), watch);
        }
        BufferWatch& entry_watch = watches_[watch];
        if (entry_watch.mark == watch_mark_epoch_) {
            return; // this description already named that buffer (shared instance stream / channel alias)
        }
        entry_watch.mark = watch_mark_epoch_;
        std::uint32_t link = kNoLink;
        if (free_link_head_ != kNoLink) {
            link            = free_link_head_;
            free_link_head_ = links_[link].next_in_row;
            links_[link]    = RowBufferLink{};
        }
        else {
            link = static_cast<std::uint32_t>(links_.size());
            links_.emplace_back();
        }
        RowBufferLink& entry = links_[link];
        entry.row            = row;
        entry.watch          = watch;
        entry.prev_in_buffer = kNoLink;
        entry.next_in_buffer = entry_watch.head;
        entry.next_in_row    = row_heads_[row];
        if (entry_watch.head != kNoLink) {
            links_[entry_watch.head].prev_in_buffer = link;
        }
        entry_watch.head = link;
        ++entry_watch.rows;
        row_heads_[row] = link;
    };
    for (const vn::graphics::GeometryChannel& channel : description.channels()) {
        if (channel.location == vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position)) {
            link_buffer(channel.channel.values.get());
        }
    }
    for (const vn::graphics::Primitive& primitive : description.primitives()) {
        link_buffer(primitive.instance_transforms.values.get());
    }
}

void SceneChangeFeed::unwatchRow(const std::uint32_t row) noexcept
{
    if (row >= row_heads_.size()) {
        return;
    }
    std::uint32_t link = row_heads_[row];
    row_heads_[row]    = kNoLink;
    while (link != kNoLink) {
        RowBufferLink&      entry    = links_[link];
        const std::uint32_t next_row = entry.next_in_row;
        const std::uint32_t watch    = entry.watch;
        if (watch < watches_.size()) {
            BufferWatch& buffer = watches_[watch];
            if (entry.prev_in_buffer != kNoLink) {
                links_[entry.prev_in_buffer].next_in_buffer = entry.next_in_buffer;
            }
            else {
                buffer.head = entry.next_in_buffer;
            }
            if (entry.next_in_buffer != kNoLink) {
                links_[entry.next_in_buffer].prev_in_buffer = entry.prev_in_buffer;
            }
            if (buffer.rows > 0U) {
                --buffer.rows;
            }
            if (buffer.rows == 0U) {
                (void)watch_index_.erase(static_cast<const void*>(buffer.buffer));
                buffer.buffer   = nullptr;
                buffer.head     = kNoLink;
                buffer.free_next = free_watch_head_;
                free_watch_head_ = watch;
            }
        }
        entry.next_in_row = free_link_head_;
        free_link_head_   = link;
        link              = next_row;
    }
}

bool SceneChangeFeed::takeMovedRows(std::vector<std::uint32_t>& out)
{
    out.clear();
    moved_watches_.clear();
    for (std::uint32_t index = 0U; index < watches_.size(); ++index) {
        const BufferWatch& watch = watches_[index];
        if (watch.rows == 0U || watch.buffer == nullptr) {
            continue;
        }
        if (watch.buffer->revision() != watch.revision) {
            moved_watches_.push_back(index);
        }
    }
    if (moved_watches_.empty()) {
        return false;
    }

    ++row_mark_epoch_;
    if (row_mark_epoch_ == 0U) {
        std::fill(row_marks_.begin(), row_marks_.end(), 0U);
        row_mark_epoch_ = 1U;
    }
    for (const std::uint32_t watch_index : moved_watches_) {
        const BufferWatch& watch = watches_[watch_index];
        for (std::uint32_t link = watch.head; link != kNoLink; link = links_[link].next_in_buffer) {
            const std::uint32_t row = links_[link].row;
            if (row >= row_marks_.size() || row_marks_[row] == row_mark_epoch_) {
                continue;
            }
            row_marks_[row] = row_mark_epoch_;
            out.push_back(row);
        }
    }
    for (const std::uint32_t watch_index : moved_watches_) {
        BufferWatch& watch = watches_[watch_index];
        watch.revision     = watch.buffer->revision();
    }
    return !out.empty();
}

} // namespace detail

VN_GRAPHICS_NS_END
