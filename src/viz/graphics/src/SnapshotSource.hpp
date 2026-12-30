#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <vine/graphics/View.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/DrawBatch.hpp>
#include <vine/graphics/DrawListSource.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/Viewport.hpp>

#include "DrawBatchSelection.hpp"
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
 * - ONE SOURCE, ONE PUBLICATION. A source is constructed WITH its snapshot and is immutable from then on - the
 *   value it answers never changes under a frame, so a new publication gets a new source. The content thread builds
 *   the value (`Scene::publish()`), and the store hands this face to the frame that draws it.
 * - WHERE THE VALUE COMES FROM. `detail::PublicationStore::sourceFor` / `bindSnapshot` hand it over; the source
 *   never asks the content for anything. That is what makes a frame's draws portable across threads: after the bind,
 *   they name nothing the content owns (`.ai/design/graphics-threading.md` §2.2).
 * - ITS OWN MEMO, THE SAME RULE. A list is a pure function of (snapshot, view, mask), so two passes that draw the
 *   same view select once; the source owns one `DrawListMemo` instance keyed by the snapshot's `revision` (the scene
 *   owns its own instance for its content-thread queries).
 * - THREADS. The value is immutable and fixed at construction, so `collectDrawItems` takes NO lock on the read path.
 *   Its memo is single-threaded per source: one thread answers its views at a time - the engine thread in
 *   EngineThread mode, the caller inline, and the caller of `prepare()` after it waited for the previous answer.
 *   `beginFrame` opens the token on that same thread, and the snapshot pointer is fixed before publication.
 */
class SnapshotSource final : public vn::graphics::DrawListSource
{
  public:
    /**
     * @brief Makes the immutable face of @p snapshot.
     *
     * @pre @p snapshot is the immutable publication this source answers for (never empty; the empty picture is a
     *      snapshot with zero rows, not a null value).
     *
     * @param snapshot    The immutable publication.
     * @param batch_cache Optional per-scene selection-payload cache shared across value-only publications.
     */
    explicit SnapshotSource(SceneSnapshotPtr snapshot, std::shared_ptr<BatchSelectionCache> batch_cache = {}) noexcept
      : snapshot_(std::move(snapshot))
      , batch_cache_(std::move(batch_cache))
    {}

    SnapshotSource(const SnapshotSource&)            = delete;
    SnapshotSource& operator=(const SnapshotSource&) = delete;

  public:
    /** @brief Gets the snapshot this source answers from. */
    const SceneSnapshotPtr& snapshot() const noexcept;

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

    /** @brief Gets how many batch selections this source has answered from its memo. */
    std::uint64_t batchMemoHits() const noexcept;

    /** @brief Gets how many batch selections this source has built. */
    std::uint64_t batchMemoStores() const noexcept;

  public:
    /**
     * @brief Collects the commands @p view draws from the current snapshot (see DrawListSource).
     *
     * @param view The view to collect for: camera value, device-pixel area and layer mask.
     * @return The commands, in draw order; empty when no snapshot was published.
     */
    std::shared_ptr<const std::vector<vn::graphics::DrawItem>> collectDrawItems(
        const vn::graphics::View& view) const override;

    /**
     * @brief Collects the batch selection @p view draws from the current snapshot.
     *
     * @details
     * - Memoised by `(camera value, viewport when sensitive, layer mask, selection_revision)`: a value-only publication
     *   keeps the selection revision, while a view or structure change misses and re-selects. A null answer (an
     *   instanced view in this version) is remembered too so repeated passes fall back to the legacy path without
     *   re-walking.
     *
     * @param view The view to collect for.
     * @return The batch list, or null when the view needs legacy commands.
     */
    std::shared_ptr<const vn::graphics::DrawBatchList> collectDrawBatches(
        const vn::graphics::View& view) const override;

  private:
    struct BatchMemoEntry {
        vn::graphics::CameraSnapshot            camera{};
        vn::graphics::Viewport                  viewport{};
        std::uint64_t                           revision{ 0 };
        std::uint32_t                           layer_mask{ 0 };
        bool                                    viewport_sensitive{ false };
        std::shared_ptr<const vn::graphics::DrawBatchList> batches{};
        std::uint64_t                           last_used_frame{ 0 };
    };

  private:
    SceneSnapshotPtr snapshot_{};
    std::shared_ptr<detail::BatchSelectionCache> batch_cache_{};
    mutable DrawListMemo memo_;
    mutable std::vector<BatchMemoEntry> batch_memo_;
    mutable std::atomic<std::uint64_t> batch_hits_{ 0 };
    mutable std::atomic<std::uint64_t> batch_stores_{ 0 };
    std::uint64_t        frame_{ 0 };
};

} // namespace detail

VN_GRAPHICS_NS_END
