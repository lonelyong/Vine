#pragma once

#include "async_global.hpp"

#include <cassert>
#include <coroutine>
#include <cstddef>
#include <mutex>

#include "detail/WaiterQueue.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief Counting semaphore that can be awaited from a coroutine.
 *
 * co_await semaphore.acquire() suspends until a permit is available. Waiters
 * are served in FIFO order: when a permit is released, the next waiter is
 * resumed on the thread that called release(), and a new acquirer (including
 * try_acquire()) does not barge ahead of a queued waiter. Thread-safe.
 *
 * Lifetime: the semaphore must outlive every coroutine waiting on it and every
 * release() that resumes one; the waiter queue is intrusive (nodes live in the
 * awaiting coroutine frames) and release() accesses the semaphore again after
 * each resumed waiter returns. An abandoned wait is safe: the awaiter
 * unregisters itself.
 */
class AsyncSemaphore {
  public:
    explicit AsyncSemaphore(std::ptrdiff_t count = 0) noexcept
      : count_(count)
    {
        // std::counting_semaphore's precondition: a negative initial count would leave the
        // semaphore in debt and park every acquirer until enough permits had been released.
        assert(count >= 0);
    }

    AsyncSemaphore(const AsyncSemaphore&)            = delete;
    AsyncSemaphore& operator=(const AsyncSemaphore&) = delete;

    ~AsyncSemaphore()
    {
        // Debug check: destroying a semaphore with waiters queued is a lifetime violation -
        // their ~AcquireAwaiter would later lock a destroyed mutex_.
        assert(waiters_.empty());
    }

    /**
     * @brief Consumes a permit without suspending.
     *
     * @details
     * - A queued waiter is served first: while waiters are parked this reports false even if a
     *   permit was just released for one of them (the FIFO policy of tokio::sync::Semaphore; a
     *   count-only std::counting_semaphore allows barging).
     *
     * @return true if a permit was consumed, false if none is available or waiters are queued.
     */
    [[nodiscard]]
    bool try_acquire() noexcept;

    /**
     * @brief Returns a permit, resuming the next waiter if any.
     *
     * @param n Number of permits to release; a non-positive count is a no-op.
     */
    void release(std::ptrdiff_t n = 1) noexcept;

    /**
     * @brief Awaiter that consumes a permit, suspending if none is available.
     */
    class AcquireAwaiter : public detail::WaiterLink<AcquireAwaiter> {
      public:
        explicit AcquireAwaiter(AsyncSemaphore& semaphore) noexcept
          : semaphore_(semaphore)
        {}

        AcquireAwaiter(const AcquireAwaiter&)            = delete;
        AcquireAwaiter& operator=(const AcquireAwaiter&) = delete;

        ~AcquireAwaiter() noexcept;

        [[nodiscard]]
        bool await_ready() const noexcept
        {
            return semaphore_.try_acquire();
        }

        bool await_suspend(std::coroutine_handle<> h) noexcept;

        void await_resume() const noexcept
        {}

      private:
        friend class AsyncSemaphore;

        AsyncSemaphore&         semaphore_;
        std::coroutine_handle<> waiter_{};
    };

    /**
     * @brief Returns an awaiter that consumes a permit.
     *
     * @return An awaiter; co_await it to hold a permit until release().
     */
    [[nodiscard]]
    AcquireAwaiter acquire() noexcept
    {
        return AcquireAwaiter{ *this };
    }

  private:
    /**
     * @brief Consumes one permit if one is free and no waiter is queued; caller must hold mutex_.
     *
     * @return true when a permit was consumed.
     */
    bool tryAcquireLocked() noexcept
    {
        if (count_ > 0 && waiters_.empty()) {
            --count_;
            return true;
        }
        return false;
    }

    std::mutex                         mutex_{};
    std::ptrdiff_t                     count_;
    /// Waiters in FIFO order; a queued waiter precedes any new acquisition.
    detail::WaiterQueue<AcquireAwaiter> waiters_{};
};

inline bool AsyncSemaphore::try_acquire() noexcept
{
    std::lock_guard lock(mutex_);
    return tryAcquireLocked();
}

inline bool AsyncSemaphore::AcquireAwaiter::await_suspend(std::coroutine_handle<> h) noexcept
{
    waiter_ = h;
    std::lock_guard lock(semaphore_.mutex_);
    if (semaphore_.tryAcquireLocked()) {
        waiter_ = {};
        return false; // do not suspend
    }
    semaphore_.waiters_.pushBack(*this);
    return true;
}

inline AsyncSemaphore::AcquireAwaiter::~AcquireAwaiter() noexcept
{
    if (waiter_) {
        std::lock_guard lock(semaphore_.mutex_);
        semaphore_.waiters_.unlink(*this);
    }
}

inline void AsyncSemaphore::release(std::ptrdiff_t n) noexcept
{
    if (n <= 0) {
        // Releasing nothing is a no-op; a negative count would instead leave the semaphore
        // permanently below zero, so every later acquire() would park forever.
        return;
    }
    {
        std::lock_guard lock(mutex_);
        count_ += n;
    }
    // Grant and resume waiters one at a time, popping from the shared list
    // under the lock, so a resumed waiter whose completion destroys a still-
    // suspended sibling (e.g. a whenAny winner) never leaves a stale handle:
    // the destroyed sibling unregisters itself and is simply not popped. New
    // acquirers queue while a waiter is parked (tryAcquireLocked refuses to consume a permit
    // while waiters_ is non-empty, and both try_acquire() and await_suspend() use it), so a
    // released permit reaches the queue before a fast path can take it; permits left after the
    // queue drains stay in count_.
    for (;;) {
        std::coroutine_handle<> h;
        {
            std::lock_guard lock(mutex_);
            if (!waiters_.empty() && count_ > 0) {
                auto* a = waiters_.popFront();
                --count_;
                h          = a->waiter_;
                a->waiter_ = {};
            }
        }
        if (!h) {
            break;
        }
        h.resume(); // Resume outside the lock.
    }
}

VN_ASYNC_NS_END
