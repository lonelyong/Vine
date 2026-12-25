#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

#include "FrameRunner.hpp"

using vn::graphics::detail::FrameRunner;
using vn::graphics::detail::RunnerMode;

TEST(FrameRunnerReentryTest, AJobThatWaitsForItselfAnswersInsteadOfHanging)
{
    // A FRAME CANNOT WAIT FOR ITSELF (design graphics-threading.md 2.12). `waitIdle` / `wait` exist for the thread that
    // is NOT the engine thread; asked from the job itself they used to block on `has_request_`, which only that job can
    // clear - a hang with no timeout and no diagnostic. A hook or a diagnostic sink driving the same engine reaches
    // exactly this state, so the answer is "not answered yet", at once.
    FrameRunner runner{ RunnerMode::Threaded };

    std::atomic<bool> asked_inside{ false };
    std::atomic<bool> waited_inside{ true };
    std::atomic<bool> ran_inside{ false };
    runner.submit([&]() {
        runner.waitIdle(); // without the guard this never returns: the job waits for its own completion
        waited_inside = runner.wait(std::chrono::milliseconds(0));
        asked_inside  = true;
        ran_inside    = true;
    });

    // The test thread is NOT the engine thread, so its own wait is the ordinary one - and it completes only because the
    // job answered instead of waiting for itself.
    EXPECT_TRUE(runner.wait(std::chrono::milliseconds(5000))) << "the job finished; a self-wait would have hung here";
    EXPECT_TRUE(asked_inside.load()) << "the job reached the question";
    EXPECT_TRUE(ran_inside.load()) << "and ran to its end";
    EXPECT_FALSE(waited_inside.load()) << "the frame the job is inside is not 'answered' - the honest answer is false";

    runner.stop();
    EXPECT_FALSE(runner.busy());
}

TEST(FrameRunnerReentryTest, AStopAskedFromTheFrameThreadLeavesTheJoinToAnotherThread)
{
    // A THREAD CANNOT JOIN ITSELF. `stop()` from the job asks the loop to leave (stopping_ is set, so it exits after the
    // job) and returns; the join happens in the next stop() from another thread - which is what the pump's destructor
    // and shutdown() do. Without this the call from the job is a self-join: `std::system_error` or a terminate.
    FrameRunner runner{ RunnerMode::Threaded };

    std::promise<void> asked;
    std::future<void>  asked_future = asked.get_future();
    runner.submit([&runner, &asked]() {
        runner.stop(); // asked from the frame thread: returns, does not join itself
        asked.set_value();
    });
    ASSERT_EQ(asked_future.wait_for(std::chrono::seconds(5)), std::future_status::ready)
        << "the job's own stop() returned instead of joining its thread";
    runner.stop(); // the join, from a thread that is not the frame thread
    EXPECT_FALSE(runner.busy());
    runner.stop(); // idempotent
}

TEST(FrameRunnerReentryTest, AHandleReleasedOnTheFrameThreadDetachesInsteadOfTerminating)
{
    // A FRAME INTERVAL HOLDS ITS ENGINE ALIVE, so the engine's LAST reference can be released by the job itself (design
    // graphics-threading.md 2.21). The handle is then destroyed on the very thread it drives - and a joinable
    // `std::thread` destructor is a `std::terminate`, which is what a teardown from its own frame used to be. The
    // answer is a DETACH: the loop owns the handshake block, so it still clears the request and wakes its waiter, and
    // then leaves on its own terms.
    std::promise<void> handed_over;
    std::future<void>  handed_over_future = handed_over.get_future();
    std::promise<void> job_done;
    std::future<void>  job_finished = job_done.get_future();
    auto               runner       = std::make_shared<FrameRunner>(RunnerMode::Threaded);

    std::atomic<bool> destroyed_inside{ false };
    std::atomic<bool> woken_after{ false };
    runner->submit([&]() {
        // THE HAND-OVER HAS RETURNED before anything is destroyed, so this test cannot race `submit`'s own last
        // statement (a real interval has the same ordering: the frame is released long after its call returned).
        handed_over_future.wait();
        runner.reset(); // THE LAST HANDLE: `~FrameRunner` runs here, on the frame thread
        destroyed_inside = true;
        // PUBLISH THE LAST OBSERVATION BEFORE WAKING THE WAITER: the waiter returns as soon as job_done is ready, so
        // a store after set_value() raced the assertion (TSan / timing).
        woken_after = true;
        job_done.set_value();
    });
    handed_over.set_value();

    EXPECT_EQ(job_finished.wait_for(std::chrono::seconds(5)), std::future_status::ready)
        << "the job ran to its end after destroying the runner it was running on";
    EXPECT_TRUE(destroyed_inside.load()) << "the destruction really happened on the frame thread";
    EXPECT_TRUE(woken_after.load()) << "the loop's own epilogue (request cleared, waiter woken) still ran";
    EXPECT_EQ(runner, nullptr);
}

TEST(FrameRunnerReentryTest, ARunnerAStopHasLeftRunsTheNextJobOnTheCaller)
{
    // A stop asked from the frame thread cannot join itself, so the loop leaves after its last job - but
    // the runner used to keep advertising a live thread (`live_` was cleared only by the join from another thread).
    // `submit` then took the threaded branch and handed the job to a loop that had exited: accepted, never run, and
    // `has_request_` stayed set, so every later submit (and `waitIdle`) blocked for ever. "Where does my job run" is ONE
    // fact now (`accepting()`), and it answers "here" from the moment the stop is asked for.
    FrameRunner runner{ RunnerMode::Threaded };

    std::atomic<bool> accepting_inside{ true };
    std::atomic<bool> frame_thread_inside{ false };
    std::promise<void> stopped;
    std::future<void>  stopped_future = stopped.get_future();
    runner.submit([&]() {
        runner.stop(); // asked from the frame thread: returns, the loop leaves after this job
        accepting_inside     = runner.accepting();
        frame_thread_inside  = runner.onRunnerThread();
        stopped.set_value();
    });
    ASSERT_EQ(stopped_future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_TRUE(runner.wait(std::chrono::milliseconds(5000))) << "the job in flight finished";
    EXPECT_TRUE(frame_thread_inside.load()) << "the thread is still the frame thread while it finishes its last job";
    EXPECT_FALSE(accepting_inside.load()) << "the loop takes no new job from the moment the stop is asked for";

    // THE ZOMBIE ITSELF: the job submitted now must RUN (on this thread), not be handed to a loop that has left.
    std::atomic<bool> ran{ false };
    runner.submit([&ran]() { ran = true; });
    EXPECT_TRUE(ran.load()) << "a job a stop has left is run on the caller, not dropped";
    EXPECT_TRUE(runner.wait(std::chrono::milliseconds(0))) << "and nothing is left in flight";
    EXPECT_FALSE(runner.busy());
    EXPECT_EQ(runner.frames(), 2U);

    runner.stop(); // the join the frame thread could not do
    EXPECT_FALSE(runner.accepting());
    EXPECT_EQ(runner.mode(), RunnerMode::Threaded) << "the mode is a lifetime decision; only the thread is gone";
}

/*
 * @brief Several callers stopping one runner join its thread ONCE, and none returns before the job in flight ends.
 *
 * `stop()` is an idempotent verb, but "call it twice" was only safe in sequence: two threads reaching it together both
 * saw a joinable thread and both called join. One caller now claims the join and publishes Stopped; the other waits
 * for that publication and returns with the thread gone.
 */
TEST(FrameRunnerReentryTest, TwoCallersStoppingOneRunnerShareTheSingleJoin)
{
    FrameRunner             runner{ RunnerMode::Threaded };
    std::mutex              gate;
    std::condition_variable changed;
    bool                    entered = false;
    bool                    release = false;
    const bool              handed_over = runner.submit([&]() {
        std::unique_lock<std::mutex> lock(gate);
        entered = true;
        changed.notify_all();
        changed.wait(lock, [&]() { return release; });
    });
    ASSERT_TRUE(handed_over) << "the job is on the engine thread";
    {
        std::unique_lock<std::mutex> lock(gate);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&]() { return entered; })) << "the job is running";
    }

    std::atomic<int> stopped{ 0 };
    std::thread      first([&]() {
        runner.stop();
        stopped.fetch_add(1);
    });
    std::thread second([&]() {
        runner.stop();
        stopped.fetch_add(1);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(stopped.load(), 0) << "both stoppers wait for the job in flight, and only one owns the join";

    {
        const std::lock_guard<std::mutex> lock(gate);
        release = true;
    }
    changed.notify_all();
    first.join();
    second.join();
    EXPECT_EQ(stopped.load(), 2) << "the second stopper returned only after the join published Stopped";
    EXPECT_FALSE(runner.accepting());

    std::atomic<bool> ran{ false };
    const bool        handed_after = runner.submit([&ran]() { ran = true; });
    EXPECT_FALSE(handed_after) << "a stopped runner hands nothing to the thread";
    EXPECT_TRUE(ran.load()) << "the job ran on the caller's thread";
}
