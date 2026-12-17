#pragma once

#include "async_global.hpp"

#include <optional>
#include <stop_token>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/CancellationToken.hpp>

#include "Cancellation.hpp"
#include "Task.hpp"
#include "detail/Composition.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief Options shared by whenAll(), whenAny() and withTimeout().
 *
 * @details
 * - `policy` left unset selects the combinator's own default: StopAndWait for whenAll(),
 *   Destroy for whenAny() and withTimeout(). Set it to choose explicitly.
 * - `token` is the cancellation token checked before any child starts and observed while the
 *   composition runs; an empty token means no cancellation.
 */
struct CompositionOptions {
    /// Cancellation token for the composition; empty means no cancellation.
    CancellationToken token{};
    /// What to do with children the composition is done with; nullopt keeps the combinator's default.
    std::optional<CancelPolicy> policy{};
};

/**
 * @brief Awaits all tasks concurrently; completes when every task finishes.
 *
 * Every task is started immediately and handed the composition's environment token. If a task
 * throws, the first exception observed by completion order is rethrown after every task has
 * finished, and the survivors are asked to stop first (the default policy, StopAndWait). If the
 * token is already cancelled, TaskCancelledException is thrown without starting any task;
 * cancellation while waiting asks the children to stop and then waits for them, and the exception
 * is thrown once the last of them has reported. CancelPolicy::Destroy restores the older behaviour
 * of abandoning the unfinished children instead of waiting for them. Structured concurrency: the
 * children are owned by the composition, so destroying the returned task also destroys them. The
 * container is consumed.
 *
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when every input task completes.
 */
[[nodiscard]]
inline Task<void> whenAll(std::vector<AnyTask> tasks)
{
    // Forwarded, not wrapped in another coroutine: the driver is already lazy and
    // owns the children, so an extra frame would buy nothing.
    return detail::whenDriver(detail::WhenMode::All, std::move(tasks), CancellationToken{}, CancelPolicy::StopAndWait);
}

/**
 * @brief Awaits all tasks concurrently with explicit options.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::StopAndWait when unset.
 * - Every task is started immediately and handed the composition's environment token.
 *
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when every input task completes.
 */
[[nodiscard]]
inline Task<void> whenAll(CompositionOptions options, std::vector<AnyTask> tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::StopAndWait);
    return detail::whenDriver(detail::WhenMode::All, std::move(tasks), std::move(options.token), policy);
}

/**
 * @brief Awaits until the first task completes.
 *
 * Every task is started immediately and handed the composition's environment token. The returned
 * task completes as soon as one task finishes; under the default policy the remaining tasks are
 * then destroyed together with the composition (structured concurrency), and CancelPolicy::
 * StopAndWait asks them to stop and waits for them instead. If the first task to finish threw,
 * that exception is rethrown. If the token is already cancelled, TaskCancelledException is thrown
 * without starting any task; cancellation while waiting destroys the children (or, under
 * StopAndWait, asks them to stop and waits). The container is consumed.
 *
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when the first input task completes.
 */
[[nodiscard]]
inline Task<void> whenAny(std::vector<AnyTask> tasks)
{
    return detail::whenDriver(detail::WhenMode::Any, std::move(tasks), CancellationToken{}, CancelPolicy::Destroy);
}

/**
 * @brief Awaits until the first task completes, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::Destroy when unset.
 * - Every task is started immediately and handed the composition's environment token.
 *
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when the first input task completes.
 */
[[nodiscard]]
inline Task<void> whenAny(CompositionOptions options, std::vector<AnyTask> tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::Destroy);
    return detail::whenDriver(detail::WhenMode::Any, std::move(tasks), std::move(options.token), policy);
}

/**
 * @brief Awaits heterogeneous tasks concurrently and returns all results.
 *
 * Equivalent to whenAll(std::vector<AnyTask>) but preserves each result. The
 * returned task produces a std::tuple holding every result in argument order, and every task is
 * handed the composition's environment token. If a task throws, the first exception observed by
 * completion order is rethrown after every task has finished, the survivors having been asked to
 * stop first (the default policy, StopAndWait); CancelPolicy::Destroy abandons them instead. If
 * the token is already cancelled, TaskCancelledException is thrown without starting any task.
 * Structured concurrency: children are owned by the composition. Tasks must be non-void; when
 * every task is a Task<void> the void overload below is selected instead.
 *
 * @tparam Ts Result types of the tasks.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task producing the tuple of all results.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::conjunction_v<std::negation<std::is_void<Ts>>...>)
[[nodiscard]]
Task<detail::TupleResults<Ts...>> whenAll(Task<Ts>... tasks)
{
    return detail::whenAllDriver(CancellationToken{}, CancelPolicy::StopAndWait, std::move(tasks)...);
}

/**
 * @brief Awaits heterogeneous tasks concurrently and returns all results, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::StopAndWait when unset.
 * - `options.token` is checked before any task starts and observed while the composition runs.
 *
 * @tparam Ts Result types of the tasks.
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task producing the tuple of all results.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::conjunction_v<std::negation<std::is_void<Ts>>...>)
[[nodiscard]]
Task<detail::TupleResults<Ts...>> whenAll(CompositionOptions options, Task<Ts>... tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::StopAndWait);
    return detail::whenAllDriver(std::move(options.token), policy, std::move(tasks)...);
}

/**
 * @brief Awaits void tasks concurrently; variadic form.
 *
 * The void counterpart of the tuple form above and the direct form of
 * whenAll(std::vector<AnyTask>): pass Task<void> values without building a container. Semantics
 * match the container form - every task is started and handed the composition's environment token,
 * the first failure by completion order is rethrown after every task has finished (the survivors
 * having been asked to stop), and an already-cancelled token throws without starting any task.
 *
 * @tparam Ts Task types; every one of them must be void.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task completing when every input task completes.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::is_void_v<Ts> && ...)
[[nodiscard]]
Task<void> whenAll(Task<Ts>... tasks)
{
    return detail::whenDriver(detail::WhenMode::All, detail::toAnyTasks(std::move(tasks)...), CancellationToken{}, CancelPolicy::StopAndWait);
}

/**
 * @brief Awaits void tasks concurrently with explicit options; variadic form.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::StopAndWait when unset.
 *
 * @tparam Ts Task types; every one of them must be void.
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task completing when every input task completes.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::is_void_v<Ts> && ...)
[[nodiscard]]
Task<void> whenAll(CompositionOptions options, Task<Ts>... tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::StopAndWait);
    return detail::whenDriver(detail::WhenMode::All, detail::toAnyTasks(std::move(tasks)...), std::move(options.token), policy);
}

/**
 * @brief Awaits same-typed tasks concurrently and returns all results, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::StopAndWait when unset.
 * - The returned task produces a std::vector with results in input order; every task is handed
 *   the composition's environment token.
 * - If a task throws, the first exception observed by completion order is rethrown after every
 *   task has finished, and the survivors are asked to stop first. If the token is already
 *   cancelled, TaskCancelledException is thrown without starting any task.
 *
 * @tparam T Result type of the tasks (non-void).
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task producing the vector of all results.
 */
template <typename T>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<typename detail::VectorResult<T>::type> whenAll(CompositionOptions options, std::vector<Task<T>> tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::StopAndWait);
    return detail::whenAllVectorDriver(std::move(options.token), policy, std::move(tasks));
}

/**
 * @brief Awaits same-typed tasks concurrently and returns all results.
 *
 * Equivalent to whenAll(std::vector<AnyTask>) but preserves each result, with the default
 * StopAndWait policy and no cancellation token. The container is consumed.
 *
 * @tparam T Result type of the tasks (non-void).
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task producing the vector of all results.
 */
template <typename T>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<typename detail::VectorResult<T>::type> whenAll(std::vector<Task<T>> tasks)
{
    return whenAll(CompositionOptions{}, std::move(tasks));
}

/**
 * @brief Awaits same-typed tasks and returns the first result, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::Destroy when unset.
 * - Every task is started immediately and handed the composition's environment token; the
 *   returned task completes with the result of whichever task finishes first.
 * - If the first task threw, its exception is rethrown; the losers are destroyed (or, under
 *   StopAndWait, asked to stop and waited for). If the token is already cancelled,
 *   TaskCancelledException is thrown without starting any task. The container is consumed.
 *
 * @tparam T Result type of the tasks (non-void).
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; must not be empty.
 * @return A task producing the first task's result.
 */
template <typename T>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<T> whenAny(CompositionOptions options, std::vector<Task<T>> tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::Destroy);
    return detail::whenAnyVectorDriver(std::move(options.token), policy, std::move(tasks));
}

/**
 * @brief Awaits same-typed tasks and returns the first result.
 *
 * Equivalent to whenAny(std::vector<Task<T>>) with the default Destroy policy and no cancellation
 * token. The container is consumed.
 *
 * @tparam T Result type of the tasks (non-void).
 * @param tasks Tasks to await; must not be empty.
 * @return A task producing the first task's result.
 */
template <typename T>
requires(!std::is_void_v<T>)
[[nodiscard]]
Task<T> whenAny(std::vector<Task<T>> tasks)
{
    return whenAny(CompositionOptions{}, std::move(tasks));
}

/**
 * @brief Awaits same-typed tasks and returns the first result; variadic form.
 *
 * Shorthand for whenAny(std::vector<Task<T>>): pass tasks directly without
 * building a container. All tasks must share the same non-void result type.
 * Uses the default Destroy policy and no cancellation token.
 *
 * @tparam T Result type shared by every task.
 * @tparam Ts Remaining task types (same as T).
 * @param first First task.
 * @param rest Remaining tasks.
 * @return A task producing the first task's result.
 */
template <typename T, typename... Ts>
requires(!std::is_void_v<T>) && (std::is_same_v<T, Ts> && ...)
[[nodiscard]]
Task<T> whenAny(Task<T> first, Task<Ts>... rest)
{
    std::vector<Task<T>> tasks;
    tasks.reserve(1 + sizeof...(Ts));
    tasks.push_back(std::move(first));
    (tasks.push_back(std::move(rest)), ...);
    return whenAny(CompositionOptions{}, std::move(tasks));
}

/**
 * @brief Awaits same-typed tasks and returns the first result, with explicit options; variadic form.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::Destroy when unset.
 *
 * @tparam T Result type shared by every task.
 * @tparam Ts Remaining task types (same as T).
 * @param options Cancellation token and policy overrides.
 * @param first First task.
 * @param rest Remaining tasks.
 * @return A task producing the first task's result.
 */
template <typename T, typename... Ts>
requires(!std::is_void_v<T>) && (std::is_same_v<T, Ts> && ...)
[[nodiscard]]
Task<T> whenAny(CompositionOptions options, Task<T> first, Task<Ts>... rest)
{
    std::vector<Task<T>> tasks;
    tasks.reserve(1 + sizeof...(Ts));
    tasks.push_back(std::move(first));
    (tasks.push_back(std::move(rest)), ...);
    return whenAny(std::move(options), std::move(tasks));
}

/**
 * @brief Awaits void tasks and completes with the first of them; variadic form.
 *
 * The void counterpart of the form above and the direct form of
 * whenAny(std::vector<AnyTask>): pass Task<void> values without building a
 * container. Uses the default Destroy policy and no cancellation token.
 *
 * @tparam Ts Task types; every one of them must be void.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task completing when the first input task completes.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::is_void_v<Ts> && ...)
[[nodiscard]]
Task<void> whenAny(Task<Ts>... tasks)
{
    return detail::whenDriver(detail::WhenMode::Any, detail::toAnyTasks(std::move(tasks)...), CancellationToken{}, CancelPolicy::Destroy);
}

/**
 * @brief Awaits void tasks and completes with the first of them, with explicit options; variadic form.
 *
 * @details
 * - `options.policy` defaults to CancelPolicy::Destroy when unset.
 *
 * @tparam Ts Task types; every one of them must be void.
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task completing when the first input task completes.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::is_void_v<Ts> && ...)
[[nodiscard]]
Task<void> whenAny(CompositionOptions options, Task<Ts>... tasks)
{
    const CancelPolicy policy = options.policy.value_or(CancelPolicy::Destroy);
    return detail::whenDriver(detail::WhenMode::Any, detail::toAnyTasks(std::move(tasks)...), std::move(options.token), policy);
}

VN_ASYNC_NS_END
