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
#include "Task.hpp"
#include "detail/WaiterQueue.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

template <typename T>
class TaskCompletionSourceAwaiter;

/**
 * @brief Value slot of a TaskCompletionSource state; empty for a void source.
 */
template <typename T>
struct TaskCompletionSourceValue {
    std::optional<T> value{};
};

template <>
struct TaskCompletionSourceValue<void> {};

/**
 * @brief Shared completion state of a TaskCompletionSource.
 *
 * Lives behind a shared_ptr so a task obtained from task() keeps the state
 * alive even after the source itself is destroyed. The value is copied out for
 * a copy-constructible T, so every awaiting task receives it; a move-only T is
 * moved out once and the slot is cleared, so a second consumer reports
 * std::logic_error instead of reading a moved-from value (see TaskCompletionSource).
 */
template <typename T>
struct TaskCompletionSourceState : TaskCompletionSourceValue<T> {
    std::mutex                                  mutex;
    bool                                        completed{ false };
    std::exception_ptr                          exception{};
    WaiterQueue<TaskCompletionSourceAwaiter<T>> waiters;
};

template <typename T>
void resumeWaitersOneByOne(std::shared_ptr<TaskCompletionSourceState<T>> state) noexcept;

/**
 * @brief Awaiter that suspends until the TaskCompletionSource completes.
 *
 * Registers itself in the shared waiter list on suspension and unregisters on
 * destruction, so a completed-but-abandoned await never resumes a destroyed
 * coroutine (mirrors AsyncManualResetEvent's safety).
 */
template <typename T>
class TaskCompletionSourceAwaiter : public WaiterLink<TaskCompletionSourceAwaiter<T>> {
  public:
    /**
     * @brief Binds the awaiter to the source's shared state.
     *
     * @param state State of the source being awaited; kept alive for the duration of the await.
     */
    explicit TaskCompletionSourceAwaiter(std::shared_ptr<TaskCompletionSourceState<T>> state) noexcept
      : state_(std::move(state))
    {}

    TaskCompletionSourceAwaiter(const TaskCompletionSourceAwaiter&)            = delete;
    TaskCompletionSourceAwaiter& operator=(const TaskCompletionSourceAwaiter&) = delete;

    ~TaskCompletionSourceAwaiter() noexcept
    {
        if (queued_) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->waiters.unlink(*this);
            queued_ = false;
        }
    }

    /**
     * @brief Returns whether the source is already completed.
     *
     * @return true when the result is available without suspending.
     */
    bool await_ready() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->completed;
    }

    /**
     * @brief Parks the coroutine until the source completes.
     *
     * @details
     * - Registration is intrusive and allocates nothing, so the await has no failure mode.
     *
     * @param h Coroutine to park.
     * @return false to resume inline when the source completed concurrently.
     */
    bool await_suspend(std::coroutine_handle<> h) noexcept
    {
        handle_ = h;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->completed) {
            handle_ = {};
            return false; // Already completed; do not suspend.
        }
        queued_ = true;
        state_->waiters.pushBack(*this);
        return true;
    }

    /**
     * @brief Yields the completed value or rethrows the recorded exception.
     *
     * @details
     * - A copy-constructible T is copied out, so several tasks from one source each get the whole
     *   value and concurrent awaits read the shared state without mutating it.
     * - A move-only T is moved out once under the state lock and the slot is cleared; a second
     *   consumer is a contract violation and throws std::logic_error rather than yielding a
     *   moved-from value. The lock also serialises concurrent ready tasks consuming the one value.
     *
     * @return The value of co_await (or void for a void source).
     * @throws std::logic_error when a move-only result was already consumed by another task.
     */
    T await_resume()
    {
        // The wait has ended (the completing thread popped the registration before resuming),
        // so the destructor has nothing left to withdraw.
        handle_ = {};
        queued_ = false;

        if (state_->exception) {
            std::rethrow_exception(state_->exception);
        }
        if constexpr (!std::is_void_v<T>) {
            if constexpr (std::is_copy_constructible_v<T>) {
                return *state_->value;
            }
            else {
                std::lock_guard<std::mutex> lock(state_->mutex);
                if (!state_->value) {
                    throw std::logic_error("async::TaskCompletionSource: move-only result already consumed");
                }
                try {
                    T value = std::move(*state_->value);
                    state_->value.reset();
                    return value;
                }
                catch (...) {
                    state_->value.reset(); // A failed move still consumes the single slot.
                    throw;
                }
            }
        }
    }

  private:
    friend void resumeWaitersOneByOne<T>(std::shared_ptr<TaskCompletionSourceState<T>> state) noexcept;

    std::shared_ptr<TaskCompletionSourceState<T>> state_;
    std::coroutine_handle<>                       handle_{};

    /// true while this awaiter is linked into the state's waiter queue.
    bool queued_{ false };
};

/**
 * @brief Resumes every registered waiter, popping one per lock.
 *
 * @details
 * - Waiters are popped from the shared queue and resumed one at a time, never holding a handle
 *   across a resume: a resumed waiter whose completion destroys a still-suspended sibling (e.g.
 *   a whenAny winner) unregisters it from the shared queue, so the next iteration simply does not
 *   find it.
 * - The state is taken **by value**, not by reference into the caller: the resumed waiter may well
 *   be the object that destroys the source, and the loop needs the mutex after the resume returns.
 *   The caller passes its member, one reference count covers the whole loop, and the source is then
 *   free to die inside it.
 *
 * @param state State to drain; the caller's reference may go away during the loop.
 */
template <typename T>
void resumeWaitersOneByOne(std::shared_ptr<TaskCompletionSourceState<T>> state) noexcept
{
    for (;;) {
        std::coroutine_handle<> h;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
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
 * @brief Publishes a value and resumes waiters; false when the source was already completed.
 *
 * @tparam T Result type of the source.
 * @param state Shared state to complete.
 * @param value Value delivered to every awaiting task; moved from.
 * @return true when this call completed the source.
 */
template <typename T>
[[nodiscard]] bool completeWithValue(const std::shared_ptr<TaskCompletionSourceState<T>>& state, T&& value)
{
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->completed) {
            return false;
        }
        state->value.emplace(std::move(value));
        state->completed = true;
    }
    resumeWaitersOneByOne(state);
    return true;
}

/**
 * @brief Publishes an exception and resumes waiters; false when the source was already completed.
 *
 * @tparam T Result type of the source.
 * @param state Shared state to complete.
 * @param exception Exception to rethrow from every awaiting task; must not be null.
 * @return true when this call completed the source.
 * @throws std::invalid_argument when exception is null.
 */
template <typename T>
[[nodiscard]] bool completeWithException(const std::shared_ptr<TaskCompletionSourceState<T>>& state, std::exception_ptr exception)
{
    if (!exception) {
        throw std::invalid_argument("async::TaskCompletionSource: null exception");
    }
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->completed) {
            return false;
        }
        state->exception = std::move(exception);
        state->completed = true;
    }
    resumeWaitersOneByOne(state);
    return true;
}

/**
 * @brief Publishes completion without a value (void source); false when already completed.
 *
 * @tparam T Result type of the source state.
 * @param state Shared state to complete.
 * @return true when this call completed the source.
 */
template <typename T>
[[nodiscard]] bool completeWithoutValue(const std::shared_ptr<TaskCompletionSourceState<T>>& state)
{
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->completed) {
            return false;
        }
        state->completed = true;
    }
    resumeWaitersOneByOne(state);
    return true;
}

/**
 * @brief Drives task() with the shared state already copied into the coroutine frame.
 *
 * The public member is a plain forwarder: its state copy happens at call time, before the task
 * is returned, so destroying the TaskCompletionSource before the task is awaited is safe.
 *
 * @tparam T Result type; void for a result-less source.
 * @param state Shared state the task awaits; kept alive by the frame.
 * @return A task yielding the source's value or rethrowing its exception.
 */
template <typename T>
inline Task<T> taskOnState(std::shared_ptr<TaskCompletionSourceState<T>> state)
{
    if constexpr (std::is_void_v<T>) {
        co_await TaskCompletionSourceAwaiter<T>{ std::move(state) };
        co_return;
    }
    else {
        co_return co_await TaskCompletionSourceAwaiter<T>{ std::move(state) };
    }
}

/**
 * @brief Completion surface every TaskCompletionSource carries, independent of its result type.
 *
 * @details
 * - The void and non-void facades only add the value-specific setResult()/trySetResult(); the
 *   state, the exception setters and task() live here once.
 *
 * @tparam T Result type; void for a result-less source.
 */
template <typename T>
class TaskCompletionSourceBase {
  public:
    /**
     * @brief Returns whether the source has been completed.
     *
     * @return true if a result or exception was set.
     */
    bool isCompleted() const
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->completed;
    }

    /**
     * @brief Completes the source with a failure.
     *
     * @param exception Exception to rethrow from every awaiting task.
     * @throws std::invalid_argument when exception is null.
     */
    void setException(std::exception_ptr exception)
    {
        if (!completeWithException(state_, std::move(exception))) {
            throw std::logic_error("async::TaskCompletionSource: already completed");
        }
    }

    /**
     * @brief Completes the source with a failure.
     *
     * @tparam E Exception type.
     * @param exception Exception object to copy into the source.
     */
    template <typename E>
    void setException(const E& exception)
    {
        setException(std::make_exception_ptr(exception));
    }

    /**
     * @brief Completes the source with a failure unless already completed.
     *
     * @details
     * - false means only that the source was already completed; a null exception is rejected
     *   with std::invalid_argument exactly like setException(), not reported as "already done".
     *
     * @param exception Exception to rethrow from every awaiting task.
     * @return true if this call completed the source; false if it already was.
     * @throws std::invalid_argument when exception is null.
     */
    [[nodiscard]]
    bool trySetException(std::exception_ptr exception)
    {
        return completeWithException(state_, std::move(exception));
    }

    /**
     * @brief Completes the source with a failure unless already completed.
     *
     * @tparam E Exception type.
     * @param exception Exception object to copy into the source.
     * @return true if this call completed the source.
     */
    template <typename E>
    [[nodiscard]]
    bool trySetException(const E& exception)
    {
        return trySetException(std::make_exception_ptr(exception));
    }

    /**
     * @brief Returns a task that completes when the source completes.
     *
     * Multiple calls return independent tasks; all of them complete when the
     * source is completed, and each copy-constructible value is delivered as its
     * own copy. A move-only value can be consumed by one task only; awaiting a
     * second task throws std::logic_error. The returned task keeps
     * the shared state alive, so the source may be destroyed before the task is awaited.
     *
     * @return A task yielding the source's value or rethrowing its exception.
     */
    [[nodiscard]]
    Task<T> task()
    {
        return taskOnState<T>(state_);
    }

  protected:
    TaskCompletionSourceBase()
      : state_(std::make_shared<TaskCompletionSourceState<T>>())
    {}

    std::shared_ptr<TaskCompletionSourceState<T>> state_;
};

} // namespace detail

/**
 * @brief Manually-completed task; the bridge to callback-driven APIs.
 *
 * A TaskCompletionSource lets non-coroutine code complete a Task: keep the
 * returned task() somewhere, then call setResult()/setException() from a
 * callback, an event handler, a worker thread, or a third-party async API.
 * The source may complete before the task is awaited, in which case awaiting
 * it yields the value immediately. Multiple tasks can be obtained from one
 * source and all complete together.
 *
 * Result delivery: a copy-constructible T is delivered to every task as its own copy, so several
 * tasks (and concurrent awaits of them) all observe the whole value. A move-only T can only be
 * moved out once, so such a source supports a single consumer - await one task, or wrap the value
 * in a shared handle. Awaiting a second task throws std::logic_error instead of yielding a
 * moved-from value.
 *
 * setResult()/setException() throw std::logic_error on double completion;
 * trySetResult()/trySetException() return false instead. A null exception
 * pointer is rejected by both with std::invalid_argument, so false means only
 * "already completed". setException() takes either a std::exception_ptr or any
 * exception object.
 *
 * @tparam T Result type; void for a result-less source; must satisfy StorableValue.
 *
 * Threading: the internal state is mutex-guarded, so a completion may arrive from any thread - a
 * callback, an event handler, a worker - and concurrent awaits are supported. Waiters are
 * resumed on the thread that completes the source; the completing call holds its own reference to
 * the shared state, so a waiter that closes its source from inside the resume is supported rather
 * than merely forbidden (`resumeWaitersOneByOne` takes the state by value).
 */
template <StorableValue T>
class TaskCompletionSource : public detail::TaskCompletionSourceBase<T> {
  public:
    TaskCompletionSource() = default;

    TaskCompletionSource(const TaskCompletionSource&)            = delete;
    TaskCompletionSource& operator=(const TaskCompletionSource&) = delete;

    /**
     * @brief Completes the source with a value.
     *
     * @param value Result delivered to every awaiting task.
     */
    void setResult(T value)
    {
        if (!detail::completeWithValue(this->state_, std::move(value))) {
            throw std::logic_error("async::TaskCompletionSource: already completed");
        }
    }

    /**
     * @brief Completes the source unless it is already completed.
     *
     * @param value Result delivered to every awaiting task.
     * @return true if this call completed the source.
     */
    [[nodiscard]]
    bool trySetResult(T value)
    {
        return detail::completeWithValue(this->state_, std::move(value));
    }
};

/**
 * @brief TaskCompletionSource specialization for void results.
 */
template <>
class TaskCompletionSource<void> : public detail::TaskCompletionSourceBase<void> {
  public:
    TaskCompletionSource() = default;

    TaskCompletionSource(const TaskCompletionSource&)            = delete;
    TaskCompletionSource& operator=(const TaskCompletionSource&) = delete;

    /**
     * @brief Completes the source.
     */
    void setResult()
    {
        if (!detail::completeWithoutValue(this->state_)) {
            throw std::logic_error("async::TaskCompletionSource: already completed");
        }
    }

    /**
     * @brief Completes the source unless it is already completed.
     *
     * @return true if this call completed the source.
     */
    [[nodiscard]]
    bool trySetResult()
    {
        return detail::completeWithoutValue(this->state_);
    }
};

VN_ASYNC_NS_END
