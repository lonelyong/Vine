#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/FrameResult.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/graphics_global.hpp>

#include "EngineFrame.hpp"
#include "FrameRunner.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief THE FRAME PUMP: frame numbers, the one frame in flight, and the answer a host waits for.
 *
 * @details
 * - WHY IT IS NOT IN `RenderEngine` (`G5` / `G12`): a frame's engine half may run on a thread of its own, and everything
 *   that policy needs - the thread, the strict one-in-flight handshake, the completion number, the last answer - is
 *   MECHANISM. It lived in the composition root, so changing the threading policy meant editing the class that also
 *   composes passes, surfaces and diagnostics; here it is one unit whose contract is "where does the second half run,
 *   and how does a host learn it finished".
 * - WHAT IT OWNS: THE ONE `EngineFrame` value (the content half fills it, the hand-over happens in the interval, the
 *   engine half answers it), the monotonic frame number, the PHASE (is a frame being built or answered - see
 *   `recording`), the completion counter `waitForFrame` reads, the `FrameRunner`, and the last answered frame's whole
 *   answer - its outcome, its `FrameResult`, and what each of its passes cost.
 * - ONE VALUE, NOT TWO (`G1` / `G10`): the previous engine half is finished before the next build starts
 *   (`beginFrame` waits idle first), so the content half and the engine half never hold two frames at once. A second
 *   slot would imply an overlap the one-in-flight handshake forbids; the one value is what the frame IS.
 * - WHAT IT DOES NOT OWN: the content half, the engine half, the passes and the device. It hands out a frame value and
 *   accepts a job; building and answering stay in the engine (`G7`: the pump absorbs the threading, it does not take
 *   over the frame).
 * - INLINE IS A REAL MODE, not a fallback: with no thread the runner object does not exist (`setThreaded(false)` stops
 *   and joins it), `submit` runs the job here and answers false, and `wait` answers from the completion condition - so
 *   an engine that never asks for a thread allocates nothing and starts nothing.
 *
 * @warning The job handed to `submit` may run on the pump's thread when the pump is threaded. It must touch only what
 *          the engine half contract names (the frame value it was given, the publications, the device) - see
 *          `graphics-threading.md` 2.12.
 */
class FramePump {
  public:
    /// One frame's engine half, as far as this class is concerned.
    using Job = FrameRunner::Job;

    /**
     * @brief ONE FRAME'S (OR ONE PREPARE'S) BUILD: the interval in which the pass table must not change.
     *
     * @details
     * - WHY IT IS A VALUE AND NOT A FLAG (`G1` / `G10`): "a compile is running" has exactly one owner - the call that
     *   compiled - and every way out of that call ends it: the ordinary return, an early one, and a host hook that
     *   throws out of a pass' `describe`. A guard is the only spelling of that which cannot be forgotten, and its
     *   destructor is the one place the phase is cleared.
     * - WHAT IT DOES NOT COVER: the ENGINE half. Once the value is handed over, the frame is still open - the pass
     *   table must stay put until it is answered - and that half belongs to the pump's own `answering` fact, not to this
     *   object (see `recording`).
     * - IT IS THE ENGINE'S LEASE ON THE SAME INTERVAL THE DEVICE GATES (`G6`). A `FrameGate` lease answers false when
     *   the entry was refused (a call from the thread that already holds it); this guard answers false the same way,
     *   for the two reasons that cannot be resolved by waiting: THIS thread already holds the interval, or ANOTHER
     *   thread does. A second frame is never QUEUED behind the first (design 2.12 / D12) and never RACES it
     *   (`graphics-threading.md` 2.17).
     * - IT IS THE LEASE EVERY INTERVAL VERB TAKES, not only a frame's: a thread-mode change replaces the fact a frame
     *   asks before it builds, so `setThreaded` enters the same interval and answers the same two refusals.
     */
    class Build {
      public:
        /**
         * @brief Why a build was not entered (`refusal()` answers it; an owning build answers #None).
         */
        enum class Refusal : std::uint8_t
        {
            None,       ///< The build owns the interval.
            Reentrant,  ///< THIS thread holds it already (a hook or a diagnostic sink driving the same engine).
            Concurrent, ///< ANOTHER thread holds it: the interval has one owner, so the entry is refused.
        };

        Build(const Build&)            = delete;
        Build& operator=(const Build&) = delete;

        /** @brief Ends the build: the phase is cleared only when this build actually held it. */
        ~Build();

        /** @brief Answers whether this build OWNS the interval; false means the entry was refused. */
        explicit operator bool() const noexcept
        {
            return pump_ != nullptr;
        }

        /** @brief Gets why the entry was refused (#None when this build owns the interval). */
        Refusal refusal() const noexcept
        {
            return pump_ != nullptr ? Refusal::None : refusal_;
        }

        /** @brief Gets the frame value this build fills.
         *
         * @pre `*this` - a refused build names no value (call it only where the guard is true).
         */
        EngineFrame& frame() const noexcept;

        /**
         * @brief Numbers the frame value this build holds and returns its id (see beginFrame / claimFrame).
         *
         * @details
         * - THE NUMBER IS TAKEN WHEN THE FRAME IS ACTUALLY DRIVEN, not when the interval is merely claimed: a caller
         *   that claims the interval, checks something and declines does not consume a frame id. Calling this once
         *   is part of starting a frame; a build that never calls it leaves the frame value unnumbered.
         *
         * @pre `*this` - the build owns the interval and has not been numbered already.
         * @return The frame id (monotonic from 1).
         */
        std::uint64_t number() const noexcept;

      private:
        friend class FramePump;

        /** @brief Takes ownership of @p pump's interval, over @p frame (called by beginFrame / beginBuild). */
        Build(FramePump& pump, EngineFrame& frame) noexcept;

        /** @brief Answers a refused entry (called by beginFrame / beginBuild). */
        explicit Build(const Refusal refused) noexcept
          : refusal_(refused)
        {}

        FramePump*   pump_{ nullptr };
        EngineFrame* frame_{ nullptr };
        /// The pump this thread already owned when this build started: restored when it ends, so a hook that drives
        /// ANOTHER engine leaves the outer build's ownership intact.
        const FramePump* previous_{ nullptr };
        Refusal          refusal_{ Refusal::None };
    };

    /** @brief Creates an inline pump with one empty frame value (no thread, no frame built). */
    FramePump();

    /** @brief Stops the thread (if any) and joins it. */
    ~FramePump();

    FramePump(const FramePump&)            = delete;
    FramePump& operator=(const FramePump&) = delete;

  public:
    /**
     * @brief Claims the frame interval and waits for the frame in flight, WITHOUT numbering the frame value.
     *
     * @details
     * - THE TWO STEPS A FRAME ENTRY NEEDS SEPARATED (`G1` / `G4`): a frame must decide "will I really drive this
     *   engine?" (device attached, initialized, session present) while holding the interval - otherwise a shutdown
     *   or device change can land between the readiness check and the claim - and only a frame it will drive takes
     *   a frame id. A caller that claims and declines lets the guard release the interval without consuming a
     *   number; a caller that proceeds calls `Build::number()` and then builds the frame.
     * - Same one-in-flight wait as `beginFrame`: the previous engine half is finished before this value is handed
     *   out, so the two halves never touch the frame value at once.
     *
     * @return The build that owns the interval (no frame number yet), or an empty build when another thread, or
     *         this one, already holds the interval.
     */
    [[nodiscard]] Build claimFrame();

    /** @brief Waits for the frame in flight, then numbers the one frame value and marks this session as RECORDING.
     *
     * @details
     * - ONE FRAME IN FLIGHT (design 2.12, D12): the previous engine half is finished before this value is handed out,
     *   so a caller never queues frames and the two halves never touch one frame at once. That wait happens BEFORE the
     *   phase is entered, so a pass-table change landing during it is answered at once (see `recording`) rather than held.
     * - The number is taken HERE, monotonic from 1: it names the frame in `waitForFrame`, and it is what the answer's
     *   `PresentRecord` carries. It is atomic because a host may read `frameNumber()` from a thread that does not
     *   drive frames (a HUD, a benchmark), which is also what lets `wait` tell "not answered yet" from "never built".
     *
     * @return The build this frame fills - its value, and the interval the pass table must not change in - or an
     *         EMPTY build when another thread, or this one, already holds that interval (see `refusal`). The interval
     *         ends when the guard goes out of scope; the frame itself stays open until it is answered.
     */
    [[nodiscard]] Build beginFrame();

    /** @brief Marks this session as RECORDING without handing out a frame: a verb that walks the tables, not a frame.
     *
     * @details
     * - A PREPARE WALKS THE SAME TABLES A FRAME DOES (see RenderEngine::prepare): it compiles, resolves transients and
     *   describes every pass, so a pass-table change landing inside it corrupts exactly what a change during `frame()`
     *   would. The one difference is that nothing will be answered, so the interval ends with the guard.
     * - A TEARDOWN TAKES THE SAME LEASE (see RenderEngine::shutdown): releasing the transients and detaching the
     *   surface under a frame - built or answered on any thread - is the same corruption, and the frame value below is
     *   simply one the caller does not read.
     *
     * @return The build, over the value the last compile filled (see currentFrame), or an EMPTY build when the
     *         interval is already held (see `refusal`).
     */
    [[nodiscard]] Build beginBuild();

    /**
     * @brief Takes the interval for a lifecycle verb that WAITS for a frame in flight (`RenderEngine::setDevice`).
     *
     * @details
     * - TWO HALVES, ONE LEASE: a device swap releases what both halves use (the driver the engine thread executes
     *   through, the session guard the content thread compiles under), so it waits until neither a build nor an answer
     *   is outstanding and then claims the interval for its whole mutation - a frame that arrives while the swap is in
     *   progress is refused like any other concurrent entry, never half-swapped.
     * - WAITING IS ONLY LEGAL FROM A THREAD THAT DOES NOT HOLD THE INTERVAL: a call from inside a frame (a hook, a
     *   diagnostic sink on the frame thread) or from the engine thread would wait for itself, so it is answered with
     *   #Build::Refusal::Reentrant and nothing is taken.
     *
     * @return The build lease, or a refused build whose `refusal()` is #Build::Refusal::Reentrant.
     */
    [[nodiscard]] Build beginLifecycle();

    /** @brief Gets the one frame value the last compile filled (the one `frameDescription` answers). */
    EngineFrame& currentFrame() noexcept;

    /** @brief Gets the one frame value the last compile filled (const). */
    const EngineFrame& currentFrame() const noexcept;

    /** @brief Hands the engine half to the engine thread, or runs it here when there is none.
     *
     * @details
     * - THE ANSWER SAYS WHERE IT RAN (`G4`): true when `submit` handed the job to the engine thread, false when it ran
     *   here before returning (inline mode, or a runner a stop has left). That is the one fact a frame's
     *   `Submitted` / `Ran` outcome needs, so no caller has to ask `threaded()` and then hand over - the hand-over
     *   itself answers.
     *
     * @param job What to run; it must be safe on the pump's thread.
     * @return true when the job was handed to the engine thread; false when it already ran on the calling thread.
     */
    bool submit(Job job);

    /** @brief Waits until the frame in flight finished (no-op inline). */
    void waitIdle();

    /** @brief Waits until frame @p number has been answered.
     *
     * @details
     * - THE WAIT IS ON THE PUMP'S COMPLETION CONDITION, NOT ON THE RUNNER: a frame number is handed out when its
     *   content half starts, so another thread may wait for it while the content half is still building or while the
     *   engine half answers it - and the wait ends at the one moment `publishAnswer` publishes that frame's answer.
     *   Piggybacking on the runner's "nothing in flight" signal answered false for a numbered frame whose engine half
     *   had not been submitted yet (the content half window), and could never wait for an inline frame's answer.
     * - A WAIT FROM INSIDE THE FRAME BEING BUILT OR ANSWERED CANNOT WAIT FOR ITSELF and answers false at once: the
     *   content thread holding this pump's build (a hook or a sink) and the engine thread answering it are the same
     *   two self-wait guards the interval uses (`G1`: one rule).
     *
     * @param number  Frame id (see beginFrame).
     * @param timeout How long to wait.
     * @return true when that frame has been answered, false on timeout (or when it was never built, or from the
     *         thread that is building/answering it).
     */
    bool wait(std::uint64_t number, std::chrono::milliseconds timeout);

    /** @brief Gets the id of the last frame this pump handed out (0 before the first one). */
    std::uint64_t lastNumber() const noexcept;

    /** @brief Gets whether a job handed over now runs on the engine thread (false: it runs on the caller's).
     *
     * @details
     * - THE FACT A FRAME READS to decide where its other half runs, and it is the RUNNER's own answer (`accepting`), not
     *   "a runner object is still stored": a stop asked for from the engine thread cannot join itself, so the object
     *   stays for the later join while its loop can no longer take a job - and a pump that kept answering true there
     *   would hand the next frame to a loop that had left.
     *
     * @return true when the thread exists and no stop was asked for.
     */
    bool threaded() const noexcept;

    /**
     * @brief Answers whether the CALLING thread is the engine thread (false inline, and false on every other thread).
     *
     * @details
     * - WHAT THE INTERVAL ASKS AFTER IT IS CLAIMED (see takeInterval): a frame asked from inside a frame would wait for
     *   the frame it is inside (see `beginFrame`), so the question has one owner - this pump, which is the class that
     *   knows where the engine half runs.
     *
     * @return true when the frame thread is the caller.
     */
    bool onEngineThread() const noexcept;

    /**
     * @brief Answers whether a frame or a prepare is being BUILT or ANSWERED: the interval the pass table is fixed in.
     *
     * @details
     * - TWO FACTS, ONE ANSWER (`G1`): `compiling` - the content half is running on the thread that called
     *   frame/prepare - and `answering` - a frame was handed to the engine thread and nobody has answered it yet. The
     *   first is what the runner cannot see: inline there is no runner at all, and in threaded mode it ends before the
     *   job is even submitted. A gate that asked the runner alone therefore let a pass-table change into the compile, which
     *   is the half of the frame that reads the table a change edits (C20 used to say "a frame in flight" and only
     *   half of it was checked).
     * - READ FROM ANY THREAD, because a pass-table change may land from one that does not drive frames (an application pool
     *   assembling content beside a paint loop). Both facts are atomics, and neither is derived from `runner_` - that
     *   pointer is replaced by the thread that switches mode.
     *
     * @return true while a build or an answer is outstanding.
     */
    bool recording() const;

    /**
     * @brief Takes the gate a PASS-TABLE CHANGE holds while it decides and applies (see recording).
     *
     * @details
     * - WHY ONE LOCK AT ALL: "nothing is recording, so the pass table may change" and "this session is recording now" are
     *   two statements made by two threads; with no lock around both, the first can be decided while the session is idle
     *   and the change applied while the compile walks the table it edits. The gate closes that window by making the
     *   DECISION and the CHANGE one critical section, against the one that flips the phase.
     * - NEVER HELD FOR A COMPILE: a change is short and a compile is not, so a frame start waits for the former at
     *   most. This is why it is a lock and not "wait for the frame" - a change is refused (Busy), never queued.
     *
     * @return The gate, held for as long as the guard lives.
     */
    [[nodiscard]] std::unique_lock<std::mutex> phaseGate();

    /**
     * @brief Takes the gate a pass-table change holds, WAITING for the frame interval to close first.
     *
     * @details
     * - THE WAITING FORM OF phaseGate(): a change that must land (a chain commit, a view resize) asks here and gets
     *   the gate held with nothing recording (see `recording`). The wait and the change are still ONE critical
     *   section: the next `claimInterval` takes the same gate, so no frame can start between them.
     * - IT WAITS ON THE CONDITION A LIFECYCLE VERB WAITS ON: no build and no answer outstanding, notified by
     *   `releaseInterval` and `publishAnswer`. That is the wait a UI call is allowed to take (`graphics-threading.md`
     *   R8: the previous frame's engine half), with no timeout - a slow frame is still a frame the change must not
     *   land in.
     * - A CALL FROM THE INTERVAL'S OWN HOLDER CANNOT WAIT FOR ITSELF: a build on this thread (`s_building_ == this`:
     *   an inline frame, a prepare, a hook or a sink it calls) or an answer running on the frame thread is answered
     *   with nothing at once, as `beginLifecycle` refuses a reentrant entry. The caller answers that as the refusal
     *   it is (`engine.pass.changed_during_frame`).
     *
     * @return The gate, held; or nothing when the calling thread itself holds the interval.
     */
    [[nodiscard]] std::optional<std::unique_lock<std::mutex>> waitPhaseGate();

    /**
     * @brief Chooses where the engine half runs: an INTERVAL VERB, answered with the same two refusals a frame gets.
     *
     * @details
     * - WHY IT TAKES THE INTERVAL (`G4` / `G6`): what it changes is the fact a frame asks before it builds ("where does
     *   my other half run"), and switching back ends by JOINING the thread - so it is one of the entries the interval
     *   orders, exactly as `frame()` and `prepare()` are. Before it did, the write to `runner_` happened beside the
     *   reads `frame()` / `wait()` / `onEngineThread()` make of it: a data race on a `unique_ptr`, not a refusal.
     * - TWO REFUSALS, THE SAME SPELLINGS AS EVERY OTHER ENTRY: #Build::Refusal::Reentrant is a call from the thread
     *   that already holds the interval (the engine thread's own frame cannot be joined from inside it - see
     *   FrameRunner::stop), #Build::Refusal::Concurrent one from another host thread while a frame is built. Both leave
     *   the mode untouched; #Build::Refusal::None means it was applied (or already was that mode).
     * - It USED to be a silent no-op, which made "I asked for a thread and did not get one" indistinguishable from "it
     *   is on a thread already" (`G4`: a verb that can fail says so, and the caller decides whether to report it).
     * - A STOPPED RUNNER KEPT FOR ITS JOIN IS INLINE, NOT ENGINE-THREAD: the current mode is the runner's own
     *   `accepting()` answer (see threaded), not "a runner object is stored". Asking for EngineThread while such a
     *   stale runner is stored drains and joins it first, then starts the new thread; asking for Inline on one joins
     *   it too, so an explicit Inline always leaves no stored runner.
     *
     * @param threaded Where the engine half runs.
     * @return #Build::Refusal::None when the mode is now @p threaded; otherwise why the entry was refused, unchanged.
     */
    [[nodiscard]] Build::Refusal setThreaded(bool threaded);

    /**
     * @brief Publishes ONE answered frame: the picture's fate, its whole answer, and the completion a host waits for.
     *
     * @details
     * - ONE CALL, ONE MOMENT (`G1` / `G4`): three facts travel with an answer - what became of the picture (the packed
     *   word `presentRecord` reads), what the frame consisted of and what each of its passes cost (`result` /
     *   `answeredPassCosts`), and that it is answered at all (`waitForFrame`). Publishing them from three calls let a
     *   host that polls WITHOUT waiting read one frame's picture beside the previous frame's numbers; they are
     *   published here, in that order, and the completion is the last (so a wait that returned sees all of it).
     * - IT CLOSES THE FRAME EVEN WHEN THE COST COPY CANNOT ALLOCATE: the costs are copied before anything published
     *   is touched and an allocation failure drops only the per-pass costs - the outcome, the answer and the phase
     *   close still land, so `waitForFrame` and pass-table changes cannot be stranded behind an answered frame.
     * - ONE PUBLICATION MOMENT, TWO SEQUENTIAL STEPS (`G1` / `G4`): the answer, its costs and the packed present word
     *   land under `mutex_`; the present word is stored after the answer so a reader that observes a new
     *   `presentRecord()` frame and then reads `frameResult()` / `presentedCamera()` acquires `mutex_` and sees the
     *   same frame's answer, never the previous frame's numbers beside the new id. The phase then closes through
     *   `setAnswering(false)`, and only after that is the completion counter stored under `mutex_` - so the answer
     *   lock is never nested under the phase gate, a waiter that returns sees the whole answer, and the interval is
     *   already open (the phase cannot close while holding `mutex_`; see the map in `.ai/design/graphics-threading.md`
     *   2.25).
     * - The costs are copied: they live on a frame value the next frame reuses.
     *
     * @param number     The frame this answers (see beginFrame).
     * @param outcome    What became of its picture.
     * @param result     What it consisted of and reported.
     * @param pass_costs What each of its passes cost, in pass-table order (see detail::PassCost).
     */
    void publishAnswer(std::uint64_t number, PresentOutcome outcome, FrameResult result, std::span<const PassCost> pass_costs);

    /** @brief Gets the last answered frame's whole answer. */
    FrameResult result() const;

    /** @brief Gets the last answered frame's per-pass cost, in pass-table order (empty before the first answer).
     *
     * @details
     * - A COPY, taken under the lock: the numbers belong to a frame whose value the pump reuses, so a reader never
     *   holds a handle on storage the next frame overwrites.
     *
     * @return The answered frame's costs (see detail::PassCost).
     */
    std::vector<PassCost> answeredPassCosts() const;

    /** @brief Gets the last answered frame's outcome word (`frame << 8 | outcome`). */
    std::uint64_t packedPresent() const noexcept;

    /** @brief Stops the thread and joins it (idempotent; the pump becomes inline).
     *
     * @details
     * - CALLED FROM THE ENGINE THREAD it only asks the loop to leave: a thread cannot join itself, so the join happens
     *   in the next stop() from another thread (the destructor, `shutdown()`), which is also the only safe place for
     *   it.
     * - THE PUMP IS INLINE FROM THE MOMENT THE STOP IS ASKED FOR, on every path: `threaded()` reads the runner's own
     *   answer (`FrameRunner::accepting`), which is false even while the loop is still finishing its last job. That is
     *   the difference between "a runner object is stored for the join" and "a job handed over now runs on it".
     */
    void stop();

  private:
    /// The ONE frame value: the content half fills it, the hand-over happens in the interval, the engine half answers
    /// it (see the class note: one frame in flight means one value).
    EngineFrame frame_{};
    /// How many frames this pump has handed out (monotonic; 0 before the first one). Atomic because a host reads
    /// `frameNumber()` from threads that do not drive frames, and because `wait` compares against it.
    std::atomic<std::uint64_t> number_{ 0 };
    /// The content half of a frame or prepare is running on the thread that called it (see Build). Written only under
    /// `phase_mutex_` and only after `claimInterval` won it, so "who holds the interval" is this flag plus the
    /// thread-local below.
    std::atomic<bool> compiling_{ false };
    /// THE PHASE INVARIANT: every write to `compiling_` and `answering_` happens under `phase_mutex_`; every
    /// true -> false transition notifies `interval_cv_` after it is stored. `recording()` reads the two flags
    /// lock-free only as a fast predicate for a caller that re-checks under the gate (`waitPhaseGate` /
    /// `phaseGate`), never as the decision itself.
    /// The pump THIS thread is building on (null when none): thread-local because the question "is the holder ME?"
    /// is about the caller, and the flag above says nothing about it. Same idiom as `FrameGate`'s entry stack, built
    /// without a lock and without an `atomic<std::thread::id>` (whose generic implementation may spin).
    inline static thread_local const FramePump* s_building_{ nullptr };
    /**
     * @brief Claims the interval and waits for the previous answer, then numbers the frame value when @p number_frame.
     *
     * @details
     * - ONE ENTRY BODY FOR `claimFrame` AND `beginFrame`: the refusal, the claim and the wait for the previous answer
     *   stay in one order, and numbering is the only difference (`Build::number` for the caller that decides later).
     *
     * @param number_frame Whether this entry numbers the frame value and consumes a frame id now.
     * @return The build owning the interval, or an empty build with its refusal.
     */
    [[nodiscard]] Build enterFrame(bool number_frame);

    /**
     * @brief Takes the interval for the calling thread without waiting; false when this thread or another already holds it.
     */
    [[nodiscard]] bool claimInterval() noexcept;
    /**
     * @brief Takes the interval for a build (or another interval verb), or answers why the entry was refused with nothing taken. #Build::Refusal::None means
     *   the CALLER now holds it and must release it (see Build).
     */
    [[nodiscard]] Build::Refusal takeInterval() noexcept;
    /**
     * @brief Ends the calling thread's ownership of the interval (the one place `compiling_` is cleared; see ~Build).
     */
    void releaseInterval() noexcept;
    /// A frame was submitted to its engine half and has not been answered yet (set by submit, cleared by publishAnswer).
    std::atomic<bool> answering_{ false };
    /**
     * @brief Flips `answering_` under `phase_mutex_`, waking interval waiters when the answer closes.
     *
     * @details
     * - ONE DOOR FOR THE ANSWER PHASE (`G1` / `G6`): `submit` opens it, `publishAnswer` / `stop` / a failed
     *   hand-over close it - all under the same gate every `compiling_` write takes, so a reader deciding the
     *   table is quiet cannot pass a phase flip in either direction. The notification happens after the store and
     *   outside the gate, so a waiter that wakes always observes the closed phase.
     *
     * @param answering Whether an engine half is outstanding (true) or has been answered/abandoned (false).
     */
    void setAnswering(bool answering) noexcept;
    /// The gate a pass-table change holds across its decision and its change, against the phase flip that starts a build.
    mutable std::mutex phase_mutex_;
    /// Wakes a lifecycle verb waiting for the interval (see beginLifecycle); notified when a build or answer ends.
    std::condition_variable interval_cv_;
    /// The id of the last frame whose engine half finished (read by wait).
    std::atomic<std::uint64_t> completed_{ 0 };
    /// Where the engine half runs; null means inline - the thread exists only when a host asked for one. PUBLISHED BY
    /// SHARED OWNERSHIP because "where does my other half run" is read from threads that do not hold the interval
    /// (`wait`, `threaded`, `onEngineThread`) while the thread that does may replace it: a caller takes the object, and
    /// a mode change ends on a runner a waiter still owns instead of freeing one underneath it.
    std::atomic<std::shared_ptr<FrameRunner>> runner_{};
    /// The last answered frame's id and picture outcome, packed into one word so both halves are read without tearing.
    /// Stored under `mutex_` with the answer (after it) and read lock-free, so observing a new word then reading
    /// `result()` sees that frame's answer.
    std::atomic<std::uint64_t> present_{ 0 };
    /// The last answered frame's whole answer (see FrameResult), its per-pass cost, and the lock a host reads them under.
    /// `answer_cv_` waits on this lock's completion condition (`completed_` is stored under it; `wait`'s fast path
    /// reads `completed_` without it).
    mutable std::mutex    mutex_;
    FrameResult           result_;
    std::vector<PassCost> answered_pass_costs_;
    /// Wakes a thread waiting for frame @p number (`wait`); notified by `publishAnswer` under `mutex_`.
    std::condition_variable answer_cv_;
};

} // namespace detail

VN_GRAPHICS_NS_END
