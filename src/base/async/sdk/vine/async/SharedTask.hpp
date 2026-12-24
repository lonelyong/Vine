#pragma once

#include "async_global.hpp"

#include <coroutine>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "Concepts.hpp"
#include "DetachedTask.hpp"
#include "Task.hpp"
#include "detail/WaiterQueue.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

template <typename T>
class SharedTaskAwaiter;

/**
 * @brief Cached result storage; empty for a void shared task.
 */
template <typename T>
struct SharedTaskValue {
    std::optional<T> value{};
};

template <>
struct SharedTaskValue<void> {};

/**
 * @brief Shared state of a SharedTask: the source task plus the cached outcome.
 *
 * Lives behind a shared_ptr so copies of a SharedTask share one computation
 * and one cached result. The first awaiter takes ownership of the source task
 * and drives it to completion (runSharedTask); later awaiters just read the cache.
 *
 * State machine:
 *   NotStarted: source set, started == false
 *     -> first co_await claims ownership -> Running
 *   Running: started == true, source moved out
 *     -> source completes -> Completed
 *   Completed: completed == true, result or exception set; awaiters read
 *   the cache directly.
 */
template <typename T>
struct SharedTaskState {
    std::mutex                        mutex;
    std::optional<Task<T>>            source{};
    bool                              started{ false };
    bool                              completed{ false };
    SharedTaskValue<T>                result{};
    std::exception_ptr                exception{};
    WaiterQueue<SharedTaskAwaiter<T>> waiters;
};

template <typename T>
void resumeSharedWaiters(const std::shared_ptr<SharedTaskState<T>>& state);

/**
 * @brief Marks the shared task completed and resumes every registered waiter.
 *
 * Waiters are popped and resumed one at a time, never holding a handle across
 * a resume: a resumed waiter whose completion destroys a still-suspended
 * sibling (e.g. a whenAny winner destroying the losers) unregisters itself, so
 * the next iteration simply does not find it. Swapping the whole list out
 * first would resume a destroyed frame instead.
 *
 * @param state Shared state whose waiters are drained.
 */
template <typename T>
void resumeSharedWaiters(const std::shared_ptr<SharedTaskState<T>>& state)
{
    for (;;) {
        std::coroutine_handle<> h;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            // Published before the first resume: a waiter resumed below may
            // re-enter (await the SharedTask again) and must see it completed.
            state->completed = true;
            if (state->waiters.empty()) {
                break;
            }
            auto* awaiter    = state->waiters.popFront();
            awaiter->queued_ = false;
            h                = awaiter->handle_;
        }
        h.resume(); // Resume outside the lock.
    }
}

/**
 * @brief Drives a SharedTask's source task once and publishes the outcome.
 *
 * Runs as a DetachedTask so it survives its own suspensions. On completion it
 * caches the result (or exception) in the shared state and resumes every
 * waiter. The caller must not hold the state mutex when spawning this.
 */
template <typename T>
DetachedTask runSharedTask(std::shared_ptr<SharedTaskState<T>> state)
{
    Task<T> source;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        source = std::move(*state->source);
        state->source.reset();
    }

    try {
        if constexpr (std::is_void_v<T>) {
            co_await std::move(source);
        }
        else {
            T value = co_await std::move(source);
            std::lock_guard<std::mutex> lock(state->mutex);
            state->result.value.emplace(std::move(value));
        }
    }
    catch (...) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->exception = std::current_exception();
    }

    resumeSharedWaiters(state);
}

/**
 * @brief Awaiter that awaits a SharedTask; unregisters on destruction.
 */
template <typename T>
class SharedTaskAwaiter : public WaiterLink<SharedTaskAwaiter<T>> {
  public:
    explicit SharedTaskAwaiter(std::shared_ptr<SharedTaskState<T>> state) noexcept
      : state_(std::move(state))
    {}

    SharedTaskAwaiter(const SharedTaskAwaiter&)            = delete;
    SharedTaskAwaiter& operator=(const SharedTaskAwaiter&) = delete;

    ~SharedTaskAwaiter() noexcept
    {
        if (queued_) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->waiters.unlink(*this);
            queued_ = false;
        }
    }

    /**
     * @brief Returns whether the shared task is already complete.
     *
     * @return true when the result is available without suspending.
     */
    bool await_ready() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->completed;
    }

    /**
     * @brief Registers as a waiter, starting the shared computation on the first one.
     *
     * @details
     * - Registration is intrusive and allocates nothing. Starting the computation allocates the
     *   detached driver's coroutine frame; that failure escapes, and the language resumes this
     *   coroutine and rethrows at the `co_await`, so it becomes the awaiting task's error.
     *
     * @param h Coroutine to park.
     * @return false when the result is already there (the caller reads it inline).
     * @throws std::bad_alloc when the detached driver's coroutine frame cannot be allocated.
     */
    bool await_suspend(std::coroutine_handle<> h)
    {
        handle_           = h;
        bool should_start = false;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->completed) {
                handle_ = {};
                return false;
            }
            if (!state_->started) {
                state_->started = true;
                should_start    = true;
            }
        }
        if (should_start) {
            try {
                detail::runSharedTask(state_);
            }
            catch (...) {
                // Spawning the detached driver failed (its frame could not be allocated). Another
                // awaiter may have registered while this thread was starting, so publish the failure
                // to the shared state and let resumeSharedWaiters mark the task completed and wake
                // those waiters before rethrowing to the starter; resetting `started` alone would
                // leave them parked with nobody left to run the source.
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    state_->exception = std::current_exception();
                }
                handle_ = {};
                detail::resumeSharedWaiters(state_);
                throw;
            }
        }
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->completed) {
            handle_ = {};
            return false; // Completed during spawn; resume inline.
        }
        queued_ = true;
        state_->waiters.pushBack(*this);
        return true;
    }

    /**
     * @brief Yields the cached result or rethrows the recorded exception.
     *
     * @return The shared result (const reference), valid while some SharedTask for this computation
     *         is alive; void for a void task.
     */
    decltype(auto) await_resume()
    {
        // The wait has ended (the completing thread popped the registration before resuming),
        // so the destructor has nothing left to withdraw.
        handle_ = {};
        queued_ = false;

        if (state_->exception) {
            std::rethrow_exception(state_->exception);
        }
        if constexpr (!std::is_void_v<T>) {
            return std::as_const(*state_->result.value);
        }
    }

  private:
    friend void resumeSharedWaiters<T>(const std::shared_ptr<SharedTaskState<T>>& state);

    std::shared_ptr<SharedTaskState<T>> state_;
    std::coroutine_handle<>             handle_{};

    /// true while this awaiter is linked into the state's waiter queue.
    bool queued_{ false };
};

} // namespace detail

/**
 * @brief Lazy, copyable task whose result is cached and shared; C# Task-like.
 *
 * A SharedTask wraps a source Task that runs exactly once, on the first
 * co_await; every awaiter receives the same cached result (or rethrows the
 * same exception). It is copyable, so multiple places can hold and await the
 * same computation, and after completion value()/isCompleted() give non-coroutine
 * access. The value type only needs to be movable: the cached value is exposed
 * as a const reference and is never copied by the library.
 *
 * Lifecycle: awaiting coroutines unregister themselves on destruction, so an
 * abandoned await is safe; but a coroutine suspended here must not be destroyed
 * concurrently by another thread while the source is completing (see the
 * framework contract in async_global.hpp).
 *
 * The cached value is handed out as a const reference and never copied, so it stays valid while at
 * least one SharedTask for that computation is alive. Awaiting a temporary dangles the reference it
 * yields: `const T& v = co_await sharedTask(t);` outlives the temporary at the end of that
 * full-expression, while `auto v = co_await sharedTask(t);` copies safely.
 *
 * @tparam T Result type; void for a result-less shared task. Must be storable
 *           (see StorableValue).
 */
template <StorableValue T>
class SharedTask {
  public:
    using value_type = T;

    SharedTask() noexcept = default;

    SharedTask(const SharedTask&)            = default;
    SharedTask& operator=(const SharedTask&) = default;

    /**
     * @brief Returns whether the source has completed and its outcome is available.
     *
     * @return true once the cached outcome is available to co_await (and to value() for a non-void
     *         task); false before completion and for an empty task.
     */
    bool isCompleted() const noexcept
    {
        if (!state_) {
            return false;
        }
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->completed;
    }

    /**
     * @brief Returns whether the task is non-empty.
     *
     * @return true if the SharedTask was created from a source task.
     */
    explicit operator bool() const noexcept
    {
        return static_cast<bool>(state_);
    }

    /**
     * @brief Returns the cached value of a completed task; throws before completion.
     *
     * @details
     * - The name follows std::optional::value(): a read that throws when no value exists yet.
     *   The source runs on its first co_await, so a task that has never been awaited has no
     *   cached value: this reports that as std::logic_error instead of reading an empty slot.
     * - isCompleted() is the cheap question ("may I call this now"); calling it first keeps the
     *   normal path from paying for the exception.
     * - The reference points into the cached state and is valid while this SharedTask is alive;
     *   a copy of the result has to be made before the last SharedTask handle goes away.
     * - Unlike Task::result(), this only reads the cache: it never starts the source and never
     *   blocks (before completion it throws std::logic_error instead).
     * - If the source failed, its stored exception is rethrown.
     *
     * @return The shared result (const reference), valid as long as a SharedTask for this
     *         computation is alive.
     * @throws std::logic_error when the task is empty or has not completed.
     */
    decltype(auto) value() const requires(!std::is_void_v<T>)
    {
        if (!state_) {
            throw std::logic_error("async::SharedTask: accessing an empty task");
        }
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->completed) {
            throw std::logic_error("async::SharedTask: value() before completion");
        }
        if (state_->exception) {
            std::rethrow_exception(state_->exception);
        }
        return std::as_const(*state_->result.value);
    }

    /**
     * @brief Awaits the shared computation; yields the cached result.
     *
     * @details
     * - The result is a const reference into the cached state, valid only while some SharedTask for
     *   this computation is still alive. Awaiting a temporary and binding the reference -
     *   `const T& v = co_await sharedTask(t);` - leaves it dangling once that statement ends;
     *   `auto v = ...` copies, and `co_await t` on a named SharedTask is safe.
     *
     * @return An awaiter yielding the cached result.
     */
    detail::SharedTaskAwaiter<T> operator co_await() const
    {
        if (!state_) {
            throw std::logic_error("async::SharedTask: awaiting an empty task");
        }
        return detail::SharedTaskAwaiter<T>{ state_ };
    }

  private:
    template <StorableValue U>
    friend SharedTask<U> sharedTask(Task<U>);

    explicit SharedTask(std::shared_ptr<detail::SharedTaskState<T>> state) noexcept
      : state_(std::move(state))
    {}

    std::shared_ptr<detail::SharedTaskState<T>> state_;
};

/**
 * @brief Wraps a lazy task into a shared, repeatedly-awaitable task.
 *
 * The source task is moved in and runs exactly once, on the first co_await of
 * any copy of the returned SharedTask. All awaiters share the cached result.
 *
 * @tparam T Result type of the task.
 * @param task Source task; must be non-empty.
 * @return A copyable SharedTask sharing the single computation.
 */
template <StorableValue T>
[[nodiscard]]
SharedTask<T> sharedTask(Task<T> task)
{
    auto state = std::make_shared<detail::SharedTaskState<T>>();
    state->source.emplace(std::move(task));
    return SharedTask<T>{ std::move(state) };
}

VN_ASYNC_NS_END
