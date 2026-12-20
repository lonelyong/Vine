#pragma once

#include "async_global.hpp"

#include <type_traits>
#include <utility>

#include "Task.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief Chains a task to a task-returning continuation.
 *
 * The monadic bind of a task - the counterpart of C++23's `std::optional::and_then`
 * (Rust's `FutureExt::then`, which also flattens the future the continuation returns;
 * C#'s `ContinueWith` does not unwrap one): awaits task, passes its result to f, awaits
 * the task f returns, and yields that task's result. The continuation's result type is
 * read from the task it returns (`value_type`), so a function returning anything else
 * fails substitution at the call site instead of inside the coroutine body.
 *
 * @tparam T Result type of the first task (non-void).
 * @tparam F Continuation; f(taskResult) -> Task<U>.
 * @param task First task to run.
 * @param f Continuation producing the next task.
 * @return A task yielding the continuation's result.
 */
template <typename T, typename F>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<typename std::invoke_result_t<F, T>::value_type> andThen(Task<T> task, F f)
{
    co_return co_await f(co_await std::move(task));
}

/**
 * @brief Chains a void task to a task-returning continuation.
 *
 * The void counterpart of the form above: awaits the task, calls f() for its
 * completion, awaits the task f returns, and yields that task's result.
 *
 * @tparam F Continuation; f() -> Task<U>.
 * @param task Void task to run.
 * @param f Continuation producing the next task.
 * @return A task yielding the continuation's result.
 */
template <typename F>
[[nodiscard]]
Task<typename std::invoke_result_t<F>::value_type> andThen(Task<void> task, F f)
{
    co_await std::move(task);
    co_return co_await f();
}

VN_ASYNC_NS_END
