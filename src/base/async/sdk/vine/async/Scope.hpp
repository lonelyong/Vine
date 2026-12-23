#pragma once

#include "async_global.hpp"

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <stop_token>
#include <utility>

#include <vine/CancellationToken.hpp>

#include "AsyncManualResetEvent.hpp"
#include "Cancellation.hpp"
#include "DetachedTask.hpp"
#include "Task.hpp"
#include "detail/TimerService.hpp"

VN_ASYNC_NS_BEGIN

/**
 * @brief What Scope::join() does when its cancellation token is requested.
 *
 * @details
 * - A Scope's children are self-owned by design - spawn() starts them eagerly and they run to
 *   completion on their own - so a cancelled join() cannot free them the way a composition frees
 *   the children it owns. The policy therefore names the fate of the wait, not of the children.
 * - Abandon ends the wait with TaskCancelledException and leaves the children running; it is the
 *   default because it is what makes a cancelled join() always return.
 * - StopAndWait requests a stop through the scope's own stop source (the token every spawned
 *   child was handed) and stays parked until the last child has finished, then throws
 *   TaskCancelledException.
 */
enum class JoinPolicy : std::uint8_t
{
    Abandon,     // Throw TaskCancelledException and leave the children running.
    StopAndWait  // Ask the children to stop, wait for them, then throw TaskCancelledException.
};

namespace detail
{

/**
 * @brief Shared state of a Scope: pending children, first failure, done event.
 *
 * Lives behind a shared_ptr so children (self-owned coroutines) keep it alive
 * even after the Scope object itself is destroyed. outcome_reported records that
 * a join() has observed the completed batch's outcome, so the next spawn() may
 * start a fresh batch while an unobserved failure is still kept for its join().
 */
struct ScopeState {
    std::mutex            mutex;
    std::size_t           pending{ 0 };
    std::exception_ptr    first_exception{};
    bool                  outcome_reported{ false };
    AsyncManualResetEvent done;
};

/**
 * @brief Wakes a scope's done event on the timer thread, not on the one asking for it.
 *
 * For a caller that must wake a coroutine but may not resume it itself - a stop_callback,
 * where the resumed coroutine unwinds and destroys that callback while its own callback is
 * still running on this thread (the same-thread case the standard leaves undefined; libstdc++
 * tolerates it, libc++/MSVC are not verified). The wake-up is posted instead, so the callback
 * returns first and ~stop_callback is then the sanctioned cross-thread block - the same rule
 * TimerService::requestStop() follows for a partial sleep.
 *
 * The queue entry owns a reference to state, so a wait that has already given up (or a frame
 * that is already gone) cannot be touched by a stale wake-up: the event's set() is simply
 * sticky.
 *
 * @param state Scope state to wake; kept alive until the wake-up has run.
 */
inline void deferScopeWake(const std::shared_ptr<ScopeState>& state) noexcept
{
    TimerService::instance().postWake(state, [](void* p) noexcept { static_cast<ScopeState*>(p)->done.set(); });
}

/**
 * @brief Drives one scoped child task and reports its outcome.
 *
 * Runs as a DetachedTask: the child starts eagerly and owns itself, so it
 * never dangles even if the Scope goes out of scope first. On completion it
 * records the first exception and ticks the shared pending counter, setting
 * done when the last child finishes.
 *
 * @tparam T Result type of the child task (ignored).
 * @param state Shared scope state.
 * @param task Task to run to completion.
 */
template <typename T>
DetachedTask runScopeChild(std::shared_ptr<ScopeState> state, Task<T> task)
{
    try {
        co_await std::move(task);
    }
    catch (...) {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->first_exception) {
            state->first_exception = std::current_exception();
        }
    }

    bool done_now = false;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        done_now = (--state->pending == 0);
    }
    if (done_now) {
        state->done.set();
    }
}

/**
 * @brief Drives join() after the scope's shared state and stop source have been captured.
 *
 * Taking both by value at call time keeps the join task valid even if the Scope object is
 * destroyed before the task is awaited; the stop source copy shares the batch's stop state.
 *
 * @param state Shared scope state.
 * @param source Stop source of the current batch; a copy shares its stop state.
 * @param token Cancellation token for the wait.
 * @param policy What join() does about the children when the token is cancelled.
 * @return A task completing when the children have finished.
 */
inline Task<void> joinScope(std::shared_ptr<ScopeState> state, std::stop_source source, CancellationToken token, JoinPolicy policy)
{
    if (policy == JoinPolicy::Abandon) {
        throwIfCancelled(token);
    }

    std::stop_callback cancellation{ token, [state]() noexcept { deferScopeWake(state); } };

    for (;;) {
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->pending == 0) {
                break;
            }
            // Re-arm before waiting: done is manual-reset and may have
            // been set by a previous cancellation.
            state->done.reset();
        }

        if (token.stop_requested()) {
            if (policy == JoinPolicy::Abandon) {
                throw TaskCancelledException{};
            }
            // StopAndWait: ask the children to wind down and keep waiting for them; the
            // throw after the loop is what reports the cancellation once they are done.
            source.request_stop();
        }

        co_await state->done;

        if (token.stop_requested() && policy == JoinPolicy::Abandon) {
            throw TaskCancelledException{};
        }
    }

    std::exception_ptr ex;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        ex                      = state->first_exception;
        state->outcome_reported = true;
    }
    if (token.stop_requested() && policy == JoinPolicy::StopAndWait) {
        throw TaskCancelledException{};
    }
    if (ex) {
        std::rethrow_exception(ex);
    }
}

} // namespace detail

/**
 * @brief Structured concurrency scope for dynamically-created children.
 *
 * The P3149 std::async_scope equivalent. spawn() starts a child task eagerly
 * so it runs concurrently with the enclosing coroutine; co_await join() suspends
 * until every spawned child completes, rethrowing the first child failure.
 *
 * Children are self-owned (they run to completion independently) and hold the
 * shared state, as does a join() task, so the Scope object may be destroyed
 * before a join() task finishes; await join() before the Scope goes out of
 * scope when the caller needs the completion guarantee. A child may be spawned
 * after a previous join(); this starts a fresh batch whose failures are collected by the next
 * join(), and whose stop source is new: a requestStop() aimed at the previous batch does not
 * reach it. A batch that completed without a join() keeps its first failure until a join()
 * reports it; spawning another child before that join does not clear it.
 *
 * Environment: the scope owns a std::stop_source and hands its token to every child it spawns, so
 * a child that reads co_await currentStopToken() - and passes that token to the operations it
 * awaits - can be asked to stop. Destroying the scope makes that request (see ~Scope); it cannot cancel a child
 * that does not read the token, and it does not wait for one, so pendingChildren() is what a host
 * uses to notice a scope that went away with work still running. detach() is how a caller says
 * "leave this batch alone".
 *
 * spawn(), join(), requestStop() and detach() mutate the current batch and must
 * not be called concurrently from different threads; the pending counter and the
 * first-failure slot are batch-level state whose interleaving is intentionally
 * left to the caller to serialize. pendingChildren() reads the counter under the
 * state mutex and may be observed from another thread. A batch that completed
 * without a join() keeps its first failure until a join() observes it; a spawn()
 * resets the failure slot only after that observation.
 */
class Scope {
  public:
    Scope() = default;

    /**
     * @brief Leaves the current batch alone: the destructor does not ask it to stop.
     *
     * @details
     * - detach() does not request a stop itself; children that read their environment token keep
     *   their current token, and join() still waits for them.
     * - The next spawn() after the batch has finished starts a fresh batch that is tracked again.
     */
    void detach() noexcept
    {
        detached_ = true;
    }

    /**
     * @brief Asks every child of the current batch to stop.
     *
     * A request, not a cancellation: it is recorded in the scope's stop_source, and only a child
     * that reads the token reacts to it. Calling this is harmless when there are no children, or
     * when they have all finished. The request is scoped to the current batch; the next spawn()
     * after the batch has finished starts with a fresh, unrequested source.
     */
    void requestStop() noexcept
    {
        source_.request_stop();
    }

    /**
     * @brief Reports how many children of the current batch are still running.
     *
     * What a host needs to decide whether a scope that is going away left work behind - the scope
     * itself cannot do more than ask (a destructor is not a coroutine, so it cannot wait, and
     * blocking the thread or pumping an event loop would be the host's decision).
     *
     * @return Number of spawned children that have not completed yet.
     */
    std::size_t pendingChildren() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->pending;
    }

    /**
     * @brief Asks the children of the current batch to stop, without waiting for them.
     *
     * The scope cannot cancel what ignores the token, and it must not wait: waiting would mean
     * blocking this thread or pumping someone else's event loop, and that is the host's call (the
     * same reason the module has no global pump). So going away does the only thing that is
     * universally safe - request stop - and pendingChildren() is how a host turns that into a
     * diagnostic of its own.
     */
    ~Scope()
    {
        if (!detached_) {
            requestStop();
        }
    }

    Scope(const Scope&)            = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&&)                 = delete;
    Scope& operator=(Scope&&)      = delete;

    /**
     * @brief Starts a child task immediately and tracks its completion.
     *
     * The child runs concurrently with the caller. Exceptions thrown by the
     * child are collected and rethrown by join().
     *
     * @tparam T Result type of the task (discarded).
     * @param task Task to run; must be non-empty.
     */
    template <typename T>
    void spawn(Task<T> task)
    {
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->pending == 0) {
                // A fresh batch starts: clear the previous completion state, give the batch its own
                // stop source - a requestStop() belongs to the batch it was made in - and track
                // this batch again (detach() applied to the batch before it). A failure from a batch
                // nobody has joined yet is kept: spawning the next child must not swallow it.
                state_->done.reset();
                if (state_->outcome_reported) {
                    state_->first_exception  = nullptr;
                    state_->outcome_reported = false;
                }
                source_   = std::stop_source{};
                detached_ = false;
            }
            ++state_->pending;
        }
        // The child's environment is written before it starts: a lazy Task has not run a line
        // yet, so this is the last moment at which it can still be told what environment it lives
        // in (see currentStopToken()).
        detail::TaskEnvironment::setToken(task, source_.get_token());
        try {
            detail::runScopeChild(state_, std::move(task));
        }
        catch (...) {
            // The child never came into existence (its frame could not be allocated): give the tick back, or the next
            // join() waits for a child that was never spawned.
            bool done_now = false;
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                done_now = (--state_->pending == 0);
            }
            if (done_now) {
                state_->done.set();
            }
            throw;
        }
    }

    /**
     * @brief Waits until every spawned child completes.
     *
     * Rethrows the first exception recorded by any child. If the token is cancelled while
     * waiting, JoinPolicy::Abandon (the default) throws TaskCancelledException and the children
     * keep running to completion independently; a later join() waits for them normally (the next
     * join() re-arms the event before it parks, so a deferred wake that arrived after the
     * abandoned wait is not mistaken for completion).
     * JoinPolicy::StopAndWait replaces that abandoned wait with the scope's own stop request:
     * the children are asked to stop (they hold the scope's token) and join() stays parked until
     * the last of them has finished, then throws TaskCancelledException. An already-cancelled
     * token follows the same policy: StopAndWait asks the running children to stop and waits for
     * them, while Abandon throws without waiting.
     *
     * The returned task keeps the scope's shared state and stop source alive, so the Scope object
     * may be destroyed before the task is awaited.
     *
     * @param token Optional cancellation token.
     * @param policy What join() does about the children when the token is cancelled; defaults to
     *        Abandon, which is what makes a cancelled join() always return.
     * @return A task that completes when all children have completed.
     */
    [[nodiscard]]
    Task<void> join(CancellationToken token = {}, JoinPolicy policy = JoinPolicy::Abandon)
    {
        return detail::joinScope(state_, source_, std::move(token), policy);
    }

  private:
    std::shared_ptr<detail::ScopeState> state_{ std::make_shared<detail::ScopeState>() };

    /// Environment handed to every child of the scope; see spawn() and requestStop().
    std::stop_source source_{};

    /// true while the current batch is exempt from the destructor's stop request; see detach().
    bool detached_{ false };
};

VN_ASYNC_NS_END
