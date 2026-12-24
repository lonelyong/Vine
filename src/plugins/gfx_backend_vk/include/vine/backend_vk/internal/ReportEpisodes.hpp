#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

#include <vine/graphics/ReportOnce.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief ONE EPISODE PER VALUE of a cause enum, with `rearmAll` derived from the set instead of a hand-written list.
 *
 * @details
 * - WHY A SET AND NOT NAMED FIELDS (`G1` / `G6` / `G11`): a refusal set used to be N `ReportOnce` fields beside a
 *   hand-written `rearmAll()` that named every one again. A new condition then compiled while its episode was never
 *   re-armed: the condition reported once and stayed silent for the rest of the session, and only a reviewer could
 *   notice the omitted line.
 * - THE CAUSE ENUM IS THE TABLE: `Cause` ends with `Count`, the storage is `std::array<ReportOnce, Count>` and
 *   `rearmAll()` walks the array, so adding a cause grows the set and its re-arm in one edit.
 * - A CAUSE IS THE INDEX: `episodes[cause]` is the one episode that cause owns, read where the report site and the
 *   site that ends the episode live.
 * - `rearmAll()` IS THE SET-LEVEL RESET, not a policy: a caller that ends one condition calls `episodes[cause].rearm()`
 *   where that condition ends; `rearmAll()` is for a boundary where EVERY cause's condition is known to be over (a
 *   session starting, or a target handed out).
 *
 * @warning Not thread-safe as a whole: each `ReportOnce` is atomic, but walking the set is the caller's session or
 *          boundary operation under whatever lock states that boundary (see each owner's thread contract).
 */
template <typename Cause>
class ReportEpisodes {
  public:
    /// The number of episodes, derived from the last `Cause` value (`Cause::Count`).
    static constexpr std::size_t kCount = static_cast<std::size_t>(Cause::Count);

    static_assert(kCount > 0U, "ReportEpisodes needs at least one Cause value before Count");

    /**
     * @brief Gets the episode of @p cause.
     *
     * @param cause One of the values before `Cause::Count`; `Cause::Count` is the sentinel and not an episode.
     * @return The episode (borrowed; this set owns it).
     */
    vn::graphics::ReportOnce& operator[](const Cause cause) noexcept
    {
        assert(static_cast<std::size_t>(cause) < kCount);
        return episodes_[static_cast<std::size_t>(cause)];
    }

    /**
     * @brief Gets the episode of @p cause for a const reader.
     *
     * @param cause One of the values before `Cause::Count` (see the non-const overload).
     * @return The episode (borrowed; this set owns it).
     */
    const vn::graphics::ReportOnce& operator[](const Cause cause) const noexcept
    {
        assert(static_cast<std::size_t>(cause) < kCount);
        return episodes_[static_cast<std::size_t>(cause)];
    }

    /** @brief Ends every episode in the set: the caller states that no cause's condition holds any more. */
    void rearmAll() noexcept
    {
        for (vn::graphics::ReportOnce& episode : episodes_) {
            episode.rearm();
        }
    }

  private:
    std::array<vn::graphics::ReportOnce, kCount> episodes_{};
};

VN_BACKEND_VK_NS_END
