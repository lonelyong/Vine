#pragma once

#include "async_global.hpp"

#include <coroutine>
#include <cstddef>
#include <memory>
#include <mutex>

#include "AsyncManualResetEvent.hpp"
#include "Task.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Shared state of an AsyncLatch.
 */
struct LatchState {
    std::mutex            mutex;
    std::size_t           count{ 0 };
    AsyncManualResetEvent done;
};

/**
 * @brief Drives wait() with the latch state already copied into the coroutine frame.
 *
 * The public member is a plain forwarder: its state copy happens at call time, before the task
 * is returned, so destroying the latch before the task is awaited is safe.
 *
 * @param state Shared latch state kept alive by the coroutine frame.
 * @return A task completing when the latch releases.
 */
inline Task<void> waitOnLatch(std::shared_ptr<LatchState> state)
{
    co_await state->done;
}

} // namespace detail

/**
 * @brief Count-down latch for one-time synchronization.
 *
 * wait() suspends until the initial count reaches zero via count_down(); once
 * released it returns immediately forever (manual-reset semantics). A latch
 * constructed with a count of zero is already released: wait() completes
 * without suspending and try_wait() reports true from the start. Thread-safe.
 *
 * Threading: count_down() may be called from any thread, and the waiters it releases are
 * resumed on the thread that called it. A destroyed waiter unregisters itself (see AsyncManualResetEvent),
 * and the latch object itself may be destroyed by a waiter released inside that resume, because
 * the call holds the shared state for its duration.
 */
class AsyncLatch {
  public:
    /**
     * @brief Constructs a latch.
     *
     * @param count Number of count_down() calls required to release waiters.
     */
    explicit AsyncLatch(std::size_t count)
      : state_(std::make_shared<detail::LatchState>())
    {
        state_->count = count;
        if (count == 0) {
            // A latch that starts at zero is already released: wait() must not
            // suspend, otherwise it would hang forever (try_wait() already
            // reports true for it, and no count_down() is pending).
            state_->done.set();
        }
    }

    AsyncLatch(const AsyncLatch&)            = delete;
    AsyncLatch& operator=(const AsyncLatch&) = delete;

    /**
     * @brief Decrements the count; releases waiters when it reaches zero.
     *
     * @param n Amount to decrement (clamped at the current count).
     */
    void count_down(std::size_t n = 1)
    {
        // Hold the state from entry: the last waiter released inside set() may destroy the latch
        // object before this call returns, and the state must stay alive for the whole call.
        auto state = state_;

        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            const bool was_pending = state->count != 0;
            if (n > state->count) {
                n = state->count;
            }
            state->count -= n;
            ready = was_pending && state->count == 0;
        }
        if (ready) {
            state->done.set();
        }
    }

    /**
     * @brief Returns whether the count has reached zero; mirrors std::latch::try_wait().
     *
     * @return true if wait() would not suspend.
     */
    bool try_wait() const
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->count == 0;
    }

    /**
     * @brief Awaits until the count reaches zero.
     *
     * The returned task keeps the latch state alive, so the latch object may be destroyed before
     * the task is awaited.
     *
     * @return A task completing when the latch releases.
     */
    [[nodiscard]]
    Task<void> wait()
    {
        return detail::waitOnLatch(state_);
    }

  private:
    std::shared_ptr<detail::LatchState> state_;
};

VN_ASYNC_NS_END
