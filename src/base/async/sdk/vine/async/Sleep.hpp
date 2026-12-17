#pragma once

#include "async_global.hpp"

#include <chrono>
#include <coroutine>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>

#include <vine/CancellationToken.hpp>

#include "Cancellation.hpp"
#include "Task.hpp"
#include "detail/TimerService.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Awaiter that resumes a coroutine after a duration, or on cancellation.
 *
 * The wait is one deadline in the shared TimerService: no thread per sleep, no
 * polling, and a cancelled token wakes the coroutine at once (on the timer
 * thread). await_resume then throws TaskCancelledException. Destroying the
 * awaiting frame before the deadline abandons the wait, so the timer thread
 * never resumes a destroyed frame.
 */
class SleepAwaiter {
  public:
    SleepAwaiter(std::chrono::milliseconds duration, CancellationToken token)
      : node_(std::make_shared<TimerNode>())
      , duration_(duration)
      , token_(std::move(token))
    {}

    SleepAwaiter(const SleepAwaiter&)            = delete;
    SleepAwaiter& operator=(const SleepAwaiter&) = delete;

    /**
     * @brief Abandons the wait when the awaiting frame is destroyed.
     *
     * The token registration is dropped first, so no callback can be in flight
     * (or fire) once the node is claimed; the timer thread either observes the
     * claim while the node is still queued and never resumes it, or it already
     * passed the resume itself, which is the framework contract in
     * async_global.hpp (no concurrent destroy during a resume).
     */
    ~SleepAwaiter() noexcept
    {
        stop_callback_.reset();
        if (scheduled_) {
            TimerService::instance().abandon(node_);
        }
    }

    /**
     * @brief Returns whether the sleep completes without suspending.
     *
     * @return true for zero/negative durations or an already-cancelled token.
     */
    [[nodiscard]]
    bool await_ready() const noexcept
    {
        return duration_.count() <= 0 || token_.stop_requested();
    }

    /**
     * @brief Arms the shared timer and suspends.
     *
     * @param h Coroutine to resume at the deadline (or on cancellation).
     * @return true to suspend; false when the token was stop-requested while arming,
     * in which case the wait was never scheduled and await_resume throws.
     */
    bool await_suspend(std::coroutine_handle<> h)
    {
        node_->deadline     = std::chrono::steady_clock::now() + duration_;
        node_->continuation = h;

        if (token_.stop_possible()) {
            // May invoke the callback synchronously when the token is already
            // stopped. requestStop() then only marks the node, so nothing is
            // resumed while we are still inside await_suspend.
            stop_callback_.emplace(token_, StopRequest{ node_ });
        }

        // Publish last: schedule() hands the node to the timer thread, and the
        // destructor (which may run on that thread, at the deadline) reads this
        // flag, so it has to be written before the node becomes visible.
        scheduled_ = true;
        if (!TimerService::instance().schedule(node_)) {
            scheduled_ = false; // Never published, so there is nothing to abandon.
            return false;       // Stop-requested while arming: no wait, await_resume throws.
        }
        return true;
    }

    /**
     * @brief Ends the wait and throws when it was cut short by cancellation.
     */
    void await_resume()
    {
        // The wait is over - the timer claimed the node, or the wait was never armed - so the
        // destructor has nothing left to abandon.
        scheduled_ = false;
        if (token_.stop_requested()) {
            throw TaskCancelledException{};
        }
    }

  private:
    /**
     * @brief Stop-callback body: asks the service to wake this wait early.
     */
    struct StopRequest {
        std::shared_ptr<TimerNode> node;

        void operator()() const noexcept
        {
            TimerService::instance().requestStop(node);
        }
    };

    /// This wait's identity in the timer service; the awaiter owns it.
    std::shared_ptr<TimerNode> node_;

    std::chrono::milliseconds duration_;
    CancellationToken         token_;

    /// Token registration; declared after node_ so it dies before it.
    std::optional<std::stop_callback<StopRequest>> stop_callback_;

    /// true while the node sits in the deadline queue: set before schedule(), cleared when schedule() refuses or await_resume() ends the wait; only then does the destructor abandon().
    bool scheduled_{ false };
};

} // namespace detail

/**
 * @brief Suspends the coroutine for the given duration.
 *
 * @details
 * - The wake-up is a deadline in the process-wide timer service, so a sleep costs one timer entry
 *   rather than one OS thread, and one wake-up rather than one per polling slice.
 * - The continuation runs on **that timer thread** - after the deadline, after an early wake and
 *   after a cancelled sleep - and one thread runs every timer in the process. Keep the code that
 *   follows a `sleepFor` short, and use `scheduleOn` / `resumeOn` to get back to the thread a caller
 *   wants. Blocking there (on the `result()` of another task, on a UI thread's queue) stalls every
 *   sleep, every `withTimeout` and every queue hand-off in the process, including its own.
 * - Cancelling the token resumes the coroutine immediately and await_resume throws
 *   TaskCancelledException; destroying the awaiting task before the deadline abandons the wait safely.
 *
 * @param duration Sleep duration; zero or negative returns immediately.
 * @param token Optional cancellation token.
 * @return A task that completes after the duration.
 */
[[nodiscard]]
inline Task<void> sleepFor(std::chrono::milliseconds duration, CancellationToken token = {})
{
    co_await detail::SleepAwaiter{ duration, std::move(token) };
}

VN_ASYNC_NS_END
