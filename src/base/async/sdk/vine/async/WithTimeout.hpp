#pragma once

#include "async_global.hpp"

#include <chrono>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/Exception.hpp>
#include <vine/String.hpp>

#include "Cancellation.hpp"
#include "Sleep.hpp"
#include "StopToken.hpp"
#include "Task.hpp"
#include "When.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief Exception thrown when a task does not complete in time.
 *
 * Derives from vn::Exception with code Exception::TIMEOUT.
 */
class TimeoutException : public vn::Exception {
  public:
    TimeoutException()
      : vn::Exception(vn::Exception::Code::TIMEOUT, String(u8"operation timed out"))
    {}
};

namespace detail
{

/**
 * @brief Throws the timeout exception, naming the coroutine's result type on the way out.
 *
 * @details
 * - The throw is unconditional; the return type only gives a non-void coroutine a co_return
 *   expression the compiler sees cannot fall through (and [[noreturn]] covers the void case).
 *
 * @tparam T Result type the coroutine's promise expects; void for a void task.
 * @return Never returns; always throws TimeoutException.
 */
template <typename T>
[[noreturn]] T throwTimeoutValue()
{
    throw TimeoutException{};
}

/**
 * @brief A task that "wins" the timeout race by throwing TimeoutException.
 *
 * Sleeps on this task's own environment token, so a StopAndWait composition that asks its
 * children to stop retires the timer at once instead of waiting out the deadline.
 */
template <typename T>
[[nodiscard]]
Task<T> timeoutTask(std::chrono::milliseconds timeout)
{
    co_await sleepFor(timeout, co_await currentStopToken());
    if constexpr (std::is_void_v<T>) {
        throwTimeoutValue<void>();
    }
    else {
        co_return throwTimeoutValue<T>();
    }
}

} // namespace detail

/**
 * @brief Runs a task under explicit composition options, failing with TimeoutException if it exceeds a duration.
 *
 * Races the task against a timer; if the timer wins, the still-running task is
 * destroyed (cooperative cancellation via structured concurrency) and
 * TimeoutException is thrown. If the task wins, its result or exception is
 * returned unchanged. The token cancels the race (checked before any child
 * starts; while the race runs it asks the composition to stop).
 * CancelPolicy::StopAndWait makes the race's loser be asked to stop and waited
 * for instead of destroyed - a task that ignores its environment token would
 * then hold the composition until it finishes on its own, while the internal
 * timer retires at once when the task wins.
 *
 * @tparam T Result type of the task (non-void).
 * @param options Cancellation token and policy overrides; the policy defaults to Destroy.
 * @param task Task to run.
 * @param timeout Maximum duration allowed.
 * @return A task yielding the result or throwing TimeoutException.
 */
template <typename T>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<T> withTimeout(CompositionOptions options, Task<T> task, std::chrono::milliseconds timeout)
{
    std::vector<Task<T>> race;
    race.push_back(std::move(task));
    race.push_back(detail::timeoutTask<T>(timeout));
    return whenAny(std::move(options), std::move(race));
}

/**
 * @brief Runs a void task under explicit composition options, failing with TimeoutException if it exceeds a duration.
 *
 * The void counterpart of the options form above; see it for what the policy does.
 *
 * @param options Cancellation token and policy overrides; the policy defaults to Destroy.
 * @param task Void task to run.
 * @param timeout Maximum duration allowed.
 * @return A task completing on success or throwing TimeoutException.
 */
[[nodiscard]]
inline Task<void> withTimeout(CompositionOptions options, Task<void> task, std::chrono::milliseconds timeout)
{
    // Races the task against timeoutTask<void>, which throws TimeoutException
    // when the timer fires. If the task finishes first, whenAny destroys the
    // still-running timer (or asks it to stop under StopAndWait); if the timer
    // wins, its exception propagates through whenAny. No coroutine lambda is
    // used here so the timer task is unaffected by compiler coroutine-lambda
    // capture bugs.
    std::vector<AnyTask> race;
    race.push_back(std::move(task));
    race.push_back(detail::timeoutTask<void>(timeout));
    return whenAny(std::move(options), std::move(race));
}

/**
 * @brief Runs a task, failing with TimeoutException if it exceeds a duration.
 *
 * Races the task against a timer; if the timer wins, the still-running task is
 * destroyed (cooperative cancellation via structured concurrency) and
 * TimeoutException is thrown. If the task wins, its result or exception is
 * returned unchanged. This overload states no options: the race runs without a
 * cancellation token under the default Destroy policy.
 *
 * @tparam T Result type of the task (non-void).
 * @param task Task to run.
 * @param timeout Maximum duration allowed.
 * @return A task yielding the result or throwing TimeoutException.
 */
template <typename T>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<T> withTimeout(Task<T> task, std::chrono::milliseconds timeout)
{
    return withTimeout(CompositionOptions{}, std::move(task), timeout);
}

/**
 * @brief Runs a void task, failing with TimeoutException if it exceeds a duration.
 *
 * The void counterpart of the form above; see it for what the policy does.
 *
 * @param task Void task to run.
 * @param timeout Maximum duration allowed.
 * @return A task completing on success or throwing TimeoutException.
 */
[[nodiscard]]
inline Task<void> withTimeout(Task<void> task, std::chrono::milliseconds timeout)
{
    return withTimeout(CompositionOptions{}, std::move(task), timeout);
}

VN_ASYNC_NS_END
