#include "DrawListMemo.hpp"

#include <algorithm>

#include "ViewMatch.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

DrawListMemo::Entry* DrawListMemo::find(const CameraSnapshot& camera, const Viewport& viewport, std::uint32_t layer_mask, std::uint64_t revision)
{
    // EXACT equality is the right test: the memo caches a pure function of the view, so a camera that happens to
    // produce the same matrices must reuse the entry (its result is identical by construction). The CAMERA VALUE is
    // compared whole - the eye alone and the projection-times-view product once omitted the view basis and the up, and
    // two views whose products agreed answered each other's billboard (see the class note).
    for (Entry& entry : entries_) {
        // The whole viewport is the key when the list depends on it: a placement receives the full View and may read
        // its origin as well as its extent, so width/height alone would share a list between two same-sized rectangles
        // at different positions (see ViewMatch.hpp).
        if (entry.revision == revision && entry.layer_mask == layer_mask &&
            (!entry.viewport_sensitive || sameViewViewport(entry.viewport, viewport)) &&
            sameViewCamera(entry.camera, camera))
        {
            ++hits_;
            return &entry;
        }
    }
    return nullptr;
}

DrawListMemo::Entry& DrawListMemo::store(const CameraSnapshot&                        camera,
                                         const Viewport&                              viewport,
                                         std::uint32_t                                layer_mask,
                                         bool                                         viewport_sensitive,
                                         std::uint64_t                                revision,
                                         std::shared_ptr<const std::vector<DrawItem>> commands,
                                         std::uint64_t                                frame)
{
    ++stores_;
    entries_.push_back(Entry{ camera, viewport, revision, layer_mask, viewport_sensitive, std::move(commands), frame });
    return entries_.back();
}

void DrawListMemo::beginFrame(std::uint64_t frame)
{
    if (frame == 0U) {
        return; // no frame open: nothing may evict what a caller is still holding
    }
    // ONE FRAME OF GRACE, then the entry goes: a list is kept while some view keeps asking for it, so a view that stops
    // being drawn (a closed pane, a camera that went away) releases its storage instead of owning it forever.
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [frame](const Entry& entry) { return entry.last_used_frame < frame; }),
                   entries_.end());
}

void DrawListMemo::clear()
{
    entries_.clear();
}

std::size_t DrawListMemo::size() const noexcept
{
    return entries_.size();
}

std::uint64_t DrawListMemo::hits() const noexcept
{
    // Relaxed: the counter is evidence a host reads through RenderEngine::contentCollectCount, which may be called
    // from the content's thread while the engine half answers (see the class note). It orders nothing.
    return hits_.load(std::memory_order_relaxed);
}

std::uint64_t DrawListMemo::stores() const noexcept
{
    return stores_.load(std::memory_order_relaxed);
}

} // namespace detail

VN_GRAPHICS_NS_END
