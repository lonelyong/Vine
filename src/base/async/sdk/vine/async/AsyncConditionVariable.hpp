#pragma once

#include "async_global.hpp"

#include <cassert>
#include <coroutine>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

#include "AsyncMutex.hpp"
#include "Task.hpp"

VN_ASYNC_NS_BEGIN

class AsyncConditionVariable;

namespace detail
{

class CvWaiter;

/**
 * @brief Shared state of an AsyncConditionVariable.
 *
 * The waiter list is intrusive (nodes live in coroutine frames), so awaiting
 * never allocates and there is no bad_alloc in the noexcept await path.
 * notified is a sticky flag that preserves a notification issued while no
 * waiter was registered; see AsyncConditionVariable for the exact semantics.
 * notify_epoch is the generation counter notify_all() bounds its release loop with: a waiter
 * stamped with the value current when it queued is released by a later notify_all, never by the
 * one that is running while it registers.
 */
struct CvState {
    std::mutex    mutex;
    CvWaiter*     head{ nullptr };
    CvWaiter*     tail{ nullptr };
    bool          notified{ false };
    /// Incremented by every notify_all() that finds a waiter; see notify_all().
    std::uint64_t notify_epoch{ 0 };
};

/**
 * @brief Intrusive waiter node for co_await cv.wait(mutex).
 *
 * Lives in the waiting coroutine's frame; created fresh per wait and never
 * reused. On destruction it unregisters itself from the list, so abandoning
 * the wait is safe. queued_ distinguishes "in the list" from "detached": a
 * detached node's destructor never touches the list, so notify can detach and
 * resume outside the lock without racing a concurrent destructor
 * (list-structure safety). Coroutine frame lifetime follows the framework
 * contract in async_global.hpp.
 * epoch_ records the generation this wait belongs to; notify_all() releases only the waiters
 * stamped before its own, so a predicate loop that registers again while the call is still
 * resuming waiters is left for the next notification.
 */
class CvWaiter {
  public:
    explicit CvWaiter(std::shared_ptr<CvState> state) noexcept
      : state_(std::move(state))
    {}

    CvWaiter(const CvWaiter&)            = delete;
    CvWaiter& operator=(const CvWaiter&) = delete;
    CvWaiter(CvWaiter&&)                 = delete;
    CvWaiter& operator=(CvWaiter&&)      = delete;

    ~CvWaiter() noexcept;

    /**
     * @brief Always defers to await_suspend for a single locked decision.
     *
     * @return false.
     */
    [[nodiscard]]
    bool await_ready() const noexcept
    {
        return false;
    }

    /**
     * @brief Consumes a pending notification or registers and suspends, all
     * under one lock.
     *
     * @param h The awaiting coroutine; stored to resume it on notify.
     * @return false to resume inline when a pending notification was consumed.
     */
    bool await_suspend(std::coroutine_handle<> h) noexcept;

    void await_resume() const noexcept
    {}

  private:
    friend struct CvState;
    friend class vn::async::AsyncConditionVariable;

    std::shared_ptr<CvState> state_;

    /// The awaiting coroutine; non-null while waiting or being resumed.
    std::coroutine_handle<> handle_{};

    /// true while this node is linked into the waiter list.
    bool queued_{ false };

    /// The notify generation this wait belongs to; see notify_all().
    std::uint64_t epoch_{ 0 };

    /// List links; non-null while queued.
    CvWaiter* next_{ nullptr };
    CvWaiter* prev_{ nullptr };
};

inline bool CvWaiter::await_suspend(std::coroutine_handle<> h) noexcept
{
    assert(h);
    handle_ = h;
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->notified) {
        state_->notified = false;
        return false; // A pending notification was consumed; do not suspend.
    }
    epoch_  = state_->notify_epoch;
    queued_ = true;
    prev_   = state_->tail;
    next_   = nullptr;
    if (state_->tail) {
        state_->tail->next_ = this;
    }
    else {
        state_->head = this;
    }
    state_->tail = this;
    return true;
}

inline CvWaiter::~CvWaiter() noexcept
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (queued_) {
        if (prev_) {
            prev_->next_ = next_;
        }
        else {
            assert(state_->head == this);
            state_->head = next_;
        }
        if (next_) {
            next_->prev_ = prev_;
        }
        else {
            assert(state_->tail == this);
            state_->tail = prev_;
        }
        queued_ = false;
        prev_   = nullptr;
        next_   = nullptr;
    }
}

/**
 * @brief Drives wait(mutex) with the condition's shared state already in the frame.
 *
 * @param state Shared condition state kept alive by the coroutine frame.
 * @param mutex Mutex the caller holds; re-acquired before the task returns.
 * @return A task completing when notified and the mutex is re-held.
 */
inline Task<void> waitOnCondition(std::shared_ptr<CvState> state, AsyncMutex& mutex)
{
    mutex.unlock();
    co_await CvWaiter{ std::move(state) };
    co_await mutex.lock();
}

/**
 * @brief Drives wait(guard) with the condition's shared state already in the frame.
 *
 * @param state Shared condition state kept alive by the coroutine frame.
 * @param guard Guard holding the mutex this wait releases and re-acquires.
 * @return A task completing when notified and the mutex is re-held by the guard.
 */
inline Task<void> waitOnCondition(std::shared_ptr<CvState> state, AsyncLockGuard& guard)
{
    AsyncMutex* mutex = guard.mutex();
    assert(mutex); // The caller must hold the lock through this guard.
    guard.unlock();
    co_await CvWaiter{ std::move(state) };
    guard = co_await mutex->scopedLock();
}

} // namespace detail

/**
 * @brief Async condition variable used with AsyncMutex.
 *
 * wait(mutex) releases the mutex, suspends until notified, then re-acquires
 * the mutex before returning; the caller must hold the mutex and re-check its
 * predicate in a loop, as with std::condition_variable.
 *
 * A caller that holds the lock through an AsyncLockGuard must use the guard
 * overload: the mutex overload releases the lock behind the guard's back, so a
 * guard that outlives an abandoned wait would unlock a mutex it no longer owns.
 *
 * Notification semantics: unlike std::condition_variable, a notify issued
 * while no waiter is registered is NOT a no-op — it is preserved by a sticky
 * flag and consumed by the next waiter. This deviation is structurally
 * necessary: with a separate AsyncMutex, "release the mutex and register the
 * wait" cannot be atomic, and dropping the notification would deadlock a
 * waiter whose notify arrived between its unlock and its registration. Under
 * the standard predicate-loop usage the extra wakeup is benign (std::condition_variable
 * already permits spurious wakeups).
 *
 * Lifecycle (framework contract, see async_global.hpp): the internal mutex
 * protects the notified flag and the intrusive waiter list. The list stores
 * raw waiter pointers living in coroutine frames, so:
 *   - a waiting coroutine may be destroyed while queued (it unregisters itself), but not concurrently with the notify
 *     that is resuming it (async_global.hpp);
 *   - the condition variable object may be destroyed by a waiter released inside notify_one/notify_all - both take a
 *     reference to the shared state for the whole call;
 *   - a coroutine must not be destroyed concurrently with the notify that
 *     resumes it (no concurrent destroy during the resume window);
 *   - resuming a waiter can synchronously destroy sibling waiters (a whenAny
 *     winner destroys the still-suspended losers on completion), so notify
 *     never holds a waiter pointer across a resume;
 *   - abandoning a wait is safe: the waiter unregisters itself (queued_).
 * queued_ protects the LIST against concurrent destruction, not the frame.
 *
 * Threading: notify_one()/notify_all() may be called from any thread, and the waiters they wake
 * are resumed on the notifying thread. A wait() task keeps the shared state alive, so the condition
 * variable object may be destroyed before the task is awaited; the predicate and the mutex stay the
 * caller's (see the loop rule above).
 * notify_all() releases the waiters that were queued when it was called: a waiter that a resumed
 * predicate loop registers again during that call belongs to the next generation and waits for the
 * next notification.
 */
class AsyncConditionVariable {
  public:
    AsyncConditionVariable() noexcept = default;

    AsyncConditionVariable(const AsyncConditionVariable&)            = delete;
    AsyncConditionVariable& operator=(const AsyncConditionVariable&) = delete;

    /**
     * @brief Releases the mutex and suspends until notified, then re-acquires.
     *
     * @warning
     * - A caller that holds the mutex through an AsyncLockGuard must call wait(AsyncLockGuard&)
     *   instead. This overload unlocks the mutex without telling the guard, so a wait that is
     *   abandoned (its coroutine destroyed by a whenAny loser, for example) leaves a guard that
     *   still believes it owns the lock and unlocks it a second time.
     *
     * @param mutex Mutex the caller holds; re-acquired before returning; must outlive the wait.
     * @return A task completing when notified and the mutex is re-held.
     */
    [[nodiscard]]
    Task<void> wait(AsyncMutex& mutex)
    {
        return detail::waitOnCondition(state_, mutex);
    }

    /**
     * @brief Releases the guard's mutex, suspends until notified, then re-acquires and re-arms it.
     *
     * @details
     * - The guard is empty while the wait runs, so destroying an abandoned wait (a whenAny
     *   sibling, for example) does not leave behind a guard that still claims the lock.
     * - On return the guard owns the mutex again; use it as any guard obtained from
     *   AsyncMutex::scopedLock().
     * - Prefer this overload whenever the caller holds the lock through AsyncLockGuard.
     *
     * @warning
     * - The guard must hold a mutex when the wait starts; an empty guard is a programming error.
     *
     * @param guard Guard holding the mutex this wait releases and re-acquires; guard and mutex must
     *        outlive the wait.
     * @return A task completing when notified and the mutex is re-held by the guard.
     */
    [[nodiscard]]
    Task<void> wait(AsyncLockGuard& guard)
    {
        return detail::waitOnCondition(state_, guard);
    }

    /**
     * @brief Resumes one waiting coroutine, or records a pending notification.
     */
    void notify_one() noexcept
    {
        // One reference for the whole call: the waiter released here may be the object that destroys the condition
        // variable, and the state has to outlive the wake-up it is doing.
        auto state = state_;

        detail::CvWaiter* w = nullptr;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->head) {
                w            = state->head;
                state->head = w->next_;
                if (!state->head) {
                    state->tail = nullptr;
                }
                else {
                    state->head->prev_ = nullptr;
                }
                w->next_   = nullptr;
                w->prev_   = nullptr;
                w->queued_ = false;
            }
            else {
                state->notified = true; // Preserve the notification.
            }
        }
        if (w) {
            assert(w->handle_);
            w->handle_.resume(); // Resume outside the lock.
        }
    }

    /**
     * @brief Resumes every waiting coroutine, or records a pending notification.
     *
     * @details
     * - Waiters are popped and resumed one at a time; this never holds a waiter
     *   pointer across a resume. That is essential because resuming a waiter
     *   can synchronously destroy another waiter: if the resumed waiter is the
     *   winner of a whenAny, its completion destroys the still-suspended
     *   siblings (structured concurrency). A batch loop that detached the whole
     *   list first would then resume a dangling handle for each destroyed
     *   sibling; popping one at a time lets a destroyed sibling's destructor
     *   unregister it under the lock, so the next iteration simply finds it
     *   gone.
     * - The release loop is bounded by a generation number, not by "the list is empty": this call
     *   releases exactly the waiters that were queued when it started. A resumed waiter whose
     *   predicate is still false registers again inside this call, and it belongs to the next
     *   generation - releasing it here would hand the same waiter back to this loop forever, so a
     *   predicate loop would make notify_all() never return. AsyncEvent::set() bounds itself the
     *   same way.
     *
     * The sticky flag is armed in the SAME critical section as the emptiness
     * check: an empty list sets `notified` under the same lock, so a waiter
     * registering afterwards consumes that flag in await_suspend instead of
     * parking. A waiter that registers during the release loop gets the new
     * epoch and is left for the next notification; it cannot slip between the
     * emptiness check and the sticky arm.
     */
    void notify_all() noexcept
    {
        // One reference for the whole loop: a waiter released here may be the object that destroys the condition
        // variable, and the next iteration still needs the mutex and the list.
        auto state = state_;

        std::uint64_t boundary = 0;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (!state->head) {
                state->notified = true; // Preserve the notification.
                return;
            }
            boundary = ++state->notify_epoch;
        }
        for (;;) {
            detail::CvWaiter* w = nullptr;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->head && state->head->epoch_ < boundary) {
                    w            = state->head;
                    state->head = w->next_;
                    if (!state->head) {
                        state->tail = nullptr;
                    }
                    else {
                        state->head->prev_ = nullptr;
                    }
                    w->next_   = nullptr;
                    w->prev_   = nullptr;
                    w->queued_ = false;
                }
            }
            if (!w) {
                break;
            }
            assert(w->handle_);
            w->handle_.resume(); // Resume outside the lock.
        }
    }

  private:
    std::shared_ptr<detail::CvState> state_{ std::make_shared<detail::CvState>() };
};

VN_ASYNC_NS_END
