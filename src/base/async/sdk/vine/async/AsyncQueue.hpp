#pragma once

#include "async_global.hpp"

#include <coroutine>
#include <cstddef>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#include "Concepts.hpp"
#include "Task.hpp"
#include "detail/ResumeClaim.hpp"
#include "detail/TimerService.hpp"
#include "detail/WaiterQueue.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Which waiter list a handing-off operation wakes.
 */
enum class PeerKind
{
    Poppers, // push() handed an item over: a waiting consumer can run.
    Pushers  // pop() freed a slot: a waiting producer can run.
};

template <typename T>
class QueuePopAwaiter;

template <typename T>
class QueuePushAwaiter;

/**
 * @brief Shared state of an AsyncQueue.
 *
 * capacity == 0 means unbounded (push never suspends). poppers/pushers hold the
 * coroutines waiting for a value or for room.
 *
 * Hand-off rule: an operation that gives a peer its chance (a pop freeing a slot, a push handing
 * over an item) first suspends at WakePeerAwaiter; only then does a timer-thread action wake
 * the peer and resume the operation. Posting the wake alone is not enough - the operation would
 * still be running on its own thread when the peer completes a whenAny and its Destroy policy
 * destroys that operation (or a frame above it). Suspended first, this coroutine is destroyed at
 * a legal point instead.
 */
template <typename T>
struct AsyncQueueState {
    std::mutex                       mutex;
    std::size_t                      capacity{ 0 };
    std::deque<T>                    items;
    WaiterQueue<QueuePopAwaiter<T>>  poppers;
    WaiterQueue<QueuePushAwaiter<T>> pushers;
    bool                             closed{ false };

    /**
     * @brief Pops the first waiter of one list and clears its registration; caller must hold mutex.
     *
     * @tparam Awaiter Waiter node type of the list.
     * @param queue List to pop from.
     * @return The waiter's coroutine, or an empty handle when the list is empty.
     */
    template <typename Awaiter>
    static std::coroutine_handle<> takeFromLocked(WaiterQueue<Awaiter>& queue) noexcept
    {
        if (queue.empty()) {
            return {};
        }
        auto* awaiter    = queue.popFront();
        awaiter->queued_ = false;
        return awaiter->handle_;
    }

    /**
     * @brief Pops the first waiter of the named list and clears its registration; caller must hold mutex.
     *
     * @param kind Which waiter list to take from.
     * @return The waiter's coroutine, or an empty handle when that list is empty.
     */
    std::coroutine_handle<> takeWaiterLocked(PeerKind kind) noexcept;
};

/**
 * @brief Wakes one waiting peer, but only after this operation has suspended.
 *
 * @details
 * - The operation suspends here first. One posted action then wakes one peer on the timer thread
 *   and resumes this coroutine only if the peer did not destroy it.
 * - Why not wake from the operation itself: a resumed peer can complete a whenAny whose Destroy
 *   policy destroys this operation, or a frame above it. By the time the peer runs, this coroutine
 *   must be suspended; the peer's destruction then hits a coroutine frame that is at a suspension
 *   point, which is exactly the state Destroy requires. Posting the wake to the timer is not
 *   enough on its own - the operation would still be running on its own thread.
 * - The claim is withdrawn in the destructor, so a destroyed operation is never resumed. The posted
 *   action still wakes the peer: the slot or item it handed over must not be lost with it.
 *
 * @tparam T Element type of the queue.
 */
template <typename T>
class WakePeerAwaiter {
  public:
    /**
     * @brief Prepares the hand-off; nothing is posted until the coroutine suspends.
     *
     * @param state Queue state whose waiter list is woken.
     * @param kind Which waiter list to wake when the action runs.
     */
    WakePeerAwaiter(std::shared_ptr<AsyncQueueState<T>> state, PeerKind kind)
      : hand_off_(std::make_shared<HandOff>(std::move(state), kind))
    {}

    WakePeerAwaiter(const WakePeerAwaiter&)            = delete;
    WakePeerAwaiter& operator=(const WakePeerAwaiter&) = delete;

    ~WakePeerAwaiter() noexcept
    {
        hand_off_->claim.withdraw();
    }

    bool await_ready() const noexcept
    {
        return false;
    }

    /**
     * @brief Arms the claim and posts the hand-off, then suspends.
     *
     * @param h Coroutine to resume after the peer has had its turn.
     * @return true; the peer action always runs before this coroutine resumes.
     */
    bool await_suspend(std::coroutine_handle<> h) noexcept
    {
        hand_off_->claim.arm(h);
        TimerService::instance().postWake(hand_off_, &WakePeerAwaiter<T>::run);
        return true;
    }

    void await_resume() const noexcept
    {}

  private:
    /**
     * @brief Hand-off shared with the posted action: the queue state plus this coroutine's claim.
     */
    struct HandOff {
        /**
         * @brief Binds one hand-off to its queue state and waiter list.
         *
         * @param queue_state Queue state whose waiter list is woken.
         * @param peer_kind Which waiter list to wake when the action runs.
         */
        HandOff(std::shared_ptr<AsyncQueueState<T>> queue_state, PeerKind peer_kind) noexcept
          : state(std::move(queue_state))
          , kind(peer_kind)
        {}

        HandOff(const HandOff&)            = delete;
        HandOff& operator=(const HandOff&) = delete;

        std::shared_ptr<AsyncQueueState<T>> state;
        PeerKind                            kind;
        ResumeClaim                         claim;
    };

    /**
     * @brief Runs on the timer thread: wake one peer, then resume this operation if it is still alive.
     */
    static void run(void* p) noexcept
    {
        auto& hand_off = *static_cast<HandOff*>(p);

        std::coroutine_handle<> peer{};
        {
            std::lock_guard<std::mutex> lock(hand_off.state->mutex);
            peer = hand_off.state->takeWaiterLocked(hand_off.kind);
        }
        if (peer) {
            peer.resume(); // May destroy the suspended operation; it unregisters itself.
        }
        if (auto self = hand_off.claim.take()) {
            self.resume();
        }
    }

    std::shared_ptr<HandOff> hand_off_;
};

/**
 * @brief Posts a wake-up that resumes one waiter of the named list, on the timer thread.
 *
 * For the non-suspending operations (tryPush/tryPop/close), which cannot put themselves at a
 * suspension point first. A coroutine that may be a Destroy composition's loser should use the
 * suspending form instead, so the destruction it triggers hits a suspended frame.
 *
 * @tparam Kind Which waiter list to wake.
 * @tparam T Element type of the queue.
 * @param state Queue state; kept alive until the wake-up has run.
 */
template <PeerKind Kind, typename T>
void wakeOne(const std::shared_ptr<AsyncQueueState<T>>& state) noexcept
{
    TimerService::instance().postWake(state, [](void* p) noexcept {
        auto&                   s = *static_cast<AsyncQueueState<T>*>(p);
        std::coroutine_handle<> h{};
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            h = s.takeWaiterLocked(Kind);
        }
        if (h) {
            h.resume();
        }
    });
}

/**
 * @brief Posts a wake-up that releases every waiter, one at a time, on the timer thread.
 *
 * One action drains both lists instead of the caller looping over them: a resumed waiter whose
 * completion destroys a sibling unregisters that sibling under the lock before this loop looks at
 * the lists again. That is also why the loop runs where it does - on the timer thread, no other
 * thread is resuming waiters of this queue concurrently, so the list cannot change under a handle
 * that was already taken out.
 *
 * @param state Queue state; kept alive until the wake-up has run.
 */
template <typename T>
void wakeAll(const std::shared_ptr<AsyncQueueState<T>>& state) noexcept
{
    TimerService::instance().postWake(state, [](void* p) noexcept {
        auto& s = *static_cast<AsyncQueueState<T>*>(p);
        for (;;) {
            std::coroutine_handle<> h{};
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                h = s.takeWaiterLocked(PeerKind::Poppers);
                if (!h) {
                    h = s.takeWaiterLocked(PeerKind::Pushers);
                }
            }
            if (!h) {
                break;
            }
            h.resume();
        }
    });
}

/**
 * @brief Enqueues one value.
 *
 * @param state Queue state; its mutex must be held by the caller.
 * @param value Value to enqueue; moved into the queue.
 */
template <typename T>
void enqueueLocked(AsyncQueueState<T>& state, T&& value)
{
    state.items.push_back(std::move(value));
}

/**
 * @brief Throws the one exception a closed queue reports to both suspending operations.
 */
[[noreturn]]
inline void throwQueueClosed()
{
    throw std::runtime_error("async::AsyncQueue: closed");
}

/**
 * @brief Awaiter for AsyncQueue::pop(); unregisters on destruction.
 */
template <typename T>
class QueuePopAwaiter : public WaiterLink<QueuePopAwaiter<T>> {
  public:
    explicit QueuePopAwaiter(std::shared_ptr<AsyncQueueState<T>> state) noexcept
      : state_(std::move(state))
    {}

    QueuePopAwaiter(const QueuePopAwaiter&)            = delete;
    QueuePopAwaiter& operator=(const QueuePopAwaiter&) = delete;

    ~QueuePopAwaiter() noexcept
    {
        if (queued_) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->poppers.unlink(*this);
            queued_ = false;
        }
    }

    /**
     * @brief Returns whether a value is already available.
     *
     * @return true when pop can complete without suspending.
     */
    bool await_ready() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return !state_->items.empty() || state_->closed;
    }

    /**
     * @brief Parks this pop in the popper list.
     *
     * @details
     * - Registration is intrusive and allocates nothing.
     *
     * @param h Coroutine to park.
     * @return false when a value is already there (the caller takes it inline).
     */
    bool await_suspend(std::coroutine_handle<> h) noexcept
    {
        handle_ = h;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->items.empty() || state_->closed) {
            handle_ = {};
            return false;
        }
        queued_ = true;
        state_->poppers.pushBack(*this);
        return true;
    }

    /**
     * @brief Takes the next value, or reports that a wake-up found the queue empty again.
     *
     * @details
     * - Wakes are spurious by construction: an item can be claimed by another consumer (pop() or
     *   tryPop()) between this waiter's wake-up and this call, which is what nullopt reports.
     * - Taking an item frees a slot for a bounded queue; whether a pusher was waiting is reported
     *   through hasWaitingPeer(), and pop() hands the slot over by suspending at WakePeerAwaiter -
     *   not from here, where the peer's completion could destroy this still-running coroutine.
     *
     * @return The value, or nullopt when there was nothing to take and the caller must re-await.
     * @throws std::runtime_error when the queue is closed and empty.
     */
    std::optional<T> await_resume()
    {
        // The wait has ended (the waker popped the registration, or it never suspended), so the
        // destructor has nothing left to withdraw.
        handle_ = {};
        queued_ = false;

        bool closed = false;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (!state_->items.empty()) {
                // Construct the returned slot before removing the element from the queue, and pop only
                // on the success path (the guard's destructor runs after the return object is built):
                // a throwing move must leave the element in place, with no freed slot to hand over.
                struct CommitPop {
                    AsyncQueueState<T>& state;
                    bool&               peer_waiting;

                    ~CommitPop()
                    {
                        if (std::uncaught_exceptions() == 0) {
                            state.items.pop_front();
                            peer_waiting = !state.pushers.empty();
                        }
                    }
                } commit{ *state_, peer_waiting_ };

                return std::optional<T>{ std::in_place, std::move(state_->items.front()) };
            }
            closed = state_->closed;
        }

        if (closed) {
            throwQueueClosed();
        }
        return std::nullopt;
    }

    /**
     * @brief Reports whether taking the value freed a slot a bounded pusher was waiting for.
     *
     * @return true when the caller must wake a pusher before it finishes.
     */
    bool hasWaitingPeer() const noexcept
    {
        return peer_waiting_;
    }

  private:
    friend struct AsyncQueueState<T>;

    std::shared_ptr<AsyncQueueState<T>> state_;
    std::coroutine_handle<>             handle_{};

    /// true while this awaiter is linked into the state's popper queue.
    bool queued_{ false };

    /// true when await_resume() took an item while a bounded pusher was parked.
    bool peer_waiting_{ false };
};

/**
 * @brief Awaiter for AsyncQueue::push(); suspends only when bounded and full.
 */
template <typename T>
class QueuePushAwaiter : public WaiterLink<QueuePushAwaiter<T>> {
  public:
    /**
     * @brief Stores the value to enqueue.
     *
     * @note Not noexcept: T's move constructor may throw, and the failure belongs to the waiting
     * coroutine (its task reports it) rather than to the process. Takes the value by rvalue
     * reference so the caller's move goes straight into value_.
     */
    explicit QueuePushAwaiter(std::shared_ptr<AsyncQueueState<T>> state, T&& value)
      : state_(std::move(state))
      , value_(std::move(value))
    {}

    QueuePushAwaiter(const QueuePushAwaiter&)            = delete;
    QueuePushAwaiter& operator=(const QueuePushAwaiter&) = delete;

    ~QueuePushAwaiter() noexcept
    {
        if (queued_) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->pushers.unlink(*this);
            queued_ = false;
        }
    }

    /**
     * @brief Returns whether this push never has to wait, which only an unbounded queue does.
     *
     * A bounded queue always goes through await_suspend(): the free slot has to be claimed
     * under the same lock that enqueues, because a separate "is there room" check would let two
     * pushers both see the last slot and overfill a queue the documentation calls bounded. An
     * unbounded one has no bound to keep, so its push completes inline.
     *
     * @return true when the queue is unbounded, false otherwise.
     */
    bool await_ready() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->capacity == 0;
    }

    /**
     * @brief Enqueues under the lock, or parks this push until room appears.
     *
     * @details
     * - Registration is intrusive and allocates nothing. A failing enqueue (T's move constructor,
     *   the deque's allocation) escapes this function: the language catches a throw from
     *   `await_suspend`, resumes the coroutine and rethrows at the `co_await`, so the failure
     *   reaches the task as its error instead of terminating the process.
     * - A waiting popper is only recorded here; push() hands the item over by suspending at
     *   WakePeerAwaiter, never from this still-running frame.
     *
     * @param h Coroutine to park when the queue is full.
     * @return true to suspend; false to resume inline (enqueued, closed, or re-await).
     * @throws Whatever the enqueue itself throws.
     */
    bool await_suspend(std::coroutine_handle<> h)
    {
        handle_ = h;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->closed) {
            handle_ = {};
            return false; // await_resume() reports the closed queue.
        }
        // await_ready() returned false, so this is a bounded queue (capacity != 0).
        if (state_->items.size() < state_->capacity) {
            detail::enqueueLocked(*state_, std::move(value_));
            enqueued_     = true;
            peer_waiting_ = !state_->poppers.empty();
            handle_       = {};
            return false; // Enqueued under the lock; nothing left to wait for.
        }
        queued_ = true;
        state_->pushers.pushBack(*this);
        return true;
    }

    /**
     * @brief Reports the outcome of this attempt, or asks the caller to wait again.
     *
     * @details
     * - true means the value was enqueued (or the queue is closed, reported by throwing).
     * - false means a wake-up arrived on a bounded queue but the free slot had been claimed again
     *   in the meantime; the push re-awaits this same awaiter, which claims a slot under the lock
     *   in await_suspend().
     *
     * @return true when this push is finished, false when it has to be awaited again.
     * @throws std::runtime_error when the queue is closed.
     */
    bool await_resume()
    {
        // The wait has ended (the waker popped the registration, or it never suspended), so the
        // destructor has nothing left to withdraw.
        handle_ = {};
        queued_ = false;

        if (enqueued_) {
            return true; // Already enqueued under the lock in await_suspend().
        }

        if (state_->capacity == 0) {
            // An unbounded queue never suspends, so the value is enqueued here.
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                if (state_->closed) {
                    throwQueueClosed();
                }
                detail::enqueueLocked(*state_, std::move(value_));
                enqueued_     = true;
                peer_waiting_ = !state_->poppers.empty();
            }
            return true;
        }

        // A bounded queue that woke this push: a slot may have been claimed again, so report a
        // retry unless the queue has closed meanwhile (a retry would then rethrow the closure).
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->closed) {
                throwQueueClosed();
            }
        }
        return false;
    }

    /**
     * @brief Reports whether this push enqueued the value while a popper was waiting.
     *
     * @return true when the caller must wake a popper before it finishes.
     */
    bool hasWaitingPeer() const noexcept
    {
        return peer_waiting_;
    }

  private:
    friend struct AsyncQueueState<T>;

    std::shared_ptr<AsyncQueueState<T>> state_;
    T                                   value_;
    std::coroutine_handle<>             handle_{};

    /// true while this awaiter is linked into the state's pusher queue.
    bool queued_{ false };

    /// true once await_suspend() enqueued the value itself, so await_resume() has nothing left to do.
    bool enqueued_{ false };

    /// true when the value was enqueued while a popper was parked.
    bool peer_waiting_{ false };
};

template <typename T>
std::coroutine_handle<> AsyncQueueState<T>::takeWaiterLocked(PeerKind kind) noexcept
{
    return kind == PeerKind::Poppers ? takeFromLocked(poppers) : takeFromLocked(pushers);
}

/**
 * @brief Drives push() after the queue's shared state has been captured.
 *
 * Taking the state by value makes the returned task keep the queue's state alive even if the
 * AsyncQueue object is destroyed before or while the task is awaited.
 *
 * @tparam T Element type.
 * @param state Shared queue state kept alive by the coroutine frame.
 * @param value Value to enqueue; moved into the queue.
 * @return A task completing once the value is enqueued.
 */
template <typename T>
Task<void> pushWithState(std::shared_ptr<AsyncQueueState<T>> state, T value)
{
    // Re-awaited on a spurious wake-up (a slot that was free again was taken by another
    // pusher); the awaiter claims the slot under the lock each time.
    QueuePushAwaiter<T> awaiter{ state, std::move(value) };
    while (!co_await awaiter) {
    }
    if (awaiter.hasWaitingPeer()) {
        // Hand the item to a waiting consumer and stay suspended until it has had its turn:
        // a consumer that wins a whenAny destroys its losers, and this coroutine has to be
        // suspended - a legal destruction point - when that happens.
        co_await WakePeerAwaiter<T>{ state, PeerKind::Poppers };
    }
}

/**
 * @brief Drives pop() after the queue's shared state has been captured.
 *
 * @tparam T Element type.
 * @param state Shared queue state kept alive by the coroutine frame.
 * @return A task yielding the next value.
 */
template <typename T>
Task<T> popWithState(std::shared_ptr<AsyncQueueState<T>> state)
{
    // Re-awaited on a spurious wake-up (another consumer took the item first).
    QueuePopAwaiter<T> awaiter{ state };
    for (;;) {
        std::optional<T> value = co_await awaiter;
        if (value) {
            if (awaiter.hasWaitingPeer()) {
                // Free a bounded producer's slot and stay suspended until it has had its turn:
                // a producer that wins a whenAny destroys its losers, and this coroutine has to
                // be suspended - a legal destruction point - when that happens. A destroyed
                // pop has already taken its value; Destroy discards it with the task.
                co_await WakePeerAwaiter<T>{ state, PeerKind::Pushers };
            }
            co_return std::move(*value);
        }
    }
}

} // namespace detail

/**
 * @brief Thread-safe async producer-consumer queue.
 *
 * push() enqueues a value when the returned task runs, and pop() suspends until
 * a value is available; both are lazy tasks and must be awaited (a dropped Task
 * runs nothing). With a non-zero capacity the queue is bounded and push()
 * suspends when full until a popper frees room. close() stops further pushes;
 * pushing on a closed queue and popping from a closed, empty queue throw
 * std::runtime_error, while remaining items can still be drained. Multiple
 * producers and consumers are supported. A push()/pop() task keeps the shared
 * state alive, so the AsyncQueue object may be destroyed before it is awaited.
 *
 * A non-zero capacity is an exact bound: the room is claimed under the same lock
 * that enqueues, so concurrent pushers cannot overfill the queue.
 *
 * Wake-up timing: a push or pop that hands a peer its chance suspends first, then lets a
 * timer-thread action wake the peer and resume it. A resumed peer can complete a whenAny whose
 * Destroy policy destroys the push()/pop() that handed it the slot, and a coroutine can only be
 * destroyed safely while it is suspended. A consequence worth knowing: pop() and push() complete
 * only after the peer they freed has had its turn, and a Destroy loser may be destroyed at that
 * point instead - its value (pop) is then discarded with it. The non-suspending forms
 * (tryPush/tryPop/close) cannot put themselves at a suspension point; they only post the wake, so a
 * caller that can itself be a Destroy loser should use the suspending form.
 *
 * Failure contract: construction allocates the shared state, so it can throw
 * std::bad_alloc; push() and pop() report a throwing element move as the task's error instead of
 * terminating the process. pop() and tryPop() only require T to be move-constructible.
 *
 * @tparam T Element type; must satisfy ProducedValue (non-void storable).
 */
template <ProducedValue T>
class AsyncQueue {
  public:
    /**
     * @brief Constructs a queue.
     *
     * @note The shared state is heap-allocated, so construction can throw std::bad_alloc; it is
     * deliberately not noexcept, because terminating on a recoverable allocation failure would be
     * the wrong failure mode for a constructor.
     *
     * @param capacity Maximum queued items; 0 means unbounded.
     */
    explicit AsyncQueue(std::size_t capacity = 0)
      : state_(std::make_shared<detail::AsyncQueueState<T>>())
    {
        state_->capacity = capacity;
    }

    AsyncQueue(const AsyncQueue&)            = delete;
    AsyncQueue& operator=(const AsyncQueue&) = delete;

    /**
     * @brief Enqueues a value, suspending when a bounded queue is full.
     *
     * @param value Value to enqueue; moved into the queue.
     * @return A task completing once the value is enqueued.
     * @throws std::runtime_error when the queue is closed.
     */
    [[nodiscard]]
    Task<void> push(T value)
    {
        return detail::pushWithState(state_, std::move(value));
    }

    /**
     * @brief Enqueues without suspending when there is room.
     *
     * @param value Value to enqueue; moved into the queue.
     * @return true if enqueued, false if the queue is full or closed.
     */
    [[nodiscard]]
    bool tryPush(T value)
    {
        bool has_popper = false;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->closed) {
                return false;
            }
            if (state_->capacity != 0 && state_->items.size() >= state_->capacity) {
                return false;
            }
            state_->items.push_back(std::move(value));
            has_popper = !state_->poppers.empty();
        }
        if (has_popper) {
            detail::wakeOne<detail::PeerKind::Poppers>(state_);
        }
        return true;
    }

    /**
     * @brief Removes and returns the next value, suspending if empty.
     *
     * @return A task yielding the next value.
     * @throws std::runtime_error when the queue is closed and empty.
     */
    [[nodiscard]]
    Task<T> pop()
    {
        return detail::popWithState(state_);
    }

    /**
     * @brief Removes the next value without suspending.
     *
     * @details
     * - nullopt means nothing was taken: the queue holds no item, or it is closed and drained.
     *   A closed queue is not reported as an error here - tryPush refuses the same way.
     * - The item is returned rather than assigned into a caller-provided sink, so only T's move
     *   constructor is required, exactly as pop() does.
     * - A throwing move propagates, and the failure is never reported as nullopt: a throw from the
     *   move out of the deque leaves the (partially moved-from) element in the queue, and a throw
     *   on the way out destroys it with the returned optional - the same two cases pop() reports
     *   as the task's error (design 6.7). The difference from a bool/out-parameter form is that
     *   the failure can never be mistaken for "there was nothing to take".
     *
     * @return The item, or std::nullopt when none was available.
     */
    [[nodiscard]]
    std::optional<T> tryPop()
    {
        std::optional<T> value;
        bool             has_pusher = false;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->items.empty()) {
                return std::nullopt;
            }
            // Move-construct first, pop only after that succeeded: a throwing move leaves the
            // (already moved-from) element in the queue instead of destroying it, exactly as
            // pop() reports the same failure.
            value.emplace(std::move(state_->items.front()));
            state_->items.pop_front();
            has_pusher = !state_->pushers.empty();
        }
        if (has_pusher) {
            detail::wakeOne<detail::PeerKind::Pushers>(state_);
        }
        return value;
    }

    /**
     * @brief Closes the queue; further pushes throw, poppers drain then stop.
     *
     * Queued waiters are released by one wake-up action on the timer thread, which pops and
     * resumes them one at a time. A resumed waiter whose completion destroys a still-suspended
     * sibling unregisters it under the lock, so the action's next iteration simply does not find
     * it.
     */
    void close() noexcept
    {
        bool has_waiters = false;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->closed = true; // No new waiters register once closed.
            has_waiters    = !state_->poppers.empty() || !state_->pushers.empty();
        }
        if (has_waiters) {
            detail::wakeAll(state_);
        }
    }

    /**
     * @brief Returns whether the queue is closed.
     *
     * @return true if close() was called.
     */
    bool isClosed() const
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->closed;
    }

  private:
    std::shared_ptr<detail::AsyncQueueState<T>> state_;
};

VN_ASYNC_NS_END
