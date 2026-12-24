#pragma once

#include <vine/async/async_global.hpp>

#include <cassert>
#include <chrono>
#include <coroutine>
#include <exception>
#include <memory>
#include <optional>
#include <semaphore>
#include <type_traits>
#include <utility>

#include <vine/async/Concepts.hpp>

#include "TaskPromise.hpp"

VN_ASYNC_NS_BEGIN

template <StorableValue T>
class [[nodiscard]] Task;

namespace detail
{

/**
 * @brief Blocking handshake between a driven task and the thread that waits for it.
 *
 * The blocking drives (Task::result() and runToCompletion()) run the task's body on the
 * calling thread; when the body completes, its final awaiter releases the semaphore so the waiter
 * stops blocking and returns the produced result.
 */
struct WaitEvent {
    std::binary_semaphore semaphore{ 0 };

    void set() noexcept
    {
        semaphore.release();
    }

    void wait() noexcept
    {
        semaphore.acquire();
    }

    /**
     * @brief Waits for the completion signal, but no longer than timeout.
     *
     * What a waiter that has something else to do while it waits needs: it can tell "the task
     * finished" from "my slice is over" and do the other thing in between (see
     * runToCompletion(), which pumps a queue that way).
     *
     * @param timeout How long to wait at most.
     * @return true when the signal arrived, false when the timeout passed.
     */
    bool waitFor(std::chrono::microseconds timeout) noexcept
    {
        return semaphore.try_acquire_for(timeout);
    }
};

/**
 * @brief Coroutine handle type of the blocking drive: awaits a task and signals the WaitEvent.
 */
template <typename T>
class WaitTask {
  public:
    struct promise_type : detail::TaskPromiseReturn<T> {
        WaitTask get_return_object() noexcept
        {
            return WaitTask{ std::coroutine_handle<promise_type>::from_promise(*this) };
        }

        std::suspend_always initial_suspend() noexcept
        {
            return {};
        }

        struct FinalAwaiter {
            bool await_ready() const noexcept
            {
                return false;
            }

            void await_suspend(std::coroutine_handle<promise_type> h) noexcept
            {
                // Keep the event alive through set(): the waiting thread wakes inside set() and may
                // destroy this frame and its own reference before release() has returned.
                std::shared_ptr<WaitEvent> wait_event = h.promise().event;
                assert(wait_event);
                wait_event->set();
            }

            void await_resume() const noexcept
            {}
        };

        FinalAwaiter final_suspend() noexcept
        {
            return {};
        }

        void unhandled_exception() noexcept
        {
            exception = std::current_exception();
        }

        std::exception_ptr exception{};
        /// Completion signal of the blocking drive; set before the frame is first resumed.
        std::shared_ptr<WaitEvent> event{};
    };

    using handle_type = std::coroutine_handle<promise_type>;

    explicit WaitTask(handle_type h) noexcept
      : handle_(h)
    {}

    ~WaitTask()
    {
        if (handle_) {
            handle_.destroy();
        }
    }

    WaitTask(const WaitTask&)            = delete;
    WaitTask& operator=(const WaitTask&) = delete;

    WaitTask(WaitTask&& other) noexcept
      : handle_(std::exchange(other.handle_, {}))
    {}

    WaitTask& operator=(WaitTask&&) = delete;

    /**
     * @brief Stores the completion event and starts the wrapped task.
     *
     * @param event Completion signal kept alive by the promise frame.
     */
    void start(const std::shared_ptr<WaitEvent>& event) noexcept
    {
        handle_.promise().event = event;
        handle_.resume();
    }

    /**
     * @brief Returns the promise so the drive can read the wrapped task's outcome.
     *
     * @return The promise living in the coroutine frame.
     */
    promise_type& promise() noexcept
    {
        return handle_.promise();
    }

  private:
    handle_type handle_;
};

/**
 * @brief Coroutine body that awaits a task and notifies the waiter.
 *
 * The blocking drive resumes this coroutine on the calling thread; when the wrapped task has
 * produced its result, its final awaiter signals the WaitEvent so the waiter unblocks and
 * returns the value. The task is taken by value because a coroutine copies only by-value
 * parameters into its frame; an rvalue-reference parameter would store a reference to the
 * caller's Task object instead.
 */
template <typename T>
WaitTask<T> makeWaitTask(Task<T> task)
{
    if constexpr (std::is_void_v<T>) {
        co_await std::move(task);
        co_return;
    }
    else {
        co_return co_await std::move(task);
    }
}

/**
 * @brief Drives a task to completion on the calling thread and returns its result.
 *
 * @details
 * - The one blocking drive behind Task::result() and runToCompletion(): both start the body
 *   on the calling thread, wait for its completion signal and unwrap the result or rethrow the
 *   recorded exception. They differ only in how they wait, which is the `wait` callback.
 *
 * @tparam T Result type of the task.
 * @tparam Wait Callable taking the WaitEvent and returning once the task has completed.
 * @param task Task to run to completion; must be non-empty.
 * @param wait Completion wait: blocks on the event, optionally pumping in between.
 * @return The task's result.
 */
template <typename T, typename Wait>
T driveBlocking(Task<T>&& task, Wait&& wait)
{
    auto event  = std::make_shared<WaitEvent>();
    auto driver = makeWaitTask(std::move(task));
    driver.start(event);
    wait(*event);

    auto& promise = driver.promise();
    if (promise.exception) {
        std::rethrow_exception(std::move(promise.exception));
    }

    if constexpr (!std::is_void_v<T>) {
        return std::move(promise.value).value();
    }
}

} // namespace detail

VN_ASYNC_NS_END
