#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Ptr.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Node.hpp>

#include "ContentChange.hpp"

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
 *   `SceneChangeFeed` owns all three and answers only "what changed"; `ScenePublisher` owns the rows and decides
 *   what to re-derive. Keeping the sources out of the publisher's row logic is what keeps both readable.
 * - OWNERSHIP: the feed owns the root share (so the subscription's root outlives it), the single RAII
 *   `NodeSubscription`, the changed-node inbox, the last value clock and the watched-buffer table. A second Scene
 *   sharing the root owns its own feed and its own subscription; there is no process-wide observer registry.
 * - CALLBACK: `nodeChanged()` only appends an id to the inbox; all graph reads happen later in `ScenePublisher`.
 *   The callback is `noexcept` because node mutators are: a failed inbox allocation raises an overflow flag instead
 *   of terminating the process, and the publisher answers overflow with one full table rebuild.
 * - VALUE WATCH: only position and instance-transform buffers can change a leaf's bounds without a node announcement;
 *   the feed maps one entry per unique buffer address and reports when a revision moved. A vanished weak handle is
 *   dropped, not reported as a change; a recycled address refreshes an expired entry to the new buffer.
 */
class SceneChangeFeed final : private NodeChangeObserver
{
  public:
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
     * @brief Takes the node ids reported since the last call, deduplicated, and clears the inbox.
     *
     * @param overflowed Receives whether the inbox overflowed (some ids were lost); optional. An overflow is cleared.
     * @return The distinct changed node ids; order is not significant.
     */
    std::vector<NodeId> takeNodeChanges(bool* overflowed = nullptr);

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

    /** @brief Adds the position/instance buffers of @p geometry to the watched set (deduplicated by address). */
    void watchGeometry(const Geometry& geometry);

    /** @brief Drops every watched buffer (a table rebuild starts its watch set fresh). */
    void clearWatches() noexcept;

    /** @brief Answers whether any watched buffer's revision moved since the last check (updates its shadow revision). */
    bool buffersMoved() noexcept;

  private:
    void nodeChanged(NodeId node) noexcept override;

    struct BufferWatch {
        wptr<const vn::Buffer<float>> buffer{};
        std::uint64_t                 revision{ 0 };
    };

  private:
    sptr<Node>                   root_{};
    NodeSubscription             subscription_{};
    std::vector<NodeId>          changed_nodes_{};
    bool                         node_inbox_overflow_{ false };
    std::uint64_t                observed_value_epoch_{ 0 };
    std::unordered_map<const void*, BufferWatch> buffer_watches_{};
};

} // namespace detail

VN_GRAPHICS_NS_END
