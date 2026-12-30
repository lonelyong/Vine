#include "SnapshotSource.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "DrawBatchSelection.hpp"
#include "ViewMatch.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

const SceneSnapshotPtr& SnapshotSource::snapshot() const noexcept
{
    return snapshot_;
}

void SnapshotSource::beginFrame(std::uint64_t frame)
{
    // ONE FRAME OF GRACE, exactly like Scene's own memo: evict what the previous frame did NOT ask for, then
    // move to the new token. Evicting with the NEW frame would drop every list that was used last frame.
    memo_.beginFrame(frame_);
    if (frame_ != 0U) {
        batch_memo_.erase(std::remove_if(batch_memo_.begin(), batch_memo_.end(),
                                         [frame_ = frame_](const BatchMemoEntry& entry) { return entry.last_used_frame < frame_; }),
                          batch_memo_.end());
    }
    frame_ = frame;
}

std::uint64_t SnapshotSource::memoHits() const noexcept
{
    return memo_.hits();
}

std::uint64_t SnapshotSource::memoStores() const noexcept
{
    return memo_.stores();
}

std::uint64_t SnapshotSource::batchMemoHits() const noexcept
{
    return batch_hits_.load(std::memory_order_relaxed);
}

std::uint64_t SnapshotSource::batchMemoStores() const noexcept
{
    return batch_stores_.load(std::memory_order_relaxed);
}

std::shared_ptr<const std::vector<vn::graphics::DrawItem>> SnapshotSource::collectDrawItems(
    const vn::graphics::View& view) const
{
    // NO LOCK ON THE READ PATH: a source is the immutable face of ONE publication (see the class note) - the
    // snapshot pointer is fixed at construction and handed over once, and the memo below is the engine thread's.
    const SceneSnapshot& snapshot = *snapshot_;

    if (DrawListMemo::Entry* entry = memo_.find(view.camera, view.viewport, view.layer_mask, snapshot.revision)) {
        entry->last_used_frame = frame_;
        return entry->commands;
    }

    Selection selection = selectSnapshot(snapshot, view);
    auto      shared    = std::make_shared<const std::vector<vn::graphics::DrawItem>>(std::move(selection.commands));
    (void)memo_.store(view.camera, view.viewport, view.layer_mask, selection.viewport_used, snapshot.revision, shared, frame_);
    return shared;
}

std::shared_ptr<const vn::graphics::DrawBatchList> SnapshotSource::collectDrawBatches(const vn::graphics::View& view) const
{
    if (snapshot_ == nullptr) {
        return {};
    }
    const SceneSnapshot& snapshot = *snapshot_;
    for (BatchMemoEntry& entry : batch_memo_) {
        if (entry.revision == snapshot.selection_revision &&
            matchesViewSelection(entry.camera, entry.viewport, entry.layer_mask, entry.viewport_sensitive, view))
        {
            batch_hits_.fetch_add(1U, std::memory_order_relaxed);
            entry.last_used_frame = frame_;
            if (batch_cache_ != nullptr) {
                // The shared selection payload stays in use while this source answers from its bound-list memo.
                batch_cache_->touch(view, snapshot.selection_revision, frame_);
            }
            return entry.batches;
        }
    }

    std::shared_ptr<const vn::graphics::DrawBatchList> batches;
    bool                                                viewport_sensitive = false;
    if (batch_cache_ != nullptr) {
        std::shared_ptr<const DrawBatchPayload> payload;
        if (!batch_cache_->find(view, snapshot.selection_revision, frame_, payload)) {
            batch_stores_.fetch_add(1U, std::memory_order_relaxed);
            payload = buildDrawBatchPayload(snapshot, view);
            batch_cache_->store(view, snapshot.selection_revision, payload, frame_);
        }
        else {
            batch_hits_.fetch_add(1U, std::memory_order_relaxed);
        }
        viewport_sensitive = payload != nullptr && payload->viewport_used;
        batches            = DrawBatchBake::bindPayload(payload, snapshot);
    }
    else {
        batch_stores_.fetch_add(1U, std::memory_order_relaxed);
        batches            = DrawBatchBake::build(snapshot, view);
        viewport_sensitive = batches != nullptr && batches->viewportUsed();
    }
    BatchMemoEntry entry;
    entry.camera             = view.camera;
    entry.viewport           = view.viewport;
    entry.revision           = snapshot.selection_revision;
    entry.layer_mask         = view.layer_mask;
    entry.viewport_sensitive = viewport_sensitive;
    entry.batches            = batches;
    entry.last_used_frame    = frame_;
    batch_memo_.push_back(std::move(entry));
    return batches;
}

} // namespace detail

VN_GRAPHICS_NS_END
