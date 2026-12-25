#include "FrameRunner.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

FrameRunner::FrameRunner(RunnerMode mode)
  : mode_(mode)
  , loop_(std::make_shared<Loop>())
{
    if (mode_ == RunnerMode::Threaded) {
        // THE LOOP TAKES A SHARE OF ITS OWN (see the class's ownership note): the handle may be destroyed on this very
        // thread (a frame interval holds its engine, so the engine's last reference can be released by the job), and
        // the epilogue below the job still has to run - the request cleared and its waiter woken.
        const std::shared_ptr<Loop> state = loop_;
        thread_                           = std::thread([state]() { loop(state); });
        loop_->thread_id                  = thread_.get_id();
        // PUBLISHED LAST: a reader that sees `State::Running` sees the id it is compared against (see Loop::state).
        loop_->state.store(State::Running, std::memory_order_release);
    }
}

bool FrameRunner::onRunnerThread() const noexcept
{
    // THE THREAD THAT IS STILL INSIDE ITS LAST JOB IS STILL THE FRAME THREAD (see Stopping): its wait must not turn into a
    // self-wait just because its teardown has been asked for.
    const State state = loop_->state.load(std::memory_order_acquire);
    return (state == State::Running || state == State::Stopping) && std::this_thread::get_id() == loop_->thread_id;
}

bool FrameRunner::accepting() const noexcept
{
    return loop_->state.load(std::memory_order_acquire) == State::Running;
}

FrameRunner::~FrameRunner()
{
    stop();
    // RELEASED ON THE THREAD IT DRIVES: `stop` has asked the loop to leave, and the join is the one thing this thread
    // cannot do for itself - so the thread is DETACHED and the loop, which holds its own share of the handshake, ends
    // on its own terms (see the class's ownership note). Nothing below touches `this`: the loop reaches the handshake
    // through its share and never through the handle, which is what makes a last reference released by the job an
    // ordinary state instead of the terminate a joinable `std::thread` destructor used to produce.
    if (onRunnerThread() && thread_.joinable()) {
        thread_.detach();
    }
}

void FrameRunner::runHere(const Job& job)
{
    // A JOB THAT THROWS STILL OWES THE COUNT. Inline the caller sees the exception (it is their own thread), but the
    // job did run, and the frame counter must not depend on how it ended.
    try {
        job();
    }
    catch (...) {
        std::lock_guard<std::mutex> lock(loop_->mutex);
        ++loop_->frames;
        ++loop_->failures;
        throw;
    }
    std::lock_guard<std::mutex> lock(loop_->mutex);
    ++loop_->frames;
}

bool FrameRunner::submit(Job job)
{
    if (mode_ == RunnerMode::Inline || onRunnerThread()) {
        // Inline - and a job asked for FROM the engine thread runs where it stands (waiting on itself would deadlock).
        // Neither changes WHAT the job does; only where it runs.
        runHere(job);
        return false;
    }
    std::unique_lock<std::mutex> lock(loop_->mutex);
    // ONE IN FLIGHT: the previous job is finished before this one is handed over - which is also what makes a job that
    // runs HERE (below) obey the same rule: a runner a stop has left is still not a place for two jobs at once.
    loop_->done.wait(lock, [this]() { return !loop_->has_request; });
    if (loop_->state.load(std::memory_order_acquire) != State::Running) {
        // A RUNNER A STOP HAS LEFT IS AN INLINE ONE (see stop): the loop takes no new job, so this one runs here.
        lock.unlock();
        runHere(job);
        return false;
    }
    loop_->request     = std::move(job);
    loop_->has_request = true;
    loop_->wake.notify_one();
    return true;
}

bool FrameRunner::wait(std::chrono::milliseconds timeout)
{
    if (mode_ == RunnerMode::Inline) {
        return true; // nothing was ever handed over: an inline runner has nothing that could still be running
    }
    if (onRunnerThread()) {
        // THE FRAME THIS THREAD IS INSIDE cannot be finished by this thread: the honest answer is "not answered yet",
        // never a wait for itself (see onRunnerThread).
        return false;
    }
    // WHETHER THE THREAD IS RUNNING, LEAVING OR JOINED, THE ANSWER IS THE SAME QUESTION: is a handed-over job still in
    // flight? (A joined runner has none, so it answers true at once - not because the thread is gone, but because
    // nothing was left on it.)
    std::unique_lock<std::mutex> lock(loop_->mutex);
    return loop_->done.wait_for(lock, timeout, [this]() { return !loop_->has_request; });
}

void FrameRunner::waitIdle()
{
    if (mode_ == RunnerMode::Inline || onRunnerThread()) {
        return; // inline: nothing was ever handed over; the frame thread: no self-wait
    }
    // NOT GATED ON "IS THERE A THREAD": a stop asked for from the frame thread leaves the last job running while the
    // thread itself still has to be joined, and this is the wait that must not answer "idle" under it (see state).
    std::unique_lock<std::mutex> lock(loop_->mutex);
    loop_->done.wait(lock, [this]() { return !loop_->has_request; });
}

void FrameRunner::run(Job job)
{
    // WAIT FOR WHAT WAS HANDED OVER, whatever the state is by now: a stop landing between the two must not make the
    // caller return before its own job ran (the loop drains the request it was woken for). A job `submit` ran itself
    // is already finished, so only a handed-over one is waited for.
    if (submit(std::move(job))) {
        waitIdle();
    }
}

void FrameRunner::stop()
{
    if (mode_ == RunnerMode::Inline) {
        return;
    }
    {
        std::unique_lock<std::mutex> lock(loop_->mutex);
        const State                  phase = loop_->state.load(std::memory_order_acquire);
        if (phase == State::Stopped) {
            return; // already joined: idempotent
        }
        if (phase == State::Running) {
            // THE INLINE ANSWER LANDS UNDER THE SAME LOCK `submit` DECIDES UNDER (see `accepting` / `submit`): a job
            // submitted from here on runs on the caller's thread, and one already handed over is still run by the loop
            // (it drains the request it was woken for before leaving) - so a job is never accepted and then dropped.
            loop_->state.store(State::Stopping, std::memory_order_release);
            loop_->wake.notify_all();
        }
        if (onRunnerThread()) {
            // A THREAD CANNOT JOIN ITSELF. The loop leaves after the job it is inside; a later stop() from another
            // thread - the pump's destructor, shutdown - performs the join. This handle destroyed HERE detaches
            // instead (see ~FrameRunner): the loop holds its own share of the handshake and finishes on its own terms.
            return;
        }
        if (loop_->joining) {
            // ONE JOINER, AND A SECOND STOPPER WAITS FOR IT: two callers on the same runner must not join one
            // `std::thread` twice. The joiner publishes Stopped under this lock and wakes us here.
            loop_->joined.wait(lock, [this]() { return loop_->state.load(std::memory_order_acquire) == State::Stopped; });
            return;
        }
        loop_->joining = true;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    // A JOINED RUNNER IS AN INLINE ONE (see Loop::state): published under the handshake lock, so a stopper waiting on
    // `joined` sees the state with the flag and a waiter that sees it knows the thread is gone.
    {
        const std::lock_guard<std::mutex> lock(loop_->mutex);
        loop_->state.store(State::Stopped, std::memory_order_release);
        loop_->joining = false;
    }
    loop_->joined.notify_all();
}

RunnerMode FrameRunner::mode() const noexcept
{
    return mode_;
}

std::uint64_t FrameRunner::frames() const
{
    std::lock_guard<std::mutex> lock(loop_->mutex);
    return loop_->frames;
}

std::uint64_t FrameRunner::failures() const
{
    std::lock_guard<std::mutex> lock(loop_->mutex);
    return loop_->failures;
}

bool FrameRunner::busy() const
{
    std::lock_guard<std::mutex> lock(loop_->mutex);
    return loop_->has_request;
}

void FrameRunner::loop(std::shared_ptr<Loop> state)
{
    std::unique_lock<std::mutex> lock(state->mutex);
    while (true) {
        // LEAVING IS AN ASKED-FOR STOP, NOT "SOMETHING OTHER THAN RUNNING": the loop may already be waiting before its
        // constructor publishes `Running`, and it must not read that as a stop (the runner is not visible to anybody yet,
        // so no job can have been handed over either).
        state->wake.wait(lock, [&state]() {
            const State phase = state->state.load(std::memory_order_acquire);
            return state->has_request || phase == State::Stopping || phase == State::Stopped;
        });
        if (!state->has_request) {
            return; // asked to leave, and nothing was in flight
        }
        // The work runs OUTSIDE the lock: the caller only needs to know when it is done, not to watch it happen.
        Job job        = std::move(state->request);
        state->request = Job();
        lock.unlock();
        // THE ONE-IN-FLIGHT HAND-SHAKE IS THE RUNNER'S, so it survives a job that throws: an exception leaving this
        // thread function calls `std::terminate`, and one leaving `has_request` set would block every later submit
        // forever. Who the failure belongs to is the job's business (the engine answers its own frame - see
        // RenderEngine::answerEngineHalf); this is only the guarantee that no job can take the runner down with it.
        //
        // THE JOB MAY RELEASE THE HANDLE THAT STARTED THIS LOOP (see the class's ownership note): everything below
        // is reached through the shared block, never through the handle - which is why the counters and the wake-up
        // of the waiter still happen after a job that destroyed its runner.
        bool failed = false;
        try {
            job();
        }
        catch (...) {
            failed = true;
        }
        // THE CALLER'S CLOSURE IS RELEASED BEFORE THE HANDSHAKE IS TOUCHED AGAIN (`G10`): it may hold the last
        // reference to the object that submitted it (a frame interval holds its engine), and releasing it runs that
        // object's teardown - which asks `stop`, which takes this very lock. Released under the lock, that teardown
        // would deadlock the thread against itself - the one defect this shared block exists to remove.
        job = nullptr;
        lock.lock();
        ++state->frames;
        if (failed) {
            ++state->failures;
        }
        state->has_request = false;
        state->done.notify_all();
    }
}

} // namespace detail

VN_GRAPHICS_NS_END
