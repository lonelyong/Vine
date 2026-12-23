#pragma once

#include <vine/async/async_global.hpp>

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief One pending wait in the shared timer service.
 *
 * Owned by the awaiter; the service keeps only a weak reference, so a timer
 * can never outlive the frame waiting on it. Every flag and `id` is guarded by
 * the service mutex: `in_timers` publishes the node into the deadline queue, `stop_requested`
 * records a token stop that arrived while arming, `settled` is the claim deciding who may
 * resume the continuation, `early_queued` marks a node in the early-wake queue, and `id` locates
 * the node's map entry so `abandon()` can erase it immediately.
 */
struct TimerNode {
    std::chrono::steady_clock::time_point deadline{};
    std::coroutine_handle<>               continuation{};

    /// true once claimed (resumed) or abandoned; never resumed after that.
    bool settled{ false };

    /// true when the wait's token was stop-requested before the node was scheduled.
    bool stop_requested{ false };

    /// true while the node sits in the service's early-wake queue.
    bool early_queued{ false };

    /// Key under which the node sits in the service's deadline map while `in_timers` is true.
    std::uint64_t id{ 0 };

    /// true while the node's entry is still in the deadline map; abandon() erases it.
    bool in_timers{ false };
};

/**
 * @brief The action a posted wake-up runs on the timer thread.
 *
 * A plain function pointer rather than a std::function: a post happens inside a
 * stop_callback, where allocating for a type-erased callable would be one more thing that can
 * fail. What the action needs travels beside it as a shared_ptr, so the queue entry keeps that
 * object alive until the action has run.
 */
using WakeAction = void (*)(void*) noexcept;

/**
 * @brief One wake-up posted by another thread, waiting for the timer thread to run it.
 */
struct PostedWake {
    std::shared_ptr<void> owner{};           // Kept alive until action has run.
    WakeAction            action{ nullptr }; // Invoked with owner.get(); never null.
};

/**
 * @brief Process-wide timer thread shared by sleeps and deferred wake-ups.
 *
 * One thread serves every pending wait instead of one thread per wait, it waits exactly until
 * the earliest deadline (no polling slices), and a token cancellation wakes its waiter at once -
 * on the timer thread, never in the cancelling thread's stack. The service owns no coroutine
 * state: nodes are weak references, so a node whose awaiter is gone is simply dropped - at once
 * when its awaiter abandons it, or at its deadline otherwise.
 *
 * Lifetime: the instance is intentionally never destroyed. It owns a process-wide thread, and
 * any static-destruction order would either join that thread (blocking exit) or leave a pending
 * waiter with a destroyed mutex. The running worker keeps the object reachable, so it is not a
 * reported leak.
 */
class TimerService {
  public:
    /**
     * @brief Returns the process-wide service, starting its thread on first use.
     *
     * @return The service; never null and never destroyed.
     */
    static TimerService& instance() noexcept;

    /**
     * @brief Publishes a node into the deadline queue.
     *
     * @param node Node to arm; its deadline and continuation must be set.
     * @return true when the wait is live, false when the token was stop-requested while arming
     *         and the caller must not suspend.
     */
    bool schedule(const std::shared_ptr<TimerNode>& node);

    /**
     * @brief Asks the timer thread to resume a wait early because its token was stop-requested.
     *
     * Only queues the request: the resume happens on the timer thread, never in
     * the caller's stack. Resuming in the cancelling thread's stack would run
     * the whole continuation inside request_stop() - re-entrant into whatever
     * the canceller holds - and it also changes the hand-off timing observable
     * to other threads (measured: it made a thread-handshake test in test_gui
     * fail 6/10 runs where the thread-based implementation failed 0/10).
     *
     * @param node Node whose token was stop-requested.
     */
    void requestStop(const std::shared_ptr<TimerNode>& node) noexcept;

    /**
     * @brief Abandons a wait without resuming it (its frame is going away) and drops its deadline entry.
     *
     * @param node Node to abandon; a no-op when it was already claimed.
     */
    void abandon(const std::shared_ptr<TimerNode>& node) noexcept;

    /**
     * @brief Queues a wake-up for the timer thread, resuming nobody on the calling one.
     *
     * For a thread that must wake a coroutine but may not resume it itself - a stop_callback
     * above all: the resumed coroutine unwinds and destroys that callback, and destroying a
     * stop_callback while its own callback runs on the same thread is the case the standard
     * leaves undefined (libstdc++ tolerates it, libc++/MSVC are not verified). Posted here,
     * the resume happens on the timer thread, so the callback has already returned and
     * ~stop_callback is then the sanctioned cross-thread block.
     *
     * @param owner Object the action needs; the queue entry owns it until the action has run,
     *              so a coroutine that gives up before the wake-up arrives is still safe.
     * @param action Callback invoked with owner.get() on the timer thread; must not be null.
     */
    void postWake(std::shared_ptr<void> owner, WakeAction action) noexcept;

  private:
    TimerService() noexcept = default;

    TimerService(const TimerService&)            = delete;
    TimerService& operator=(const TimerService&) = delete;

    /**
     * @brief Timer thread body: wait for the earliest deadline, then wake one waiter.
     */
    void run() noexcept;

    /**
     * @brief Starts the worker thread on first use; the caller must hold mutex_.
     */
    void ensureWorkerLocked();

    std::mutex              mutex_;
    std::condition_variable cv_;

    /// Pending deadlines, earliest first, keyed by (deadline, id) so an abandoned or early-woken
    /// timer is erased at once instead of lingering in the map until its original deadline.
    std::map<std::pair<std::chrono::steady_clock::time_point, std::uint64_t>, std::weak_ptr<TimerNode>> timers_;

    /// Next timer id; guards uniqueness of the map key. Guarded by mutex_.
    std::uint64_t next_timer_id_{ 0 };

    /// Waits whose token was stop-requested, to be resumed by the timer thread.
    std::deque<std::weak_ptr<TimerNode>> early_;

    /// Wake-ups posted by other threads, to be run by the timer thread.
    std::deque<PostedWake> posted_;

    std::thread worker_;
};

inline TimerService& TimerService::instance() noexcept
{
    // Intentionally leaked; see the class comment.
    static TimerService* const service = new TimerService();
    return *service;
}

inline void TimerService::ensureWorkerLocked()
{
    if (!worker_.joinable()) {
        worker_ = std::thread([this] { run(); });
    }
}

inline bool TimerService::schedule(const std::shared_ptr<TimerNode>& node)
{
    std::lock_guard lock(mutex_);
    if (node->stop_requested) {
        return false; // Stop-requested while arming: never schedule a dead wait.
    }
    node->id = ++next_timer_id_;
    timers_.emplace(std::make_pair(node->deadline, node->id), node);
    node->in_timers = true;
    ensureWorkerLocked();
    // The new deadline may be earlier than the one the worker waits for.
    cv_.notify_all();
    return true;
}

inline void TimerService::requestStop(const std::shared_ptr<TimerNode>& node) noexcept
{
    {
        std::lock_guard lock(mutex_);
        if (node->settled || node->early_queued) {
            return;
        }
        node->stop_requested = true;
        if (!node->in_timers) {
            // schedule() sees `stop_requested` and refuses to suspend; nothing to resume.
            return;
        }
        node->early_queued = true;
        early_.push_back(node);
    }
    // Wake the worker: it may be waiting for a deadline far beyond this one.
    cv_.notify_all();
}

inline void TimerService::abandon(const std::shared_ptr<TimerNode>& node) noexcept
{
    std::lock_guard lock(mutex_);
    node->settled = true; // Never resumed; dropping its map entry also stops it from waiting out the deadline.
    if (node->in_timers) {
        timers_.erase(std::make_pair(node->deadline, node->id));
        node->in_timers = false;
    }
}

inline void TimerService::postWake(std::shared_ptr<void> owner, WakeAction action) noexcept
{
    assert(action != nullptr);
    {
        std::lock_guard lock(mutex_);
        // The queue grows by one entry per pending wake-up. Growth can fail, and a
        // stop_callback has nowhere to report that - the same exposure requestStop()'s
        // early_ queue already has, and the price of a wake-up that is allocation-free in
        // every other respect (the shared_ptr beside it only bumps a count).
        posted_.push_back(PostedWake{ std::move(owner), action });
        ensureWorkerLocked();
    }
    cv_.notify_all();
}

inline void TimerService::run() noexcept
{
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        // 1. Wake-ups posted by other threads come first, whatever the clock says: they are
        //    already due by the time they are queued.
        if (!posted_.empty()) {
            PostedWake wake = std::move(posted_.front());
            posted_.pop_front();
            lock.unlock();
            wake.action(wake.owner.get()); // Never hold the mutex across a wake-up.
            wake.owner.reset();            // The owner's destructor may run user code; release it outside the lock too.
            lock.lock();
            continue;
        }

        // 2. Waits whose token was stop-requested wake next, whatever their deadline: they were
        //    queued by requestStop() rather than by the clock.
        if (!early_.empty()) {
            auto node = early_.front().lock();
            early_.pop_front();

            std::coroutine_handle<> continuation{};
            if (node) {
                if (!node->settled) {
                    node->settled = true;
                    continuation  = node->continuation;
                }
                if (node->in_timers) {
                    timers_.erase(std::make_pair(node->deadline, node->id));
                    node->in_timers = false;
                }
            }
            if (continuation) {
                lock.unlock();
                continuation.resume(); // Never hold the mutex across a resume.
                lock.lock();
            }
            continue;
        }

        if (timers_.empty()) {
            cv_.wait(lock); // Nothing pending: no polling, no wake-ups.
            continue;
        }

        // Copy the deadline before releasing the lock: another thread may abandon it while the
        // thread waits, erasing the map entry the wait_until reference pointed at.
        const auto next_deadline = timers_.begin()->first.first;
        if (next_deadline > std::chrono::steady_clock::now()) {
            // Sleep exactly until the earliest deadline; schedule() and
            // requestStop() notify when the queue changes.
            cv_.wait_until(lock, next_deadline);
            continue;
        }

        // The earliest deadline is due (or its owner is gone). Pop one node per
        // lock and resume it outside, so a resumed coroutine that abandons a
        // sibling can claim that sibling before this loop reaches it.
        auto it   = timers_.begin();
        auto node = it->second.lock();
        timers_.erase(it);

        std::coroutine_handle<> continuation{};
        if (node) {
            node->in_timers = false;
            if (!node->settled) {
                node->settled = true;
                continuation  = node->continuation;
            }
        }

        if (continuation) {
            lock.unlock();
            continuation.resume(); // Never hold the mutex across a resume.
            lock.lock();
        }
    }
}

} // namespace detail

VN_ASYNC_NS_END
