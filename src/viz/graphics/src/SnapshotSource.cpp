#include "SnapshotSource.hpp"

#include <utility>
#include <vector>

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

} // namespace detail

VN_GRAPHICS_NS_END
