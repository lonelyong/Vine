#pragma once

#include <vine/async/async_global.hpp>

#include <coroutine>
#include <exception>
#include <optional>
#include <utility>

#include <vine/CancellationToken.hpp>
#include <vine/async/Concepts.hpp>

VN_ASYNC_NS_BEGIN

template <StorableValue T>
class [[nodiscard]] Task;

namespace detail
{

/**
 * @brief State shared by every Task promise: continuation and exception.
 *
 * continuation links this task to the coroutine that awaits it: awaiting a
 * Task stores the waiter's handle here, symmetric-transfers into the task
 * body, and TaskFinalAwaiter resumes continuation when the task completes.
 * This forms the await chain that unwinds control back to the caller on
 * suspension.
 */
struct TaskPromiseBase {
    /// Non-owning handle of the coroutine awaiting this task; resumed on completion.
    std::coroutine_handle<> continuation{};

    /// Exception captured by unhandled_exception, rethrown from await_resume.
    std::exception_ptr exception{};
};

/**
 * @brief Promise mix-in that turns co_return into the task's result.
 *
 * Holds the result slot for non-void tasks and provides return_void for void
 * tasks, so a promise type can inherit one mix-in regardless of T. The slot is
 * read by the Task's awaiter (and by the blocking drive's helper promise) after the body
 * has finished.
 */
template <typename T>
struct TaskPromiseReturn {
    /// Result slot; empty until the body co_returns.
    std::optional<T> value{};

    void return_value(T result)
    {
        this->value.emplace(std::move(result));
    }
};

template <>
struct TaskPromiseReturn<void> {
    void return_void() noexcept
    {}
};

/**
 * @brief Awaiter for a value that is already available: it never suspends.
 *
 * The promise answers an environment request with one of these, so the body gets the data the
 * promise owns without travelling through a coroutine handle it cannot name.
 *
 * @tparam T Value type handed to the body.
 */
template <typename T>
class ValueAwaiter {
  public:
    explicit ValueAwaiter(T value) noexcept
      : value_(std::move(value))
    {}

    [[nodiscard]]
    bool await_ready() const noexcept
    {
        return true; // The value is here: no suspension, nobody to resume.
    }

    void await_suspend(std::coroutine_handle<>) const noexcept
    {} // never called

    [[nodiscard]]
    T await_resume() noexcept
    {
        return std::move(value_);
    }

  private:
    T value_;
};

/**
 * @brief Marker operand for co_await that asks the promise for its environment stop token.
 *
 * The marker carries no data: it exists so the promise's await_transform can answer the request
 * out of its own state. That is the only way a body can reach its environment - a coroutine
 * cannot name its own promise without a handle, and threading a handle through every await is
 * what the environment is there to avoid (see currentStopToken()).
 */
struct StopTokenRequest {};

/**
 * @brief Writes the environment of a task that has not started yet; see withEnvironmentToken().
 */
struct TaskEnvironment {
    /**
     * @brief Stores a stop token in a task's promise, before its body runs.
     *
     * A Task is lazy, so a task handed to withEnvironmentToken() has not executed a line yet: its
     * environment is still open, and the body will read the token on its first resume.
     *
     * @tparam T Result type of the task.
     * @param task Task to write into; must be non-empty.
     * @param token Token its body should see as its environment.
     */
    template <StorableValue T>
    static void setToken(Task<T>& task, CancellationToken token) noexcept;
};

/**
 * @brief The final suspend point's control-transfer rule: jump to the waiter.
 *
 * final_suspend() returns this awaiter, so co_await on it decides where
 * control goes after co_return. The key is await_suspend's return type - it
 * returns a std::coroutine_handle<>, which is the "transfer rule" that tells
 * the compiler "symmetric-transfer to this coroutine" (as opposed to void,
 * which just hands control back to the caller). That is exactly how "the
 *   child finishes and wakes up the parent": control jumps to continuation.
 *
 * await_ready() is always false, so the coroutine always suspends once at
 * completion and never resumes into a destroyed frame. If nobody awaited the
 * task, continuation is null and it transfers to std::noop_coroutine(); the
 * frame is then freed by handle_.destroy().
 */
template <typename Promise>
struct TaskFinalAwaiter {
    [[nodiscard]]
    bool await_ready() const noexcept
    {
        return false; // Always suspend: never resume into a destroyed frame.
    }

    /**
     * @brief The child finishes here and wakes up whoever awaited it.
     *
     * Called at co_return. It reads continuation - the parent coroutine
     * that Awaiter::await_suspend registered earlier - and symmetric-
     * transfers back to it: "I'm done, go resume the parent that is
     * waiting for my result." If nobody awaited the task, it transfers to
     * std::noop_coroutine() instead.
     */
    std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> h) noexcept
    {
        auto continuation = h.promise().continuation;
        return continuation ? continuation : std::noop_coroutine();
    }

    void await_resume() const noexcept
    {}
};

} // namespace detail

VN_ASYNC_NS_END
