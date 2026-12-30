#include "FramePump.hpp"

#include <type_traits>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

FramePump::FramePump() = default;

FramePump::~FramePump()
{
    stop();
}

FramePump::Build::Build(FramePump& pump, EngineFrame& frame) noexcept
  : pump_(&pump)
  , frame_(&frame)
  , previous_(s_building_)
{
    // THE OWNERSHIP IS TAKEN BY claimInterval (it has to be, before the frame value may be handed out), so this
    // constructor only records WHO holds it: every later question - "is the holder me?" - is answered from this
    // thread-local, and the destructor puts back the entry it found.
    s_building_ = &pump;
}

FramePump::Build::~Build()
{
    // THE ONE PLACE THE BUILD'S PHASE ENDS, on every path (an early return, a throwing describe, the ordinary one). A
    // built frame stays open through `answering` (set by submit, cleared by publishAnswer); a prepare never answers, so
    // this store is the whole of its interval. A REFUSED build ends nothing: it never held the phase.
    if (pump_ != nullptr) {
        // THE THREAD-LOCAL IS THIS BUILD'S TO PUT BACK: it recorded the entry it found when it started (a build of
        // ANOTHER pump, or none), so a hook driving another engine leaves the outer entry intact.
        s_building_ = previous_;
        pump_->releaseInterval();
    }
}

void FramePump::releaseInterval() noexcept
{
    // ONLY THE PHASE IS CLEARED HERE: the thread-local belongs to the BUILD that took the interval, which is the object
    // that knows what it displaced (see ~Build) - `takeInterval`'s refused-after-win path on the engine thread owns no
    // build and must not touch it (it never displaced anything: an open build of this pump would have failed the claim).
    {
        const std::lock_guard<std::mutex> gate(phase_mutex_);
        compiling_.store(false, std::memory_order_release);
    }
    interval_cv_.notify_all();
}

bool FramePump::claimInterval() noexcept
{
    // ONE OWNER, AND NO WAITING TO BECOME ONE (see Build): a second entry is refused rather than queued, because a
    // queue of frames is not a pipeline this design has (2.12 / D12) and because a blocked caller here would be the
    // host waiting for the host's own hook. The gate is the same one a pass-table change holds, so "nothing is
    // recording" and "the phase flips" cannot be decided on either side of each other.
    const std::lock_guard<std::mutex> gate(phase_mutex_);
    return !compiling_.exchange(true, std::memory_order_acq_rel);
}

FramePump::Build::Refusal FramePump::takeInterval() noexcept
{
    // ONE ENTRY, TWO REASONS, NAMED BY THE CALLER (see Build): "this thread already builds or answers the frame"
    // is `Reentrant` because the caller's next step would wait for itself; "another thread holds the interval" is
    // `Concurrent` because a second driver is a different mistake. The caller's half is decided BEFORE the claim:
    // the content thread may already have claimed the interval and be waiting for the ANSWER this thread is inside
    // (`claimFrame` sets `compiling_` before its `waitIdle`), and a callback on the engine thread asking then is
    // still the answering thread refusing itself - not a second host thread. The thread-local names an inline build,
    // `onEngineThread()` names a job on the frame thread (Running or Stopping); a thread that is not either can never
    // become the runner thread while it waits here (a mode switch is itself an interval entry).
    if (s_building_ == this || onEngineThread()) {
        return Build::Refusal::Reentrant;
    }
    if (!claimInterval()) {
        return Build::Refusal::Concurrent;
    }
    return Build::Refusal::None;
}

EngineFrame& FramePump::Build::frame() const noexcept
{
    return *frame_;
}

std::uint64_t FramePump::Build::number() const noexcept
{
    const std::uint64_t id = pump_->number_.fetch_add(1U, std::memory_order_acq_rel) + 1U;
    frame_->number         = id;
    return id;
}

FramePump::Build FramePump::enterFrame(const bool number_frame)
{
    // A SECOND FRAME IS REFUSED, NOT QUEUED (see takeInterval): the interval is claimed BEFORE anything is read or
    // moved, so a caller on another thread - and the engine's own thread asking about a frame it is inside - is
    // answered here, and the frame value is only touched by the winner.
    const Build::Refusal refusal = takeInterval();
    if (refusal != Build::Refusal::None) {
        return Build{ refusal };
    }
    // ONE FRAME IN FLIGHT: the previous engine half is finished before this value moves, so a caller cannot queue
    // frames and no two jobs ever touch the publications or the device at once (design 2.12, D12). The wait happens
    // AFTER the claim, so the caller - while holding the interval - can inspect readiness before taking a frame id,
    // and a pass-table change that lands during it is answered Busy at once (the frame is still ANSWERING); the
    // interval itself is already this caller's, which is what makes a second thread's entry a refusal rather than a
    // queue behind this wait. Numbering is the only difference between the claim/start spellings (see Build::number).
    waitIdle();
    if (number_frame) {
        frame_.number = number_.fetch_add(1U, std::memory_order_acq_rel) + 1U;
    }
    return Build{ *this, frame_ };
}

FramePump::Build FramePump::claimFrame()
{
    return enterFrame(false);
}

FramePump::Build FramePump::beginFrame()
{
    return enterFrame(true);
}

FramePump::Build FramePump::beginBuild()
{
    // A PREPARE CLAIMS THE SAME INTERVAL (see takeInterval): it walks the same tables, so the rules - one owner,
    // refused not queued, and never for the thread that is already inside - are one rule, not three.
    const Build::Refusal refusal = takeInterval();
    if (refusal != Build::Refusal::None) {
        return Build{ refusal };
    }
    return Build{ *this, frame_ };
}

FramePump::Build FramePump::beginLifecycle()
{
    // THE INTERVAL IS CLAIMED ONCE THE WAIT HAS ENDED, UNDER THE SAME GATE THE WAIT RETURNED (see waitPhaseGate):
    // a frame arriving after the wait cannot start between "nothing is recording" and "this verb owns the interval",
    // because claimInterval takes the same gate. A reentrant call has no gate to take at all.
    std::optional<std::unique_lock<std::mutex>> gate = waitPhaseGate();
    if (!gate.has_value()) {
        return Build{ Build::Refusal::Reentrant };
    }
    compiling_.store(true, std::memory_order_release);
    return Build{ *this, frame_ };
}

EngineFrame& FramePump::currentFrame() noexcept
{
    return frame_;
}

const EngineFrame& FramePump::currentFrame() const noexcept
{
    return frame_;
}

void FramePump::setAnswering(bool answering) noexcept
{
    {
        const std::lock_guard<std::mutex> gate(phase_mutex_);
        answering_.store(answering, std::memory_order_release);
    }
    if (!answering) {
        interval_cv_.notify_all();
    }
}

bool FramePump::submit(Job job)
{
    // THE ENGINE HALF OWNS THE REST OF THE FRAME (see recording): from here until publishAnswer the shape must stay
    // put, whichever thread runs it. Set before the hand-over so the caller that just returned from frame() sees the
    // frame as open, not merely as "a job the runner may not have picked up yet".
    setAnswering(true);
    try {
        // THE RUNNER IS COPIED, NOT READ TWICE (see runner_): this caller holds the interval, so no mode change can be
        // in flight - and the copy is what a hand-over needs if one ever were.
        const std::shared_ptr<FrameRunner> runner = runner_.load(std::memory_order_acquire);
        if (runner == nullptr) {
            // Inline: the calling thread IS the engine thread, so "hand it over" has nowhere else to go. The answer is
            // complete when this returns - which is what `frame()` reports as Ran.
            job();
            return false;
        }
        return runner->submit(std::move(job));
    }
    catch (...) {
        // A FAILED HAND-OVER LEAVES NOTHING TO ANSWER: the frame was never built, so the phase must not stay closed
        // (a stuck `answering` would refuse every later pass-table change for the life of the engine).
        setAnswering(false);
        throw;
    }
}

void FramePump::waitIdle()
{
    const std::shared_ptr<FrameRunner> runner = runner_.load(std::memory_order_acquire);
    if (runner != nullptr) {
        runner->waitIdle();
    }
}

bool FramePump::wait(std::uint64_t number, std::chrono::milliseconds timeout)
{
    if (number == 0U) {
        return false; // no frame was ever handed out, so nothing can be "answered"
    }
    // A NUMBER THIS PUMP NEVER HANDED OUT IS AN ANSWER, NOT A WAIT: nothing will ever complete it, and a host that
    // asked about a frame that does not exist (a stale id, a caller's own arithmetic) must not burn the timeout - and
    // must not hold up a UI thread for five seconds to learn it (`G4`: "not built" and "not answered yet" are
    // different facts, and an early "no" is the honest answer to the first).
    if (number > number_.load(std::memory_order_acquire)) {
        return false;
    }
    if (completed_.load(std::memory_order_acquire) >= number) {
        return true;
    }
    // A CALL FROM THE THREAD THAT HOLDS THE INTERVAL CANNOT WAIT FOR ITSELF: it is building this frame (a hook or a
    // sink) or answering it on the engine thread, and only it can publish the completion. Same two self-wait guards
    // as the interval (`beginFrame` / `waitPhaseGate`): one rule.
    if (s_building_ == this || onEngineThread()) {
        return false;
    }
    // THE WAIT IS THE PUMP'S COMPLETION CONDITION, NOT THE RUNNER'S IDLE SIGNAL: a numbered frame may still be in its
    // content half (no job handed over yet) or be an inline frame whose answer comes from the calling thread - either
    // way the answer is what completes the wait, and `publishAnswer` stores `completed_` under `mutex_` and wakes
    // here. A runner that is stopped meanwhile has nothing to do with this wait's answer.
    std::unique_lock<std::mutex> lock(mutex_);
    return answer_cv_.wait_for(lock, timeout, [this, number]() { return completed_.load(std::memory_order_acquire) >= number; });
}

std::uint64_t FramePump::lastNumber() const noexcept
{
    return number_.load(std::memory_order_acquire);
}

bool FramePump::threaded() const noexcept
{
    // A PUBLISHED FACT, and the RIGHT one (`G4`): the runner is taken by shared ownership (a mode change may be
    // replacing it) and then ANSWERS FOR ITSELF - "a job handed over now runs on my thread" (see FrameRunner::accepting),
    // not "a runner object is still stored". A runner whose stop was asked for from the engine thread stays stored for
    // the later join while it can no longer take a job, and a pump that answered true there would hand the next frame
    // to a loop that has left.
    const std::shared_ptr<FrameRunner> runner = runner_.load(std::memory_order_acquire);
    return runner != nullptr && runner->accepting();
}

bool FramePump::onEngineThread() const noexcept
{
    // THE CALLER ASKS ABOUT ITSELF, so it is asked of the runner that exists for it: taken by shared ownership, because
    // `RenderEngine::shutdown` is the one caller that asks while another thread may be driving (see stop).
    const std::shared_ptr<FrameRunner> runner = runner_.load(std::memory_order_acquire);
    return runner != nullptr && runner->onRunnerThread();
}

bool FramePump::recording() const
{
    // THE TWO HALVES OF THE INTERVAL (see the header): the content half this thread may be inside, and the engine half
    // somebody else may be running. Both are atomics, so this is answerable from any thread - which is what a shape
    // change from an application's own pool needs.
    return compiling_.load(std::memory_order_acquire) || answering_.load(std::memory_order_acquire);
}

std::unique_lock<std::mutex> FramePump::phaseGate()
{
    return std::unique_lock<std::mutex>(phase_mutex_);
}

std::optional<std::unique_lock<std::mutex>> FramePump::waitPhaseGate()
{
    // A CALL FROM THE INTERVAL'S OWN OWNER CANNOT WAIT FOR ITSELF: an inline hook holds the build, and the engine
    // thread is the answer in flight - both are answered before the wait begins, so neither can park forever.
    if (s_building_ == this || onEngineThread()) {
        return std::nullopt;
    }
    std::unique_lock<std::mutex> gate(phase_mutex_);
    interval_cv_.wait(gate, [this] {
        return !compiling_.load(std::memory_order_acquire) && !answering_.load(std::memory_order_acquire);
    });
    // THE PREDICATE WAS READ UNDER THE GATE EVERY PHASE FLIP TAKES, so nothing can start recording while this gate
    // is held - the caller changes the table under it. The holder is asked once more because the runner can be
    // replaced while this waited (`setThreaded` is an interval entry too).
    if (s_building_ == this || onEngineThread()) {
        return std::nullopt;
    }
    return std::optional<std::unique_lock<std::mutex>>(std::move(gate));
}

FramePump::Build::Refusal FramePump::setThreaded(bool threaded)
{
    // THE MODE IS AN INTERVAL FACT (see the header): it is what a frame asks before it builds ("where does my other
    // half run"), and switching back JOINS the thread an answer runs on - so the switch enters the interval like any
    // other entry and answers the same two refusals. On the engine thread `takeInterval` refuses first, before anything
    // here could try to join the thread it is running on.
    const Build::Refusal refusal = takeInterval();
    if (refusal != Build::Refusal::None) {
        return refusal;
    }
    // THE INTERVAL ENDS WHEN THIS RETURNS, WHICHEVER WAY IT GOES: the same guard a build uses, over the value the last
    // compile filled (nothing is compiled here, so that value is never read).
    const Build lease{ *this, frame_ };
    // THE CURRENT MODE IS THE RUNNER'S OWN ANSWER (see threaded), not "a runner object is stored": a stop asked from
    // the engine thread cannot join itself, so a Stopping/Stopped runner stays stored for its later join while every
    // caller already reads the pump as inline. Counting that object as EngineThread would make `setThreaded(true)`
    // answer Applied while jobs still ran on the caller's thread.
    const std::shared_ptr<FrameRunner> runner = runner_.load(std::memory_order_acquire);
    const bool                         currently_threaded = runner != nullptr && runner->accepting();
    if (threaded) {
        if (currently_threaded) {
            return Build::Refusal::None; // already there
        }
        if (runner != nullptr) {
            // A stopped runner kept for its join is finished and joined before the new one starts: no old job may
            // still be in flight beside the new engine thread. We are not on it here (`takeInterval` refuses the
            // engine thread as Reentrant).
            runner->waitIdle();
            runner->stop();
        }
        // The thread exists only when a host asked for one: an engine that never does allocates nothing and starts
        // nothing, and the inline path stays literally the same code.
        runner_.store(std::make_shared<FrameRunner>(RunnerMode::Threaded), std::memory_order_release);
        return Build::Refusal::None;
    }
    // Back to inline: a frame in flight is finished first (the thread is joined, not detached), so nothing is being
    // answered while the host goes on to describe frames here. The store comes BEFORE the join, so a thread that is
    // waiting (see wait) already sees the inline answer; a waiter that took the old runner by shared ownership finishes
    // on a stopped object, which answers "nothing is in flight" - the truth, since the frame was answered. A stale
    // Stopping runner is drained and joined the same way, so an explicit Inline always leaves no stored runner.
    if (runner != nullptr) {
        runner->waitIdle();
        runner_.store(nullptr, std::memory_order_release);
        runner->stop();
    }
    return Build::Refusal::None;
}

void FramePump::publishAnswer(std::uint64_t number, PresentOutcome outcome, FrameResult result, std::span<const PassCost> pass_costs)
{
    // THE ANSWER LANDS UNDER ONE LOCK AND THE PRESENT WORD IS STORED AFTER IT: a host that polls `presentRecord()`
    // and then reads `frameResult()` / `presentedCamera()` must not observe frame N's word beside frame N-1's answer.
    // Storing the word under `mutex_` after `result_` makes the lock acquisition of the second read the ordering
    // edge that guarantees it sees the same frame. The cost vector is a copy because the frame value it came from
    // is reused by a later frame the moment this one is answered.
    //
    // THE ANSWER CANNOT BE LOST TO THE COST COPY: moving the result is a plain-field move, while copying the costs
    // allocates. That copy is done BEFORE anything published is touched and a failure drops only the per-pass
    // costs: the outcome, the answer and the phase close still land, so waitForFrame and every pass-table change
    // cannot be stranded behind a frame that was answered but never said so (design 2.12, "a frame is always
    // answered").
    static_assert(std::is_nothrow_move_assignable_v<FrameResult>, "publishAnswer must close the frame without allocating");
    std::vector<PassCost> costs;
    try {
        costs.assign(pass_costs.begin(), pass_costs.end());
    }
    catch (...) {
        costs.clear();
    }
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        result_ = std::move(result);
        answered_pass_costs_.swap(costs);
        present_.store((number << 8U) | static_cast<std::uint64_t>(outcome), std::memory_order_release);
    }
    // THE PHASE CLOSES BEFORE THE COMPLETION BECOMES VISIBLE (`setAnswering`): a waiter that returns from the
    // answer must observe the interval already open, and the two locks are never nested - interval waiters take
    // only `phase_mutex_`, frame waiters only `mutex_`. `completed_` is stored LAST, so a returning waiter sees the
    // whole answer (and the release store publishes the result and present word stored above to the fast path).
    setAnswering(false);
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        completed_.store(number, std::memory_order_release);
    }
    // ONE NOTIFICATION PER CONDITION: the interval waiter woke on the phase close, the frame waiter on the answer.
    answer_cv_.notify_all();
}

FrameResult FramePump::result() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return result_;
}

std::vector<PassCost> FramePump::answeredPassCosts() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return answered_pass_costs_;
}

std::uint64_t FramePump::packedPresent() const noexcept
{
    return present_.load(std::memory_order_acquire);
}

void FramePump::stop()
{
    // THE RUNNER IS TAKEN ONCE (see runner_): a waitForFrame from another thread may be holding it at the same moment,
    // and the answer to "is anything in flight" must not depend on which of the two got there first.
    const std::shared_ptr<FrameRunner> runner = runner_.load(std::memory_order_acquire);
    if (runner != nullptr) {
        runner->waitIdle();
        runner->stop(); // a call from the frame thread only asks it to leave (see FrameRunner::stop)
        if (onEngineThread()) {
            // THE JOIN BELONGS TO ANOTHER THREAD: the loop exits after the job it is inside, and the next stop() - from
            // the destructor or from shutdown() on the host's thread - performs it.
            return;
        }
        runner_.store(nullptr, std::memory_order_release);
    }
    // NOTHING IS ANSWERING ANY MORE: the phase this pump owns is left where the next frame may start from, whether the
    // pump was stopped between frames or from its own frame thread (the frame it was inside has been answered by the
    // time its job returned).
    setAnswering(false);
}

} // namespace detail

VN_GRAPHICS_NS_END
