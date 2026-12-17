#pragma once

#include "async_global.hpp"

#include <type_traits>
#include <utility>

#include "Task.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief Maps a task's result with a synchronous function.
 *
 * The functor map of a task - the counterpart of C++23's `std::optional::transform`
 * (Rust's `FutureExt::map`): runs the task, feeds its result to f, and yields f's
 * return value. andThen() is the sibling that maps to another task instead of a value.
 *
 * @tparam T Result type of the task.
 * @tparam F Mapping function; f(taskResult) or f() for a void task.
 * @param task Task to run.
 * @param f Function applied to the result.
 * @return A task yielding f's return value.
 */
template <typename T, typename F>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<std::invoke_result_t<F, T>> transform(Task<T> task, F f)
{
    co_return f(co_await std::move(task));
}

/**
 * @brief Maps a void task's completion with a synchronous function.
 *
 * @tparam F Mapping function taking no arguments.
 * @param task Void task to run.
 * @param f Function called after the task completes.
 * @return A task yielding f's return value.
 */
template <typename F>
[[nodiscard]]
Task<std::invoke_result_t<F>> transform(Task<void> task, F f)
{
    co_await std::move(task);
    co_return f();
}

VN_ASYNC_NS_END
