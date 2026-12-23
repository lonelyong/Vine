#pragma once

#include <cstdint>
#include <memory>
#include <mutex>

#include <vine/graphics/View.hpp>
#include <vine/graphics/DrawListSource.hpp>
#include <vine/graphics/DrawItem.hpp>

#include "DrawListMemo.hpp"
#include "SceneSnapshot.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief The `DrawListSource` face of an immutable `SceneSnapshot`.
 *
 * @details
 * - WHAT IT IS. The snapshot half of the one question every draw source answers: "what would this view draw".
 *   It reads only the snapshot value, so it answers on the engine thread while the content keeps editing.
 * - WHERE THE VALUE COMES FROM. `Scene::publish()` builds the value and `detail::PublicationStore::sourceFor` /
 *   `bindSnapshot` hand it over; the source never asks the content for anything. That is what makes a frame's draws
 *   portable across threads: after the bind, they name nothing the content owns (`.ai/design/graphics-threading.md`
 *   §2.2).
 * - ITS OWN MEMO, THE SAME RULE. A list is a pure function of (snapshot, view, mask), so two passes that draw the
 *   same view select once; the source owns one `DrawListMemo` instance keyed by the snapshot's `revision` (the scene
 *   owns its own instance for its content-thread queries).
 * - THREADS. `setSnapshot` runs on the content thread (inside `detail::PublicationStore::sourceFor`, when a new
 *   publication gets its source);
 *   `collectDrawItems` and `beginFrame` run on the engine thread. Only the shared pointer is shared, under one
 *   mutex; the snapshot is immutable and the memo is engine-thread-only.
 */
class SnapshotSource final : public vn::graphics::DrawListSource
{
  public:
    SnapshotSource() = default;

    SnapshotSource(const SnapshotSource&)            = delete;
    SnapshotSource& operator=(const SnapshotSource&) = delete;

  public:
    /**
     * @brief Publishes @p snapshot as the value this source answers from.
     *
     * @details
     * - Content thread. A null snapshot means "nothing published yet": every view answers with an empty list.
     * - The source keeps the share, not a copy; a collection already reading the previous snapshot keeps it alive.
     *
     * @param snapshot The immutable publication, or null to clear.
     */
    void setSnapshot(SceneSnapshotPtr snapshot);

    /** @brief Gets the snapshot this source currently answers from (null before the first publication). */
    SceneSnapshotPtr snapshot() const;

    /**
     * @brief Opens @p frame on the memo (see DrawListMemo::beginFrame).
     *
     * @param frame The frame about to ask for views; 0 means none is open.
     */
    void beginFrame(std::uint64_t frame);

    /** @brief Gets how many lists this source has handed out of its memo. */
    std::uint64_t memoHits() const noexcept;

    /** @brief Gets how many lists this source has collected. */
    std::uint64_t memoStores() const noexcept;

  public:
    /**
     * @brief Collects the commands @p view draws from the current snapshot (see DrawListSource).
     *
     * @param view The view to collect for: camera value, device-pixel area and layer mask.
     * @return The commands, in draw order; empty when no snapshot was published.
     */
    std::shared_ptr<const std::vector<vn::graphics::DrawItem>> collectDrawItems(
        const vn::graphics::View& view) const override;

  private:
    mutable std::mutex snapshot_mutex_;
    SceneSnapshotPtr   snapshot_{};
    mutable DrawListMemo memo_;
    std::uint64_t        frame_{ 0 };
};

} // namespace detail

VN_GRAPHICS_NS_END
