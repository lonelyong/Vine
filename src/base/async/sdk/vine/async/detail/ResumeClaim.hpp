#pragma once

#include <vine/async/async_global.hpp>

#include <coroutine>
#include <mutex>
#include <utility>

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Single-slot claim for a queued resume that its owner may withdraw.
 *
 * @details
 * - A hop or a hand-off cannot publish a bare coroutine handle: the awaiter may be destroyed
 *   (a Destroy composition that lost its race, a cancelled scope) before the queued work runs.
 *   Publishing the handle into a claim gives its owner something to withdraw in its destructor
 *   and the worker something that reports "nothing to resume" instead of a freed frame.
 * - The claim protects only the slot. The coroutine frame's lifetime across the resume itself
 *   stays the framework contract in async_global.hpp: no concurrent destroy during a resume.
 */
class ResumeClaim {
  public:
    ResumeClaim() noexcept = default;

    ResumeClaim(const ResumeClaim&)            = delete;
    ResumeClaim& operator=(const ResumeClaim&) = delete;

    /**
     * @brief Arms the claim with the coroutine the queued work should resume.
     *
     * @param waiter Coroutine to resume; must be non-empty.
     */
    void arm(std::coroutine_handle<> waiter) noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waiter_ = waiter;
    }

    /**
     * @brief Takes the claimed coroutine out of the slot.
     *
     * @return The coroutine to resume, or an empty handle once withdrawn or already taken.
     */
    std::coroutine_handle<> take() noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(waiter_, {});
    }

    /**
     * @brief Withdraws an unclaimed coroutine, so a later take() resumes nothing.
     */
    void withdraw() noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waiter_ = {};
    }

  private:
    std::mutex              mutex_;
    std::coroutine_handle<> waiter_{};
};

} // namespace detail

VN_ASYNC_NS_END
