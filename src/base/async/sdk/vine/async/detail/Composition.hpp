#pragma once

#include <vine/async/async_global.hpp>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/CancellationToken.hpp>
#include <vine/async/Cancellation.hpp>
#include <vine/async/Task.hpp>
#include <vine/async/detail/TimerService.hpp>

#include "TaskPromise.hpp"

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Whether a composition waits for every child or the first child.
 */
enum class WhenMode
{
    All, // Wait for every child (whenAll).
    Any  // Wait for the first child (whenAny).
};

/**
 * @brief One-slot hand-off from a completing child to the composition driver.
 *
 * @details
 * - The driver has exactly one waiter - itself - so one slot is the whole mechanism: while the
 *   driver is parked its handle sits in `parked_`, and a child that completes exchanges it out and
 *   *returns* it, so the child's `final_suspend::await_suspend` can symmetric-transfer to the
 *   driver instead of resuming it.
 * - That ordering is the point. [expr.await] suspends the coroutine before `await_suspend` is
 *   entered and lets another thread resume or destroy it while `await_suspend` still runs, but
 *   then `await_suspend` must not touch the coroutine frame or the awaiter again. Returning the
 *   handle makes the compiler suspend this child and transfer only after `await_suspend` returns,
 *   so the driver destroys the child only after that function's stack frame is gone; resuming the
 *   driver inline from inside `await_suspend` would destroy a frame whose function is still
 *   executing.
 * - A completion that arrives while nobody is parked sets `pending_`, and the next park consumes
 *   it without suspending. That is the "the event is already set" rule, with no re-arm window: a
 *   manual-reset flag had to be cleared before each wait, and a completion landing in that window
 *   would be lost.
 * - The slot is a *registration*, not a write into shared state: the driver withdraws its handle in
 *   `~ParkAwaiter` (unpark), so a wake-up posted before the driver died finds an empty slot and
 *   reports `noop_coroutine()` instead of handing back a freed frame (see ParkAwaiter).
 *
 * @note
 * - The name is folly's `coro::Baton`, the same one-slot hand-off cppcoro spells
 *   `single_consumer_event`: one consumer, and a completion is taken exactly once. The repository's
 *   `AsyncManualResetEvent` is the broadcast sibling, which is why a broadcast word such as
 *   "signal" is not used here.
 */
class WhenBaton {
  public:
    WhenBaton() noexcept = default;

    WhenBaton(const WhenBaton&)            = delete;
    WhenBaton& operator=(const WhenBaton&) = delete;

    /**
     * @brief Parks the driver, or reports that a completion is already pending.
     *
     * @param self Driver coroutine to hand to the next child that completes.
     * @return true to suspend; false when a completion arrived before the park and was consumed.
     */
    bool park(std::coroutine_handle<> self) noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_) {
            pending_ = false;
            return false;
        }
        parked_ = self;
        return true;
    }

    /**
     * @brief Claims the parked driver, or records a completion nobody is waiting for yet.
     *
     * @return The driver's handle, to be transferred to rather than resumed; std::noop_coroutine()
     *         when it was not parked, in which case the completion is remembered for the next
     *         park().
     */
    std::coroutine_handle<> wake() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (auto parked = std::exchange(parked_, {})) {
                return parked;
            }
            pending_ = true;
        }
        return std::noop_coroutine();
    }

    /**
     * @brief Withdraws a parked driver that is going away, so no later wake can reach it.
     *
     * @details
     * - The mirror of park(): the driver's frame is about to be destroyed, while a wake-up already
     *   posted to the timer thread may still run afterwards. Clearing the slot here makes that
     *   wake-up find nothing.
     * - Only the handle being withdrawn is cleared, so a stale awaiter cannot cancel a park that
     *   replaced it.
     *
     * @param driver Handle to withdraw; ignored when the slot no longer holds it.
     */
    void unpark(std::coroutine_handle<> driver) noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (parked_ == driver) {
            parked_ = {};
        }
    }

  private:
    std::mutex              mutex_;
    /// The driver's handle while it is parked; empty otherwise.
    std::coroutine_handle<> parked_{};
    /// true when a completion arrived while no driver was parked.
    bool                    pending_{ false };
};

/**
 * @brief Awaits a composition's baton: suspends until a child reports.
 *
 * The awaiting half of WhenBaton, spelled as an awaiter so a driver reads
 * `co_await ParkAwaiter<State>{ state }` where it used to await an event.
 *
 * @tparam State Composition state type holding a `baton` member.
 */
template <typename State>
class ParkAwaiter {
  public:
    /**
     * @brief Binds the composition state whose baton is awaited.
     *
     * @param state State to park on; kept alive for the duration of the await.
     */
    explicit ParkAwaiter(std::shared_ptr<State> state) noexcept
      : state_(std::move(state))
    {}

    ParkAwaiter(const ParkAwaiter&)            = delete;
    ParkAwaiter& operator=(const ParkAwaiter&) = delete;

    /**
     * @brief Withdraws the park when this awaiter dies while the driver is still parked.
     *
     * @details
     * - The driver frame is destroyed while suspended here when a `Destroy` parent, a `Scope`
     *   teardown or a thread-pool shutdown abandons the composition. A cancellation wake-up already
     *   posted to the timer thread keeps the state alive and runs afterwards, so the slot has to be
     *   empty by then - otherwise it hands back a freed frame and resumes it.
     * - The await that completes normally clears the handle in await_resume(), so this destructor
     *   only takes the baton's lock on the abandoned path.
     */
    ~ParkAwaiter() noexcept
    {
        if (driver_) {
            state_->baton.unpark(driver_);
        }
    }

    [[nodiscard]]
    bool await_ready() const noexcept
    {
        return false;
    }

    /**
     * @brief Parks this coroutine, unless a completion is already pending.
     *
     * @param h The driver; handed to the next child that completes.
     * @return false to resume inline when a completion was already pending.
     */
    bool await_suspend(std::coroutine_handle<> h) noexcept
    {
        driver_ = h;
        return state_->baton.park(h);
    }

    void await_resume() noexcept
    {
        driver_ = {}; // The await completed; nothing is parked any more.
    }

  private:
    std::shared_ptr<State>  state_;
    /// The driver parked in `state_->baton`, non-null only while the await is suspended.
    std::coroutine_handle<> driver_{};
};

/**
 * @brief Posts a composition wake-up to the timer thread.
 *
 * What a `std::stop_callback` above a composition uses: it may not resume the driver itself (the
 * driver unwinds and destroys that callback while its own callback is still running on this
 * thread), so the wake-up is queued and the timer thread runs it - the same rule Scope's
 * detail::deferScopeWake follows for its event, with the composition's own baton instead of the event.
 *
 * @tparam State Composition state type holding a `baton` member.
 * @param state State to wake; kept alive until the wake-up has run.
 */
template <typename State>
void deferCompositionWake(const std::shared_ptr<State>& state) noexcept
{
    // wake() hands back either the parked driver or noop_coroutine(); resuming noop is a no-op.
    TimerService::instance().postWake(state, [](void* p) noexcept { static_cast<State*>(p)->baton.wake().resume(); });
}

/**
 * @brief The std::stop_callback body every composition registers.
 *
 * @details
 * - Records the cancellation and posts the driver wake-up to the timer thread
 *   (deferCompositionWake): the callback runs inside request_stop(), where resuming the driver
 *   inline would unwind and destroy this very callback while its own body is still on the stack -
 *   the same-thread destruction the standard leaves undefined.
 *
 * @tparam State Composition state type.
 */
template <typename State>
struct WhenCancelCallback {
    std::shared_ptr<State> state;

    void operator()() const noexcept
    {
        state->cancelled = true;
        deferCompositionWake(state);
    }
};

/**
 * @brief Completion state every whenAll/whenAny composition carries.
 *
 * Lives in the composition's coroutine frame; the children are owned by the
 * composition too, so the state can never be accessed after the frame dies
 * (structured concurrency).
 *
 * Synchronization: the non-atomic payloads (first_exception, and the typed
 * results) are published before the child ticks the seq_cst counters below.
 * The final decrement synchronizes-with every earlier one, and `baton.wake()`
 * hands the parked composition back to the child that finished, which resumes it
 * on its own thread by symmetric transfer - see WhenBaton for why it is handed
 * back rather than resumed.
 * Cancellation is the one path that does not: its wake-up is posted to the timer thread, so
 * the composition never unwinds inside the cancelling thread's stop_callback (see
 * detail::deferCompositionWake).
 * The cancellation path never reads those payloads (it throws first), so no
 * data race exists.
 *
 * policy and source are what a completed composition does about its children: source is the
 * environment every child is handed (the same mechanism Scope::spawn uses, see TaskEnvironment), and
 * policy decides whether being done means "ask them to stop and wait" or "destroy them now". A
 * Destroy composition never calls source.request_stop(), so the token its children see stays inert.
 */
struct CompositionState {
    std::atomic<std::size_t> remaining{ 0 };
    std::atomic<bool>        cancelled{ false };
    CancelPolicy             policy{ CancelPolicy::Destroy };
    std::exception_ptr       first_exception{};
    std::stop_source         source{};
    /// Children currently inside their final `await_suspend`; the last one out may hand the driver back.
    std::atomic<std::size_t> finalizing{ 0 };
    /// Set by a child that needs the driver woken once the last finalizer has left.
    std::atomic<bool>        wake_pending{ false };
    /// true while the driver is parked waiting for finalizers to drain.
    ///
    /// Together with `finalizing` this is a two-variable handshake: the driver publishes this
    /// request before loading the count, the last finalizer decrements the count before reading
    /// the request, and both sides use seq_cst. release/acquire on two different atomics could
    /// let both sides read the old values (store buffering) and lose the wake-up.
    std::atomic<bool>        waiting_for_finalizers{ false };
    /// The driver's park slot; see WhenBaton.
    WhenBaton baton;
};

/**
 * @brief Composition state of the void drivers and the slot-based whenAll drivers.
 *
 * Adds the completion mode and the per-outcome flags (first exception recorded, first child finished) to the
 * shared base; a typed result lives in the driver's slot, not here.
 */
struct WhenState : CompositionState {
    std::atomic<bool> exception_recorded{ false };
    std::atomic<bool> any_finished{ false };
    WhenMode          mode{ WhenMode::All };
};

/**
 * @brief Waits for the children a composition is done with, drains their finalizers and reports the outcome.
 *
 * @details
 * - Under StopAndWait the survivors are asked to stop and this waits until every child has
 *   reported; under Destroy the caller is already done with them.
 * - The driver may destroy its children only while they are suspended. A child that reached
 *   final_suspend and is still inside await_suspend is not suspended yet, so this waits for
 *   `finalizing` to reach zero after publishing `waiting_for_finalizers` (see CompositionState).
 * - Reports the outcome in one order for all four drivers: cancellation first (TaskCancelledException),
 *   then the first child failure recorded in `first_exception`; returning normally means every child
 *   succeeded. That is why the drivers do not rethrow the exception themselves.
 *
 * @param state Composition state to settle.
 * @return A task completing once the children may be destroyed and the outcome has been reported.
 */
template <typename State>
Task<void> finishComposition(std::shared_ptr<State> state)
{
    if (state->policy == CancelPolicy::StopAndWait) {
        state->source.request_stop();
        while (state->remaining.load() != 0) {
            co_await ParkAwaiter<State>{ state };
        }
    }

    // A driver may destroy its children only while they are suspended: wait until every child
    // that reached its final_suspend has left await_suspend before the driver unwinds and
    // destroys them. seq_cst pairs with the last finalizer's `finalizing` decrement (see
    // CompositionState).
    state->waiting_for_finalizers.store(true, std::memory_order_seq_cst);
    while (state->finalizing.load(std::memory_order_seq_cst) != 0) {
        co_await ParkAwaiter<State>{ state };
    }
    state->waiting_for_finalizers.store(false, std::memory_order_seq_cst);

    if (state->cancelled) {
        throw TaskCancelledException{};
    }
    if (state->first_exception) {
        std::rethrow_exception(state->first_exception);
    }
}

/**
 * @brief The last act of a child's final_suspend: publish its contribution, then hand the driver back when owed.
 *
 * @details
 * - [expr.await] suspends the coroutine before await_suspend is entered and lets another thread
 *   resume or destroy it before this function returns; from the moment the handle is published
 *   the child's frame must not be touched again. Clearing `in_await_suspend` and decrementing
 *   `finalizing` are the last frame accesses; the driver's load of zero synchronizes with the
 *   release decrement and may then destroy the frame.
 * - The last finalizer hands the driver back by returning its handle (symmetric transfer), so
 *   the driver cannot run and destroy the child while this function's stack frame is alive.
 * - `finalizing` / `waiting_for_finalizers` is a two-variable handshake on which both sides use
 *   seq_cst: release/acquire on two different atomics is the store-buffering pattern and can
 *   lose the wake-up (design 2.6 / 6.4).
 *
 * @tparam State Composition state type.
 * @param state Composition state the child reported to.
 * @param in_await_suspend The child promise's debug flag, cleared before the publication.
 * @param finish Whether this child's completion is what the driver is waiting for.
 * @return The driver's handle to transfer to, or std::noop_coroutine() to stay suspended.
 */
template <typename State>
std::coroutine_handle<> leaveFinalSuspend(State& state, std::atomic<bool>& in_await_suspend, bool finish) noexcept
{
    if (finish) {
        state.wake_pending.store(true, std::memory_order_release);
    }
    in_await_suspend.store(false, std::memory_order_release);

    const bool last_finalizer = state.finalizing.fetch_sub(1, std::memory_order_seq_cst) == 1;
    if (last_finalizer && (state.wake_pending.exchange(false, std::memory_order_acq_rel)
                           || state.waiting_for_finalizers.load(std::memory_order_seq_cst))) {
        return state.baton.wake();
    }
    return std::noop_coroutine();
}

/**
 * @brief A child coroutine of a composition that drives one sub-task.
 *
 * The composition owns the child's frame (WhenChild), so destroying the
 * composition destroys every child first - children can never outlive the
 * composition. On completion the child ticks the shared state and stays
 * suspended at final_suspend until the composition destroys it.
 */
class WhenChild {
  public:
    struct promise_type {
        std::shared_ptr<WhenState> state;

        /// true while this child's final `await_suspend` is running; see ~WhenChild.
        std::atomic<bool> in_await_suspend{ false };

        [[nodiscard]]
        WhenChild get_return_object() noexcept
        {
            return WhenChild{ std::coroutine_handle<promise_type>::from_promise(*this) };
        }

        std::suspend_always initial_suspend() noexcept
        {
            return {};
        }

        struct FinalAwaiter {
            [[nodiscard]]
            bool await_ready() const noexcept
            {
                return false;
            }

            std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept
            {
                // A thread-stack copy keeps the state alive through the transfer below: the driver
                // may complete and be destroyed inside it, taking this frame with it.
                auto& p            = h.promise();
                auto  shared_state = p.state;
                bool  failed       = p.exception != nullptr;
                bool  finish       = false;

                shared_state->finalizing.fetch_add(1, std::memory_order_seq_cst);
                p.in_await_suspend.store(true, std::memory_order_relaxed);

                if (shared_state->mode == WhenMode::All) {
                    // Record the first failure among all children, in any order.
                    const bool first_failure = failed && !shared_state->exception_recorded.exchange(true);
                    if (first_failure) {
                        shared_state->first_exception = std::move(p.exception);
                    }
                    const bool last = (--shared_state->remaining == 0);
                    // The last child always ends the wait. A failure wakes the composition early
                    // only under StopAndWait, where it is the cue to ask the survivors to stop and
                    // then keep waiting; under Destroy waking early would make the composition
                    // abandon and destroy them, which is the behaviour that policy exists to keep.
                    finish          = last || (first_failure && shared_state->policy == CancelPolicy::StopAndWait);
                }
                else {
                    // Only the first child to finish publishes its failure.
                    const bool first = !shared_state->any_finished.exchange(true);
                    if (first && failed) {
                        shared_state->first_exception = std::move(p.exception);
                    }
                    const bool last = (--shared_state->remaining == 0);
                    // Under StopAndWait the losers are still on their way out after the first one
                    // won, so the composition has to be woken again when the last of them reports.
                    finish          = first || (last && shared_state->policy == CancelPolicy::StopAndWait);
                }

                // A child frame may be destroyed only after every child that reached its
                // final_suspend has stopped touching it; leaveFinalSuspend makes the releasing
                // decrement its last frame access and hands the driver back.
                return leaveFinalSuspend(*shared_state, p.in_await_suspend, finish);
            }

            void await_resume() const noexcept
            {}
        };

        FinalAwaiter final_suspend() noexcept
        {
            return {};
        }

        void return_void() noexcept
        {}

        void unhandled_exception() noexcept
        {
            exception = std::current_exception();
        }

        std::exception_ptr exception{};
    };

    using handle_type = std::coroutine_handle<promise_type>;

    WhenChild() noexcept = default;

    explicit WhenChild(handle_type h) noexcept
      : handle_(h)
    {}

    WhenChild(WhenChild&& other) noexcept
      : handle_(std::exchange(other.handle_, {}))
    {}

    WhenChild& operator=(WhenChild&& other) noexcept
    {
        if (this != &other) {
            if (handle_) {
                handle_.destroy();
            }
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }

    ~WhenChild()
    {
        if (handle_) {
            // Debug check for the frame-access rule: the driver destroys a child only after that
            // child's final await_suspend published finalizing == 0 (release), and await_suspend
            // clears this flag before that publication. Reading true here means the frame is
            // being destroyed while its final await_suspend still touches it (see [expr.await]).
            assert(!handle_.promise().in_await_suspend.load(std::memory_order_acquire) && "a composition child was destroyed while its final await_suspend still touched its frame");
            handle_.destroy();
        }
    }

    WhenChild(const WhenChild&)            = delete;
    WhenChild& operator=(const WhenChild&) = delete;

    /**
     * @brief Binds the shared state and starts driving the sub-task.
     */
    void start(std::shared_ptr<WhenState> state) noexcept
    {
        assert(handle_);
        handle_.promise().state = std::move(state);
        handle_.resume();
    }

  private:
    handle_type handle_{};
};

/**
 * @brief Child coroutine that drives one erased task.
 *
 * The task is handed the composition's environment before it is awaited: it is still lazy here, so
 * this is the last moment at which it can be told what environment it lives in (see
 * currentStopToken(); Scope::spawn() does the same injection on the scope side).
 *
 * @param task Task to drive; must be non-empty.
 * @param token Environment token handed to the task.
 * @return The child to start.
 */
inline WhenChild composeChild(AnyTask task, std::stop_token token)
{
    TaskEnvironment::setToken(task, token);
    co_await std::move(task);
}

/**
 * @brief Drives a whenAll/whenAny over void tasks.
 *
 * Both modes share the whole lifecycle: pre-check the token, build the shared
 * state, own and start every child, hand them the composition's environment, wake on completion
 * or cancellation, cancel per policy, then rethrow the recorded outcome. The completion rule and
 * the cancellation policy are the two parameters this driver takes.
 *
 * @param mode Completion rule: All waits for every child, Any for the first.
 * @param tasks Tasks to await; each element must be non-empty.
 * @param token Token checked before any child is started.
 * @param policy What to do with the children the composition is done with.
 * @return A task completing per mode, rethrowing the first child failure.
 */
[[nodiscard]]
inline Task<void> whenDriver(WhenMode mode, std::vector<AnyTask> tasks, CancellationToken token, CancelPolicy policy)
{
    throwIfCancelled(token);

    const std::size_t count = tasks.size();
    if (count == 0) {
        // "First of none" has no answer, and completing as a success without one would be the silent answer this
        // module refuses everywhere else (design 2.7). Both whenAny spellings say so the same way: the typed overload
        // throws here too, and whenAll - which only ever waits - keeps its identity answer.
        if (mode == WhenMode::Any) {
            throw std::invalid_argument("async::whenAny: empty task list");
        }
        co_return;
    }

    // Heap-allocated because three parties hold it independently: the composition frame, the
    // stack copy a completing child takes in its final await_suspend, and a posted cancellation
    // wake-up. The frame dies first when the composition completes, and the other two must still
    // be able to touch the state safely.
    auto state       = std::make_shared<WhenState>();
    state->mode      = mode;
    state->policy    = policy;
    state->remaining = count;

    std::stop_callback cancellation{ token, detail::WhenCancelCallback<WhenState>{ state } };

    std::vector<WhenChild> children;
    children.reserve(count);
    const std::stop_token environment = state->source.get_token();
    for (auto& task : tasks) {
        children.push_back(composeChild(std::move(task), environment));
    }
    for (auto& child : children) {
        child.start(state);
    }

    co_await ParkAwaiter<WhenState>{ state };
    co_await finishComposition(state);
}

/**
 * @brief Result container a whenAll(std::vector<Task<T>>) produces.
 *
 * The void case never reaches a coroutine body - the overload's constraint rejects it - and it is not
 * here for the result, it is here for the declaration: substituting T=void into it must stay
 * well-formed. std::vector<void> is a hard error rather than a substitution failure, and a compiler
 * may form the return type before it looks at the requires-clause (MSVC does), which would break the
 * overload set of a call it is not even meant to win - whenAll(std::vector<AnyTask>), where AnyTask
 * is Task<void> and the plain non-template overload is the one that should be chosen.
 */
template <typename T, bool IsVoid = std::is_void_v<T>>
struct VectorResult {
    using type = std::vector<T>;
};

template <typename T>
struct VectorResult<T, true> {
    using type = void;
};

/**
 * @brief Placeholder for a void slot of the tuple a variadic whenAll produces.
 *
 * Never observed - the overloads producing that tuple reject void argument types - and here for the
 * same reason as the void case of VectorResult: it keeps their declarations substitutable for
 * Task<void> arguments instead of failing on std::tuple<void> while forming them.
 */
struct VoidResult {};

/**
 * @brief One slot of that tuple: the task's result type, or the placeholder for a void task.
 */
template <typename T, bool IsVoid = std::is_void_v<T>>
struct TupleResult {
    using type = T;
};

template <typename T>
struct TupleResult<T, true> {
    using type = VoidResult;
};

/**
 * @brief Tuple a variadic whenAll produces, substitutable for void argument types.
 */
template <typename... Ts>
using TupleResults = std::tuple<typename TupleResult<Ts>::type...>;

/**
 * @brief Child coroutine that drives one typed task and stores its result.
 *
 * The slot is owned by the composition frame, so it outlives the child
 * (structured concurrency). On success the result is stored before the child
 * ticks the shared state; on failure the exception propagates to the child's
 * unhandled_exception and the slot stays empty.
 *
 * @tparam T Result type of the task.
 * @param task Task to run.
 * @param slot Where to store the result on success.
 * @param token Environment token handed to the task before it starts.
 */
template <typename T>
WhenChild composeChildResult(Task<T> task, std::optional<T>* slot, std::stop_token token)
{
    TaskEnvironment::setToken(task, token);

    if constexpr (std::is_void_v<T>) {
        co_await std::move(task);
        co_return;
    }
    else {
        slot->emplace(co_await std::move(task));
        co_return;
    }
}

/**
 * @brief Implements the variadic whenAll.
 *
 * @tparam Ts Result types of the tasks (non-void).
 * @param token Cancellation token.
 * @param policy What to do with children the composition is done with.
 * @param tasks Tasks to await.
 * @return A task producing the tuple of all results.
 */
template <typename... Ts>
[[nodiscard]]
Task<std::tuple<Ts...>> whenAllDriver(CancellationToken token, CancelPolicy policy, Task<Ts>... tasks)
{
    throwIfCancelled(token);

    auto state       = std::make_shared<WhenState>();
    state->mode      = WhenMode::All;
    state->policy    = policy;
    state->remaining = sizeof...(Ts);

    std::stop_callback cancellation{ token, WhenCancelCallback<WhenState>{ state } };

    std::tuple<std::optional<Ts>...> results;
    const std::stop_token            environment = state->source.get_token();
    auto                             children =
        std::apply([&tasks..., environment](auto&... slot) { return std::make_tuple(composeChildResult(std::move(tasks), &slot, environment)...); },
                   results);

    std::apply([&state](auto&... child) { (child.start(state), ...); }, children);

    co_await ParkAwaiter<WhenState>{ state };
    co_await finishComposition(state);

    assert(std::apply([](const auto&... slot) { return (... && slot.has_value()); }, results));
    co_return std::apply([](auto&... slot) { return std::tuple<Ts...>{ std::move(*slot)... }; }, results);
}

/**
 * @brief Shared completion state of a result-returning whenAny.
 *
 * policy and source mean what they mean in CompositionState: the children are handed source's token, and
 * policy decides whether the composition waits for the losers (StopAndWait) or destroys them
 * (Destroy). Only StopAndWait reads remaining, which counts the children that have not reported.
 */
template <typename T>
struct WhenAnyState : CompositionState {
    std::atomic<bool> first_done{ false };
    std::optional<T>  result{};
};

/**
 * @brief A child of a result-returning whenAny; publishes its own outcome.
 *
 * Only the first child to finish publishes (its result or its exception) into
 * the shared state; later children stay suspended until the composition
 * destroys them. The result is stored in the child's promise by return_value.
 */
template <typename T>
class WhenAnyChild {
  public:
    struct promise_type {
        std::shared_ptr<WhenAnyState<T>> state{};
        std::exception_ptr               exception{};
        std::optional<T>                 result{};

        /// true while this child's final `await_suspend` is running; see ~WhenAnyChild.
        std::atomic<bool> in_await_suspend{ false };

        [[nodiscard]]
        WhenAnyChild get_return_object() noexcept
        {
            return WhenAnyChild{ std::coroutine_handle<promise_type>::from_promise(*this) };
        }

        std::suspend_always initial_suspend() noexcept
        {
            return {};
        }

        struct FinalAwaiter {
            [[nodiscard]]
            bool await_ready() const noexcept
            {
                return false;
            }

            std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept
            {
                auto& p            = h.promise();
                auto  shared_state = p.state;

                shared_state->finalizing.fetch_add(1, std::memory_order_seq_cst);
                p.in_await_suspend.store(true, std::memory_order_relaxed);

                // Only the first child to finish publishes its outcome.
                const bool first = !shared_state->first_done.exchange(true);
                if (first) {
                    if (p.exception) {
                        shared_state->first_exception = std::move(p.exception);
                    }
                    else {
                        assert(p.result.has_value());
                        // A result whose move constructor throws must not escape this noexcept
                        // await_suspend: nothing here could catch it, so the process would
                        // terminate. It becomes this child's failure instead, and the
                        // composition rethrows it like any other.
                        try {
                            shared_state->result.emplace(std::move(p.result).value());
                        }
                        catch (...) {
                            shared_state->first_exception = std::current_exception();
                        }
                    }
                }

                // StopAndWait keeps waiting after the winner has published, so the composition has
                // to be woken again when the last of the losers reports.
                const bool last   = (--shared_state->remaining == 0);
                const bool finish = first || (last && shared_state->policy == CancelPolicy::StopAndWait);
                return leaveFinalSuspend(*shared_state, p.in_await_suspend, finish);
            }

            void await_resume() const noexcept
            {}
        };

        FinalAwaiter final_suspend() noexcept
        {
            return {};
        }

        /**
         * @brief A value that cannot be moved into the frame is reported as this child's failure.
         */
        void return_value(T value)
        {
            try {
                result.emplace(std::move(value));
            }
            catch (...) {
                exception = std::current_exception();
            }
        }

        void unhandled_exception() noexcept
        {
            exception = std::current_exception();
        }
    };

    using handle_type = std::coroutine_handle<promise_type>;

    WhenAnyChild() noexcept = default;

    explicit WhenAnyChild(handle_type h) noexcept
      : handle_(h)
    {}

    WhenAnyChild(WhenAnyChild&& other) noexcept
      : handle_(std::exchange(other.handle_, {}))
    {}

    WhenAnyChild& operator=(WhenAnyChild&& other) noexcept
    {
        if (this != &other) {
            if (handle_) {
                handle_.destroy();
            }
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }

    ~WhenAnyChild()
    {
        if (handle_) {
            // Debug check for the same rule WhenChild keeps: the driver destroys this frame only
            // after the child's final await_suspend published finalizing == 0, which follows
            // clearing this flag.
            assert(!handle_.promise().in_await_suspend.load(std::memory_order_acquire) && "a composition child was destroyed while its final await_suspend still touched its frame");
            handle_.destroy();
        }
    }

    WhenAnyChild(const WhenAnyChild&)            = delete;
    WhenAnyChild& operator=(const WhenAnyChild&) = delete;

    /**
     * @brief Binds the shared state and starts driving the sub-task.
     */
    void start(std::shared_ptr<WhenAnyState<T>> state) noexcept
    {
        assert(handle_);
        handle_.promise().state = std::move(state);
        handle_.resume();
    }

  private:
    handle_type handle_{};
};

/**
 * @brief Composes a typed task into a result-returning whenAny child.
 *
 * @tparam T Result type of the task.
 * @param task Task to drive; must be non-empty.
 * @param token Environment token handed to the task before it starts.
 * @return The child to start.
 */
template <typename T>
WhenAnyChild<T> composeAnyChild(Task<T> task, std::stop_token token)
{
    TaskEnvironment::setToken(task, token);
    co_return co_await std::move(task);
}

/**
 * @brief Composes a void task pack into the container the shared driver takes.
 *
 * The void variadic overloads have no result to return, so they reuse the
 * already-tested vector driver rather than duplicating it over tuples.
 *
 * @tparam Ts Task types; every one of them must be void.
 * @param tasks Tasks to move into the container.
 * @return The tasks in argument order.
 */
template <typename... Ts>
requires(sizeof...(Ts) > 0) && (std::is_void_v<Ts> && ...)
std::vector<AnyTask> toAnyTasks(Task<Ts>... tasks)
{
    std::vector<AnyTask> all;
    all.reserve(sizeof...(tasks));
    (all.push_back(std::move(tasks)), ...);
    return all;
}

/**
 * @brief Drives whenAll over same-typed tasks and collects their results in input order.
 *
 * @tparam T Result type of the tasks (non-void).
 * @param token Cancellation token checked before any child starts.
 * @param policy What to do with the children the composition is done with.
 * @param tasks Tasks to await; each must be non-empty.
 * @return A task producing the vector of all results.
 */
template <typename T>
[[nodiscard]]
Task<std::vector<T>> whenAllVectorDriver(CancellationToken token, CancelPolicy policy, std::vector<Task<T>> tasks)
{
    throwIfCancelled(token);

    const std::size_t count = tasks.size();
    if (count == 0) {
        co_return {};
    }

    auto state       = std::make_shared<WhenState>();
    state->mode      = WhenMode::All;
    state->policy    = policy;
    state->remaining = count;

    std::stop_callback cancellation{ token, WhenCancelCallback<WhenState>{ state } };

    std::vector<std::optional<T>> results(count);
    std::vector<WhenChild>        children;
    children.reserve(count);
    const std::stop_token environment = state->source.get_token();
    for (std::size_t i = 0; i < count; ++i) {
        children.push_back(composeChildResult(std::move(tasks[i]), &results[i], environment));
    }
    for (auto& child : children) {
        child.start(state);
    }

    co_await ParkAwaiter<WhenState>{ state };
    co_await finishComposition(state);

    std::vector<T> out;
    out.reserve(count);
    for (auto& slot : results) {
        // The slot-filled invariant finishComposition's return guarantees; the tuple driver asserts it above its fold.
        assert(slot.has_value());
        out.push_back(std::move(*slot));
    }
    co_return out;
}

/**
 * @brief Drives whenAny over same-typed tasks and returns the first result.
 *
 * @tparam T Result type of the tasks (non-void).
 * @param token Cancellation token checked before any child starts.
 * @param policy What to do with the children the composition is done with.
 * @param tasks Tasks to await; must not be empty.
 * @return A task producing the first task's result.
 */
template <typename T>
[[nodiscard]]
Task<T> whenAnyVectorDriver(CancellationToken token, CancelPolicy policy, std::vector<Task<T>> tasks)
{
    throwIfCancelled(token);

    const std::size_t count = tasks.size();
    if (count == 0) {
        throw std::invalid_argument("async::whenAny: empty task list");
    }

    auto state       = std::make_shared<WhenAnyState<T>>();
    state->policy    = policy;
    state->remaining = count;

    std::stop_callback cancellation{ token, WhenCancelCallback<WhenAnyState<T>>{ state } };

    std::vector<WhenAnyChild<T>> children;
    children.reserve(count);
    const std::stop_token environment = state->source.get_token();
    for (auto& task : tasks) {
        children.push_back(composeAnyChild(std::move(task), environment));
    }
    for (auto& child : children) {
        child.start(state);
    }

    co_await ParkAwaiter<WhenAnyState<T>>{ state };
    co_await finishComposition(state);

    co_return std::move(state->result).value();
}

} // namespace detail

VN_ASYNC_NS_END
