#pragma once

#include "async_global.hpp"

#include <optional>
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
    std::optional<CompositionPolicy> policy{};
};

/**
 * @brief Awaits all tasks concurrently with explicit options.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::StopAndWait when unset.
 * - Every task is started immediately and handed the composition's environment token.
 * - The driver is already lazy and owns the children, so this returns its task directly: no
 *   forwarding coroutine frame is created.
 *
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when every input task completes.
 */
[[nodiscard]]
inline Task<void> whenAll(CompositionOptions options, std::vector<Task<void>> tasks)
{
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::StopAndWait);
    return detail::whenVoidDriver(detail::WhenMode::All, std::move(tasks), std::move(options.token), policy);
}

/**
 * @brief Awaits all tasks concurrently; completes when every task finishes.
 *
 * Equivalent to `whenAll(CompositionOptions{}, tasks)`: the default StopAndWait policy and no
 * cancellation token. Every task is started immediately and handed the composition's environment
 * token; the first failure is rethrown after every task has finished, and the survivors are asked
 * to stop first. The children are owned by the composition, and the container is consumed.
 *
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when every input task completes.
 */
[[nodiscard]]
inline Task<void> whenAll(std::vector<Task<void>> tasks)
{
    return whenAll(CompositionOptions{}, std::move(tasks));
}

/**
 * @brief Awaits until the first task completes, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::Destroy when unset.
 * - Every task is started immediately and handed the composition's environment token.
 * - The driver is already lazy and owns the children, so this returns its task directly: no
 *   forwarding coroutine frame is created.
 *
 * @param options Cancellation token and policy overrides.
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when the first input task completes.
 */
[[nodiscard]]
inline Task<void> whenAny(CompositionOptions options, std::vector<Task<void>> tasks)
{
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::Destroy);
    return detail::whenVoidDriver(detail::WhenMode::Any, std::move(tasks), std::move(options.token), policy);
}

/**
 * @brief Awaits until the first task completes.
 *
 * Equivalent to `whenAny(CompositionOptions{}, tasks)`: the default Destroy policy and no
 * cancellation token. Every task is started immediately and handed the composition's environment
 * token; the returned task completes as soon as one task finishes, and the remaining tasks are
 * then destroyed together with the composition. The container is consumed.
 *
 * @param tasks Tasks to await; each element must be non-empty.
 * @return A task that completes when the first input task completes.
 */
[[nodiscard]]
inline Task<void> whenAny(std::vector<Task<void>> tasks)
{
    return whenAny(CompositionOptions{}, std::move(tasks));
}

/**
 * @brief Awaits heterogeneous tasks concurrently and returns all results, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::StopAndWait when unset.
 * - `options.token` is checked before any task starts and observed while the composition runs.
 * - The returned task produces a std::tuple holding every result in argument order.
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
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::StopAndWait);
    return detail::whenAllTupleDriver(std::move(options.token), policy, std::move(tasks)...);
}

/**
 * @brief Awaits heterogeneous tasks concurrently and returns all results.
 *
 * Equivalent to `whenAll(CompositionOptions{}, tasks)`: the default StopAndWait policy and no
 * cancellation token. The returned task produces a std::tuple holding every result in argument
 * order; every task is handed the composition's environment token, the first failure is rethrown
 * after every task has finished, and the children are owned by the composition. Tasks must be
 * non-void; when every task is a Task<void> the void overload below is selected instead.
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
    return whenAll(CompositionOptions{}, std::move(tasks)...);
}

/**
 * @brief Awaits void tasks concurrently with explicit options; variadic form.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::StopAndWait when unset.
 * - Every task is started and handed the composition's environment token; the container is not
 *   built, so this is the direct form of whenAll(CompositionOptions, std::vector<Task<void>>).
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
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::StopAndWait);
    return detail::whenVoidDriver(detail::WhenMode::All, detail::toVoidTasks(std::move(tasks)...), std::move(options.token), policy);
}

/**
 * @brief Awaits void tasks concurrently; variadic form.
 *
 * Equivalent to `whenAll(CompositionOptions{}, tasks)`: the default StopAndWait policy and no
 * cancellation token. The void counterpart of the tuple form above and the direct form of
 * whenAll(std::vector<Task<void>>): pass Task<void> values without building a container. Semantics
 * match the container form - every task is started and handed the composition's environment token,
 * the first failure by completion order is rethrown after every task has finished (the survivors
 * having been asked to stop), and the children are owned by the composition.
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
    return whenAll(CompositionOptions{}, std::move(tasks)...);
}

/**
 * @brief Awaits same-typed tasks concurrently and returns all results, with explicit options.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::StopAndWait when unset.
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
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::StopAndWait);
    return detail::whenAllVectorDriver(std::move(options.token), policy, std::move(tasks));
}

/**
 * @brief Awaits same-typed tasks concurrently and returns all results.
 *
 * Equivalent to whenAll(std::vector<Task<void>>) but preserves each result, with the default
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
 * - `options.policy` defaults to CompositionPolicy::Destroy when unset.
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
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::Destroy);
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
 * @brief Awaits same-typed tasks and returns the first result, with explicit options; variadic form.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::Destroy when unset.
 * - Shorthand for whenAny(std::vector<Task<T>>): pass tasks directly without building a container.
 *   All tasks must share the same non-void result type.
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
 * @brief Awaits same-typed tasks and returns the first result; variadic form.
 *
 * Equivalent to `whenAny(CompositionOptions{}, first, rest...)`: the default Destroy policy and
 * no cancellation token. Shorthand for whenAny(std::vector<Task<T>>): pass tasks directly
 * without building a container; all tasks must share the same non-void result type.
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
    return whenAny(CompositionOptions{}, std::move(first), std::move(rest)...);
}

/**
 * @brief Awaits void tasks and completes with the first of them, with explicit options; variadic form.
 *
 * @details
 * - `options.policy` defaults to CompositionPolicy::Destroy when unset.
 * - The void counterpart of the same-typed form above and the direct form of
 *   whenAny(CompositionOptions, std::vector<Task<void>>): pass Task<void> values without building a
 *   container.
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
    const CompositionPolicy policy = options.policy.value_or(CompositionPolicy::Destroy);
    return detail::whenVoidDriver(detail::WhenMode::Any, detail::toVoidTasks(std::move(tasks)...), std::move(options.token), policy);
}

/**
 * @brief Awaits void tasks and completes with the first of them; variadic form.
 *
 * Equivalent to `whenAny(CompositionOptions{}, tasks)`: the default Destroy policy and no
 * cancellation token. The void counterpart of the same-typed form above and the direct form of
 * whenAny(std::vector<Task<void>>): pass Task<void> values without building a container.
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
    return whenAny(CompositionOptions{}, std::move(tasks)...);
}

VN_ASYNC_NS_END
