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
#include <vector>

#include "Task.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Shared completion state of a TaskCompletionSource.
 *
 * Lives behind a shared_ptr so a task obtained from task() keeps the state
 * alive even after the source itself is destroyed. The value is copied out for
 * a copy-constructible T, so every awaiting task receives it; a move-only T is
 * moved out by the first awaiter, which is why such a source supports one
 * consumer (see TaskCompletionSource for the contract).
 */
template <typename T>
struct TaskCompletionSourceState {
    std::mutex                           mutex;
    bool                                 completed{ false };
    std::optional<T>                     value{};
    std::exception_ptr                   exception{};
    std::vector<std::coroutine_handle<>> waiters;
};

/**
 * @brief Shared completion state of a void TaskCompletionSource.
 */
template <>
struct TaskCompletionSourceState<void> {
    std::mutex                           mutex;
    bool                                 completed{ false };
    std::exception_ptr                   exception{};
    std::vector<std::coroutine_handle<>> waiters;
};

/**
 * @brief Awaiter that suspends until the TaskCompletionSource completes.
 *
 * Registers itself in the shared waiter list on suspension and unregisters on
 * destruction, so a completed-but-abandoned await never resumes a destroyed
 * coroutine (mirrors AsyncEvent's safety).
 */
template <typename T>
class TaskCompletionSourceAwaiter {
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
        if (handle_) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            std::erase(state_->waiters, handle_);
        }
    }

    /**
     * @brief Returns whether the source is already completed.
     *
     * @return true when the result is available without suspending.
     */
    [[nodiscard]]
    bool await_ready() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->completed;
    }

    /**
     * @brief Parks the coroutine until the source completes.
     *
     * @details
     * - Registering a waiter allocates, and that failure is not hidden here: it escapes and the language catches it,
     *   resumes this coroutine and rethrows at the `co_await`, so it becomes the awaiting task's error exactly as a
     *   failure one step earlier would (no waiter is left behind, because the coroutine was never suspended).
     *
     * @param h Coroutine to park.
     * @return false to resume inline when the source completed concurrently.
     * @throws std::bad_alloc when the waiter list cannot grow.
     */
    bool await_suspend(std::coroutine_handle<> h)
    {
        handle_ = h;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->completed) {
            handle_ = {};
            return false; // Already completed; do not suspend.
        }
        state_->waiters.push_back(h);
        return true;
    }

    /**
     * @brief Yields the completed value or rethrows the recorded exception.
     *
     * @details
     * - A copy-constructible T is copied out, so several tasks from one source each get the whole
     *   value and concurrent awaits read the shared state without mutating it.
     * - A move-only T is moved out; the source then supports one consumer, because the value can
     *   only leave the state once.
     *
     * @return The value of co_await (or void for a void source).
     */
    T await_resume()
    {
        if (state_->exception) {
            std::rethrow_exception(state_->exception);
        }
        if constexpr (!std::is_void_v<T>) {
            if constexpr (std::is_copy_constructible_v<T>) {
                return *state_->value;
            }
            else {
                return std::move(*state_->value);
            }
        }
    }

  private:
    std::shared_ptr<TaskCompletionSourceState<T>> state_;
    std::coroutine_handle<>                       handle_{};
};

/**
 * @brief Resumes every registered waiter, popping one per lock.
 *
 * @details
 * - Waiters are popped from the shared list and resumed one at a time, never holding a handle across a resume: a
 *   resumed waiter whose completion destroys a still-suspended sibling (e.g. a whenAny winner) unregisters it from the
 *   shared list, so the next iteration simply does not find it.
 * - The state is taken **by value**, not by reference into the caller: the resumed waiter may well be the object that
 *   destroys the source, and the loop needs the mutex after the resume returns. The caller passes its member, one
 *   reference count covers the whole loop, and the source is then free to die inside it.
 *
 * @param state State to drain; the caller's reference may go away during the loop.
 */
template <typename T>
inline void resumeWaitersOneByOne(std::shared_ptr<TaskCompletionSourceState<T>> state) noexcept
{
    for (;;) {
        std::coroutine_handle<> h;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->waiters.empty()) {
                break;
            }
            h = state->waiters.back();
            state->waiters.pop_back();
        }
        h.resume(); // Resume outside the lock.
    }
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
 * in a shared handle. Awaiting a second task then yields the moved-from value.
 *
 * setResult()/setException() throw std::logic_error on double completion;
 * trySetResult()/trySetException() return false instead. A null exception
 * pointer is rejected by both with std::invalid_argument, so false means only
 * "already completed". setException() takes either a std::exception_ptr or any
 * exception object.
 *
 * @tparam T Result type; void for a result-less source.
 *
 * Threading: the internal state is mutex-guarded, so a completion may arrive from any thread - a
 * callback, an event handler, a worker - and concurrent awaits are supported. Waiters are
 * resumed on the thread that completes the source; the completing call holds its own reference to
 * the shared state, so a waiter that closes its source from inside the resume is supported rather
 * than merely forbidden (`resumeWaitersOneByOne` takes the state by value).
 */
template <typename T>
class TaskCompletionSource {
  public:
    TaskCompletionSource() = default;

    TaskCompletionSource(const TaskCompletionSource&)            = delete;
    TaskCompletionSource& operator=(const TaskCompletionSource&) = delete;

    /**
     * @brief Returns whether the source has been completed.
     *
     * @return true if a result or exception was set.
     */
    [[nodiscard]]
    bool isCompleted() const
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        return impl_->completed;
    }

    /**
     * @brief Completes the source with a value.
     *
     * @param value Result delivered to every awaiting task.
     */
    void setResult(T value)
    {
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                throw std::logic_error("async::TaskCompletionSource: already completed");
            }
            impl_->value.emplace(std::move(value));
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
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
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                return false;
            }
            impl_->value.emplace(std::move(value));
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
        return true;
    }

    /**
     * @brief Completes the source with a failure.
     *
     * @param exception Exception to rethrow from every awaiting task.
     */
    void setException(std::exception_ptr exception)
    {
        if (!exception) {
            throw std::invalid_argument("async::TaskCompletionSource: null exception");
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                throw std::logic_error("async::TaskCompletionSource: already completed");
            }
            impl_->exception = std::move(exception);
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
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
        if (!exception) {
            throw std::invalid_argument("async::TaskCompletionSource: null exception");
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                return false;
            }
            impl_->exception = std::move(exception);
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
        return true;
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
     * own copy. A move-only value can be consumed by one task only. The returned task keeps
     * the shared state alive, so the source may be destroyed before the task is awaited.
     *
     * @return A task yielding the source's value or rethrowing its exception.
     */
    [[nodiscard]]
    Task<T> task()
    {
        return detail::taskOnState<T>(impl_);
    }

  private:
    std::shared_ptr<detail::TaskCompletionSourceState<T>> impl_{ std::make_shared<detail::TaskCompletionSourceState<T>>() };
};

/**
 * @brief TaskCompletionSource specialization for void results.
 */
template <>
class TaskCompletionSource<void> {
  public:
    TaskCompletionSource() = default;

    TaskCompletionSource(const TaskCompletionSource&)            = delete;
    TaskCompletionSource& operator=(const TaskCompletionSource&) = delete;

    /**
     * @brief Returns whether the source has been completed.
     *
     * @return true if a result or exception was set.
     */
    [[nodiscard]]
    bool isCompleted() const
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        return impl_->completed;
    }

    /**
     * @brief Completes the source.
     */
    void setResult()
    {
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                throw std::logic_error("async::TaskCompletionSource: already completed");
            }
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
    }

    /**
     * @brief Completes the source unless it is already completed.
     *
     * @return true if this call completed the source.
     */
    [[nodiscard]]
    bool trySetResult()
    {
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                return false;
            }
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
        return true;
    }

    /**
     * @brief Completes the source with a failure.
     *
     * @param exception Exception to rethrow from every awaiting task.
     */
    void setException(std::exception_ptr exception)
    {
        if (!exception) {
            throw std::invalid_argument("async::TaskCompletionSource: null exception");
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                throw std::logic_error("async::TaskCompletionSource: already completed");
            }
            impl_->exception = std::move(exception);
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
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
        if (!exception) {
            throw std::invalid_argument("async::TaskCompletionSource: null exception");
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            if (impl_->completed) {
                return false;
            }
            impl_->exception = std::move(exception);
            impl_->completed = true;
        }
        detail::resumeWaitersOneByOne(impl_);
        return true;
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
     * The returned task keeps the shared state alive, so the source may be destroyed before the
     * task is awaited.
     *
     * @return A task that completes when setResult() or setException() is called.
     */
    [[nodiscard]]
    Task<void> task()
    {
        return detail::taskOnState<void>(impl_);
    }

  private:
    std::shared_ptr<detail::TaskCompletionSourceState<void>> impl_{ std::make_shared<detail::TaskCompletionSourceState<void>>() };
};

VN_ASYNC_NS_END
