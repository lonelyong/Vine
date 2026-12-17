#pragma once

#include "async_global.hpp"

#include <stop_token>
#include <utility>

#include "Concepts.hpp"
#include "Task.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief Asks the current coroutine for its environment stop token.
 *
 * Spell it as `const std::stop_token token = co_await currentStopToken();` inside a Task body.
 * The token is the one a caller handed to withStopToken(); when nobody handed one over it is a
 * default-constructed token, so `stop_possible()` is how a body tells "I was given an
 * environment" from "I was not".
 *
 * The request is answered by the promise (Task::promise_type::await_transform) rather than by an
 * awaiter of its own: a coroutine cannot name its own promise without a handle, and passing a
 * handle through every await is exactly what an environment is for. The answer never suspends.
 *
 * Only a Task body has that hook. Awaiting this inside a DetachedTask body or a plain coroutine
 * does not compile, which is the honest answer - they have no environment to report. (The operand
 * type is a detail of how the promise recognises the request; callers never name it.)
 *
 * @return An operand for co_await that the promise turns into its environment token.
 */
[[nodiscard]]
inline detail::StopTokenRequest currentStopToken() noexcept
{
    return {};
}

/**
 * @brief Runs a task in the given environment: its body sees token as its own.
 *
 * The token is stored in the task's promise before the task starts, which a lazy Task allows:
 * calling the coroutine has not executed a line yet, so its environment is still open. Inside,
 * `co_await currentStopToken()` returns it - and that is the only way to reach it: a free
 * operation such as sleepFor() cannot look up its caller's environment, so the body reads the
 * token and passes it on (`co_await sleepFor(d, co_await currentStopToken())`).
 *
 * Nothing is inherited automatically: a task created inside another task starts with an empty
 * environment unless its creator hands one over. That is deliberate for this step - no existing
 * call site changes behaviour - and it is the point to revisit if compositions should propagate
 * their token into children by default (see .ai/backlog/async.md).
 *
 * @note Unlike withCancellation(), this does not check the token: a task handed to it still runs
 *       until it reads the token itself.
 *
 * @details
 * - Returns the task itself after writing its environment: a Task is lazy, so the promise is still
 *   open at call time and no forwarding coroutine frame is needed (the same rule the compositional
 *   forwarders follow, e.g. whenAll(std::vector<AnyTask>)).
 *
 * @tparam T Result type of the task.
 * @param token Environment the body should run in; a default token means "no environment".
 * @param task Task to run; must be non-empty and is handed over, so it must not be awaited
 *        anywhere else.
 * @return A task that completes as task does.
 */
template <StorableValue T>
[[nodiscard]]
Task<T> withStopToken(std::stop_token token, Task<T> task)
{
    detail::TaskEnvironment::setToken(task, std::move(token));
    return task;
}

VN_ASYNC_NS_END
