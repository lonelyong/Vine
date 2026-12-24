#pragma once

#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/backend_vk_global.hpp>
#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace detail {

/**
 * @brief ONE driver's recorded-but-unproven uploads: the pending entries and the staging buffers their copies read.
 *
 * @details
 * - ONE SHAPE FOR BOTH CONTENT CACHES (`G1` / `G6`): `ContentImages` and `ContentGeometry` publish on the same fence
 *   evidence and abandon on the same failed submission, so the pending map and the staging-buffer ledger have one
 *   definition instead of two parallel structures that can drift apart.
 * - THE KEY AND THE ENTRY TYPE ARE THE OWNER'S: the image cache keys by `ContentRef`, the stream cache by `StreamKey`,
 *   and each keeps its own publication and retirement rules beside this book.
 */
template <typename Key, typename Entry, typename Hash = std::hash<Key>>
struct UploadBatch {
    using PendingMap = std::unordered_map<Key, std::shared_ptr<Entry>, Hash>;

    /// Copies recorded into this driver's command buffer and not proven complete yet.
    PendingMap pending{};
    /// Host-visible staging buffers those copies read, destroyed when the batch completes and parked when it abandons.
    std::vector<std::pair<VkBuffer, MemorySlice>> staging{};

    /**
     * @brief Answers whether this batch has a pending copy or a staging buffer still alive.
     *
     * @return true when a recorded copy has not been settled yet.
     */
    bool empty() const noexcept
    {
        return pending.empty() && staging.empty();
    }

    /**
     * @brief Destroys every staging buffer and clears the ledger (the batch's fence was waited on).
     *
     * @param destroy Called with each `(buffer, memory)` pair; the callback's buffer/memory may be cleared.
     */
    template <typename Destroy>
    void destroyStaging(Destroy&& destroy)
    {
        for (auto& [buffer, memory] : staging) {
            destroy(buffer, memory);
        }
        staging.clear();
    }

    /**
     * @brief Hands every staging buffer to @p park and clears the ledger (the batch's submission never ran).
     *
     * @param park Called with each `(buffer, memory)` pair; the callback owns the lifetime decision.
     */
    template <typename Park>
    void parkStaging(Park&& park)
    {
        for (auto& [buffer, memory] : staging) {
            park(buffer, memory);
        }
        staging.clear();
    }
};

} // namespace detail

VN_BACKEND_VK_NS_END
