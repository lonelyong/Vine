#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <vine/SmallVector.hpp>

#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/DrawBatch.hpp>
#include <vine/graphics/View.hpp>
#include <vine/graphics/Viewport.hpp>

#include "SceneSnapshot.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief The immutable selection storage of a batch list: records, ordered batches and the viewport-dependence fact.
 *
 * @details
 * - It is separate from the content table so a value-only publication reuses the same selection payload (the
 *   per-scene `BatchSelectionCache`) while binding the new content table (`DrawBatchBake::bindPayload`). Spans in
 *   @ref batches point into @ref records, so the payload is built once and never moved after publication.
 */
struct DrawBatchPayload {
    /// Small scenes keep records and batches inline (no per-selection heap allocation); large selections spill to
    /// the heap once. The payload is always owned through a shared_ptr and is never moved after it is published.
    vn::SmallVector<DrawBatchRecord, 8U> records{};
    vn::SmallVector<DrawBatch, 4U>       batches{};
    bool                                 viewport_used{ false };
    bool                                 requires_depth_test_and_write{ false };
    std::uint64_t                        selection_revision{ 0 };
};

/**
 * @brief Selects a view's draw batches from an immutable snapshot.
 *
 * @details
 * - Uses the same row walk as `selectSnapshot` (`forEachSelectedDraw`), builds compact records instead of `DrawItem`s,
 *   sorts them by the existing `SortKey`, and groups recipes under the order contract:
 *   - `(draw_order, layer, transparent)` segments never merge;
 *   - order-independent opaque runs are grouped by recipe while preserving within-recipe tie order;
 *   - transparent and order-sensitive opaque records keep exact `SortKey` order, grouping only consecutive equal recipes.
 * - A view containing an instanced draw returns null: instanced draws stay on the legacy recording path.
 *
 * @param snapshot The immutable publication to select from.
 * @param view     The view value to select for.
 * @return The payload, or null when the view needs the legacy instanced path.
 */
[[nodiscard]] std::shared_ptr<const DrawBatchPayload> buildDrawBatchPayload(const SceneSnapshot& snapshot, const View& view);

/**
 * @brief A shared per-scene cache of selection payloads keyed by view and selection revision.
 *
 * @details
 * - It exists so a value-only publication (new snapshot, same selection revision) can reuse the records/batches of the
 *   previous publication while binding the new content table; payloads carry no content values. It is owned by the
 *   publication store for one scene and used on the engine thread like the per-source memos.
 * - Null payloads are cached too: an instanced view that fell back to legacy selection does not re-walk on every pass.
 */
class BatchSelectionCache {
  public:
    struct Entry {
        vn::graphics::CameraSnapshot               camera{};
        vn::graphics::Viewport                     viewport{};
        std::uint32_t                              layer_mask{ 0 };
        std::uint64_t                              selection_revision{ 0 };
        bool                                       viewport_sensitive{ false };
        std::shared_ptr<const DrawBatchPayload>    payload{};
        std::uint64_t                              last_used_frame{ 0 };
    };

    /**
     * @brief Finds a payload for @p view and @p selection_revision.
     *
     * @param view              View to look up.
     * @param selection_revision Snapshot selection revision.
     * @param frame             Frame token using the entry.
     * @param payload           Receives the cached payload (may be null for an instanced fallback).
     * @return true when an entry matched.
     */
    bool find(const vn::graphics::View& view, std::uint64_t selection_revision, std::uint64_t frame,
              std::shared_ptr<const DrawBatchPayload>& payload) noexcept;

    /**
     * @brief Refreshes the retirement stamp of a matching entry without copying its payload.
     *
     * @details
     * - A per-publication `SnapshotSource` that answers from its own bound-list memo still proves the shared selection
     *   entry is in use for that view; touching it here keeps the shared cache from evicting the payload during idle
     *   frames, which would force a value-only publication to re-select.
     *
     * @param view              View that was answered.
     * @param selection_revision Selection revision the source answers for.
     * @param frame             Frame token using the entry.
     */
    void touch(const vn::graphics::View& view, std::uint64_t selection_revision, std::uint64_t frame) noexcept;

    /** @brief Stores one selection payload for @p view and @p selection_revision. */
    void store(const vn::graphics::View& view, std::uint64_t selection_revision,
               std::shared_ptr<const DrawBatchPayload> payload, std::uint64_t frame);

    /** @brief Drops entries unused for one frame, keeping the storage capacity. */
    void beginFrame(std::uint64_t frame);

  private:
    std::vector<Entry> entries_{};
};

/**
 * @brief The one internal factory that constructs a `DrawBatchList` around a payload and a content table.
 */
class DrawBatchBake {
  public:
    /**
     * @brief Builds a list for @p snapshot and @p view.
     *
     * @param snapshot The publication to select from.
     * @param view     The view to select for.
     * @return The list, or null when the view must use the legacy path (instanced content).
     */
    [[nodiscard]] static std::shared_ptr<const DrawBatchList> build(const SceneSnapshot& snapshot, const View& view);

    /**
     * @brief Binds a cached selection payload to @p snapshot's content table.
     *
     * @param payload  The immutable selection payload to share.
     * @param snapshot The publication whose content table and revisions the result binds.
     * @return The list, or null when @p payload is null (legacy fallback).
     */
    [[nodiscard]] static std::shared_ptr<const DrawBatchList> bindPayload(const std::shared_ptr<const DrawBatchPayload>& payload,
                                                                          const SceneSnapshot& snapshot);

};

} // namespace detail

VN_GRAPHICS_NS_END
