#pragma once

#include "async_global.hpp"

#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

#include <vine/CancellationToken.hpp>

#include "Cancellation.hpp"
#include "Task.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief One pending wake-up in the shared timer service.
 *
 * Owned by the awaiter; the service keeps only a weak reference, so a timer
 * can never outlive the frame waiting on it. Every flag and `id` is guarded by
 * the service mutex: `scheduled` publishes the node into the deadline queue,
 * `aborted` records a token cancellation that arrived while arming, `settled`
 * is the claim deciding who may resume the continuation, and `in_timers` /
 * `id` locate the node's map entry so `cancel()` can erase it immediately.
 */
struct TimerNode {
    std::chrono::steady_clock::time_point deadline{};
    std::coroutine_handle<>               continuation{};

    /// true once this node is in the deadline queue.
    bool scheduled{ false };

    /// true once claimed (resumed) or abandoned; never resumed after that.
    bool settled{ false };

    /// true when the token was cancelled before the node was scheduled.
    bool aborted{ false };

    /// true while the node sits in the service's early-wake queue.
    bool queued{ false };

    /// Key under which the node sits in the service's deadline map while `in_timers` is true.
    std::uint64_t id{ 0 };

    /// true while the node's entry is still in the deadline map; cancel() erases it.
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
 * @brief Process-wide timer thread shared by every sleep.
 *
 * One thread serves all pending sleeps instead of one thread per sleep, it
 * waits exactly until the earliest deadline (no polling slices), and a token
 * cancellation wakes its waiter at once - on the timer thread, never in the
 * cancelling thread's stack. The service owns no coroutine state: nodes are
 * weak references, so a node whose awaiter is gone is simply dropped - at once
 * when its awaiter cancels it, or at its deadline otherwise.
 *
 * Lifetime: the instance is intentionally never destroyed. It owns a
 * process-wide thread, and any static-destruction order would either join that
 * thread (blocking exit) or leave a pending waiter with a destroyed mutex. The
 * running worker keeps the object reachable, so it is not a reported leak.
 */
class TimerService {
  public:
    /**
     * @brief Returns the process-wide service, starting its thread on first use.
     *
     * @return The service; never null and never destroyed.
     */
    [[nodiscard]]
    static TimerService& instance() noexcept;

    /**
     * @brief Publishes a node into the deadline queue.
     *
     * @param node Node to arm; its deadline and continuation must be set.
     * @return true when the wait is live, false when the token was cancelled
     * while arming and the caller must not suspend.
     */
    bool schedule(const std::shared_ptr<TimerNode>& node);

    /**
     * @brief Asks the timer thread to resume a wait early (token cancelled).
     *
     * Only queues the request: the resume happens on the timer thread, never in
     * the caller's stack. Resuming in the cancelling thread's stack would run
     * the whole continuation inside request_stop() - re-entrant into whatever
     * the canceller holds - and it also changes the hand-off timing observable
     * to other threads (measured: it made a thread-handshake test in test_gui
     * fail 6/10 runs where the thread-based implementation failed 0/10).
     *
     * @param node Node whose token was cancelled.
     */
    void requestAbort(const std::shared_ptr<TimerNode>& node) noexcept;

    /**
     * @brief Abandons a wait without resuming it (its frame is going away) and drops its deadline entry.
     *
     * @param node Node to abandon; a no-op when it was already claimed.
     */
    void cancel(const std::shared_ptr<TimerNode>& node) noexcept;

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
     * @param action Callback invoked with owner.get() on the timer thread; null is ignored.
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

    /// Pending deadlines, earliest first, keyed by (deadline, id) so a cancelled or early-woken
    /// timer is erased at once instead of lingering in the map until its original deadline.
    std::map<std::pair<std::chrono::steady_clock::time_point, std::uint64_t>, std::weak_ptr<TimerNode>> timers_;

    /// Next timer id; guards uniqueness of the map key. Guarded by mutex_.
    std::uint64_t next_timer_id_{ 0 };

    /// Waits whose token was cancelled, to be resumed by the timer thread.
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
    if (node->aborted) {
        return false; // Cancelled while arming: never schedule a dead wait.
    }
    node->id = ++next_timer_id_;
    timers_.emplace(std::make_pair(node->deadline, node->id), node);
    node->scheduled = true;
    node->in_timers = true;
    ensureWorkerLocked();
    // The new deadline may be earlier than the one the worker waits for.
    cv_.notify_all();
    return true;
}

inline void TimerService::requestAbort(const std::shared_ptr<TimerNode>& node) noexcept
{
    {
        std::lock_guard lock(mutex_);
        if (node->settled || node->queued) {
            return;
        }
        node->aborted = true;
        if (!node->scheduled) {
            // schedule() sees `aborted` and refuses to suspend; nothing to resume.
            return;
        }
        node->queued = true;
        early_.push_back(node);
    }
    // Wake the worker: it may be waiting for a deadline far beyond this one.
    cv_.notify_all();
}

inline void TimerService::cancel(const std::shared_ptr<TimerNode>& node) noexcept
{
    std::lock_guard lock(mutex_);
    node->settled = true; // Never resumed; dropping its map entry also stops it from waiting out the deadline.
    if (node->in_timers) {
        timers_.erase(std::make_pair(node->deadline, node->id));
        node->in_timers = false;
    }
}

/**
 * @brief Wakes a waiting object on the timer thread, not on the one asking for it.
 *
 * For a caller that must wake a coroutine but may not resume it itself - a stop_callback,
 * where the resumed coroutine unwinds and destroys that callback while its own callback is
 * still running on this thread (the same-thread case the standard leaves undefined; libstdc++
 * tolerates it, libc++/MSVC are not verified). The wake-up is posted instead, so the callback
 * returns first and ~stop_callback is then the sanctioned cross-thread block - the same rule
 * requestAbort() follows for a partial sleep.
 *
 * The queue entry owns a reference to state, so a wait that has already given up (or a frame
 * that is already gone) cannot be touched by a stale wake-up: the event's set() is simply
 * sticky.
 *
 * @tparam State Type holding the AsyncEvent `done` to wake; must have such a member.
 * @param state State to wake; kept alive until the wake-up has run.
 */
template <typename State>
void deferWake(const std::shared_ptr<State>& state) noexcept
{
    TimerService::instance().postWake(state, [](void* p) noexcept { static_cast<State*>(p)->done.set(); });
}

inline void TimerService::postWake(std::shared_ptr<void> owner, WakeAction action) noexcept
{
    if (!action) {
        return;
    }
    {
        std::lock_guard lock(mutex_);
        // The queue grows by one entry per pending wake-up. Growth can fail, and a
        // stop_callback has nowhere to report that - the same exposure requestAbort()'s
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
            lock.lock();
            continue;
        }

        // 2. Cancelled waits wake next, whatever their deadline: they were
        //    queued by requestAbort() rather than by the clock.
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

        // Copy the deadline before releasing the lock: another thread may cancel it while the
        // thread waits, erasing the map entry the wait_until reference pointed at.
        const auto next_deadline = timers_.begin()->first.first;
        if (next_deadline > std::chrono::steady_clock::now()) {
            // Sleep exactly until the earliest deadline; schedule() and
            // requestAbort() notify when the queue changes.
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
        abort_.reset();
        if (scheduled_) {
            TimerService::instance().cancel(node_);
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
     * @return true to suspend; false when the token was cancelled while arming,
     * in which case the wait was never scheduled and await_resume throws.
     */
    bool await_suspend(std::coroutine_handle<> h)
    {
        node_->deadline     = std::chrono::steady_clock::now() + duration_;
        node_->continuation = h;

        if (token_.stop_possible()) {
            // May invoke the callback synchronously when the token is already
            // stopped. requestAbort() then only marks the node, so nothing is
            // resumed while we are still inside await_suspend.
            abort_.emplace(token_, AbortRequest{ node_ });
        }

        // Publish last: schedule() hands the node to the timer thread, and the
        // destructor (which may run on that thread, at the deadline) reads this
        // flag, so it has to be written before the node becomes visible.
        scheduled_ = true;
        if (!TimerService::instance().schedule(node_)) {
            scheduled_ = false; // Never published, so there is nothing to cancel.
            return false;       // Cancelled while arming: no wait, await_resume throws.
        }
        return true;
    }

    /**
     * @brief Throws when the sleep was cut short by cancellation.
     */
    void await_resume()
    {
        if (token_.stop_requested()) {
            throw TaskCancelledException{};
        }
    }

  private:
    /**
     * @brief Stop-callback body: asks the service to wake this wait early.
     */
    struct AbortRequest {
        std::shared_ptr<TimerNode> node;

        void operator()() const noexcept
        {
            TimerService::instance().requestAbort(node);
        }
    };

    /// This wait's identity in the timer service; the awaiter owns it.
    std::shared_ptr<TimerNode> node_;

    std::chrono::milliseconds duration_;
    CancellationToken         token_;

    /// Token registration; declared after node_ so it dies before it.
    std::optional<std::stop_callback<AbortRequest>> abort_;

    /// true once the node is in the deadline queue, i.e. only then is cancel() needed.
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
