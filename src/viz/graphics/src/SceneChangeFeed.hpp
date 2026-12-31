#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Ptr.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Node.hpp>

#include "ContentChange.hpp"
#include "FlatIndex.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief The one external-change receiver a Scene publisher owns: node edits, value edits and watched buffer byte edits.
 *
 * @details
 * - WHY IT IS ITS OWN SMALL UNIT (`G1` / `G5` / `G14`). A scene publication has to learn that something changed
 *   without walking 500k rows. Three independent sources state that fact - a node edit (root subscription), a
 *   material/program value edit (the graphics value clock) and a watched buffer edit (the buffer's revision).
 *   `SceneChangeFeed` owns all three and answers only "what changed"; `ScenePublisher` owns the rows and
 *   decides what to re-derive. Keeping the sources out of the publisher's row logic is what keeps both readable.
 * - OWNERSHIP: the feed owns the root share (so the subscription's root outlives it), the single RAII
 *   `NodeSubscription`, the changed-node inbox, the last value clock, the watched-buffer table and its row
 *   dependency links. A second Scene sharing the root owns its own feed and its own subscription; there is no
 *   process-wide observer registry.
 * - CALLBACK: `nodeChanged()` only appends an id to the inbox; all graph reads happen later in `ScenePublisher`.
 *   The callback is `noexcept` because node mutators are: a failed inbox allocation raises an overflow flag instead
 *   of terminating the process, and the publisher answers overflow with one full table rebuild. Edits that stay
 *   inside a hidden subtree (no published row can name them) only raise a no-allocation flag, and a whole-subtree
 *   invalidation raises its own flag, so neither floods the inbox or forces a row scan.
 * - BUFFER WATCH: only position and instance-transform buffers can change a leaf's bounds without a node
 *   announcement. The feed watches one entry per unique buffer address with the rows that read it, in a compact flat
 *   table (no per-buffer heap node), and reports the dependent rows rather than every row of the table. A geometry
 *   refresh calls `unwatchRow()` before replacing its content-table slot and `watchRow()` with the new immutable
 *   description; a rebuilt table starts with `beginWatchingRows()` and re-registers each geometry row. The steady
 *   check walks the unique watch table once per publication (O(unique watched buffers), allocation-free) and never
 *   visits a row; the row walk happens only for buffers whose revision moved.
 */
class SceneChangeFeed final : private NodeChangeObserver
{
  public:
    /** @brief Out-of-band facts recorded since the last node-change intake. */
    struct NodeChangeFlags {
        bool overflowed{ false };          ///< The inbox lost ids; rebuild from the live graph.
        bool hidden_subtree{ false };      ///< An edit landed wholly inside a hidden subtree (no published row names it).
        bool subtree_invalidated{ false }; ///< A whole-subtree invalidation requested one rebuild.
    };

    SceneChangeFeed() = default;
    ~SceneChangeFeed() override;

    SceneChangeFeed(const SceneChangeFeed&)            = delete;
    SceneChangeFeed& operator=(const SceneChangeFeed&) = delete;

  public:
    /**
     * @brief Starts receiving edits of @p root (detaching the previous root first).
     *
     * @param root The scene root to observe, or null to detach.
     */
    void observe(const sptr<Node>& root);

    /** @brief Stops receiving edits and clears every change/watched-buffer fact. */
    void reset() noexcept;

    /**
     * @brief Moves the node ids reported since the last call into @p out, deduplicated, and clears the inbox and flags.
     *
     * @details
     * - The caller owns the scratch vector: swapping both capacities means repeated frames reuse their storage instead
     *   of allocating a fresh vector for every edit.
     * - The flags are re-armed by this call, exactly like the inbox: one intake answers everything recorded since the
     *   previous publication.
     *
     * @param out   Receives the distinct changed node ids; order is not significant. Previous contents are dropped.
     * @param flags Receives the out-of-band facts recorded since the last intake.
     */
    void takeNodeChanges(std::vector<NodeId>& out, NodeChangeFlags& flags);

    /**
     * @brief Re-arms the node inbox and value clock after a full table rebuild.
     *
     * @details
     * - A rebuild reads the live tree and every value, so pending node/value facts are already incorporated: retaining
     *   them would re-process stale ids (or trigger a second rebuild for an id whose row disappeared) on the next
     *   collect. Watches are rebuilt separately by the publisher after a rebuild.
     */
    void syncAfterRebuild() noexcept;

    /** @brief Answers whether the graphics material/program value clock moved since the last call and re-arms it. */
    bool takeValueChange() noexcept;

    /**
     * @brief Opens a fresh buffer-watch generation for @p row_count rows.
     *
     * @details
     * - Clears the previous watch table and dependency links, sizes the per-row heads, and keeps the vector capacity
     *   for the rebuilt table. `watchRow()` then registers the geometry rows of the rebuilt table.
     *
     * @param row_count Rows in the table being watched.
     */
    void beginWatchingRows(std::size_t row_count);

    /**
     * @brief Registers the position and instance-transform buffers @p description reads as dependencies of @p row.
     *
     * @param row         Row index in the current table.
     * @param description Immutable geometry description whose content-table slot keeps the buffers alive.
     */
    void watchRow(std::uint32_t row, const GeometryDescription& description);

    /**
     * @brief Removes every buffer dependency of @p row (idempotent).
     *
     * @param row Row index; out-of-range rows are ignored.
     */
    void unwatchRow(std::uint32_t row) noexcept;

    /** @brief Drops every watched buffer and row dependency (a table rebuild starts its watch set fresh). */
    void clearWatches() noexcept;

    /**
     * @brief Collects the rows whose watched buffer revision moved since the last call.
     *
     * @details
     * - Inspects the flat watched-buffer table and returns only rows depending on a buffer whose revision moved
     *   (deduplicated). Shadow revisions advance only after @p out is filled; an allocation failure leaves the change
     *   pending for the next call. The feed reuses its own moved-watch scratch and @p out is caller-owned reusable
     *   scratch, so a steady frame performs no allocation here.
     *
     * @param out Receives the distinct affected row indices.
     * @return true when at least one row was reported.
     */
    bool takeMovedRows(std::vector<std::uint32_t>& out);

  private:
    void nodeChanged(NodeId node, bool visible_subtree) noexcept override;
    void subtreeInvalidated() noexcept override;
    /** @brief Drops the inbox and every out-of-band signal (the next publication starts from a clean intake). */
    void clearNodeSignals() noexcept;

    struct BufferWatch {
        const vn::Buffer<float>* buffer{ nullptr };
        std::uint64_t            revision{ 0 };
        std::uint32_t            head{ 0 };
        std::uint32_t            rows{ 0 };
        std::uint32_t            free_next{ 0 };
        /// `watch_mark_epoch_` of the last `watchRow()` that visited this watch (deduplicates repeated buffers).
        std::uint32_t            mark{ 0 };
    };

    struct RowBufferLink {
        std::uint32_t row{ 0 };
        std::uint32_t watch{ 0 };
        std::uint32_t next_in_buffer{ 0 };
        std::uint32_t prev_in_buffer{ 0 };
        std::uint32_t next_in_row{ 0 };
    };

    static constexpr std::uint32_t kNoLink = 0xFFFFFFFFU;

  private:
    sptr<Node>                   root_{};
    NodeSubscription             subscription_{};
    std::vector<NodeId>          changed_nodes_{};
    bool                         node_inbox_overflow_{ false };
    bool                         hidden_subtree_changed_{ false };
    bool                         subtree_invalidated_{ false };
    std::uint64_t                observed_value_epoch_{ 0 };
    /// Scratch for `takeMovedRows`, reused across frames (moved indices only; capacities grow on demand).
    std::vector<std::uint32_t>   moved_watches_{};

    FlatIndex<const void*, std::uint32_t, std::hash<const void*>> watch_index_{};
    std::vector<BufferWatch>     watches_{};
    std::vector<RowBufferLink>   links_{};
    std::vector<std::uint32_t>   row_heads_{};
    std::vector<std::uint32_t>   row_marks_{};
    std::uint32_t                row_mark_epoch_{ 1 };
    std::uint32_t                watch_mark_epoch_{ 1 };
    std::uint32_t                free_watch_head_{ kNoLink };
    std::uint32_t                free_link_head_{ kNoLink };
};

} // namespace detail

VN_GRAPHICS_NS_END
