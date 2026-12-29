#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <atomic>
#include <cstdint>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One device-scoped generation token minted when a Vulkan resource is created.
 *
 * @details
 * - Tokens are POD values copied beside handles without allocation or lock on the steady path. Zero means "no token"
 *   (an absent/unminted binding); every minted token is non-zero and never repeats for the session.
 */
struct ResourceToken {
    std::uint64_t value{ 0 };

    constexpr bool valid() const noexcept
    {
        return value != 0U;
    }

    friend constexpr bool operator==(const ResourceToken&, const ResourceToken&) noexcept = default;
};

/**
 * @brief The device's one atomic monotonic token source (see `ResourceToken`).
 *
 * @details
 * - One source per device, shared by every resource owner (texture views, target views, samplers, ring buffers), so
 *   two owners minting resources whose Vulkan handle values happen to match still get distinct tokens.
 */
class ResourceTokens final {
  public:
    ResourceTokens() noexcept = default;
    ResourceTokens(const ResourceTokens&)            = delete;
    ResourceTokens& operator=(const ResourceTokens&) = delete;

    /** @brief Mints the next non-zero token (atomic, lock-free on the hot path). */
    [[nodiscard]] ResourceToken mint() noexcept
    {
        return ResourceToken{ next_.fetch_add(1U, std::memory_order_relaxed) };
    }

  private:
    std::atomic<std::uint64_t> next_{ 1U };
};

VN_BACKEND_VK_NS_END
