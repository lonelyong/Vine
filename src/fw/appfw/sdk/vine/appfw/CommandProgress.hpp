#pragma once

#include "appfw_global.hpp"

#include <type_traits>
#include <utility>

#include <vine/String.hpp>
#include <vine/async/ThreadPoolScheduler.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "OperationProgress.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief Share of one execution's scale its worker call reports into; what the caller does afterwards owns the rest.
 *
 * @details
 * - A command that reads a file or runs a kernel on a worker usually has a second half on the application thread:
 *   installing the result, creating a document, letting the view rebuild and draw once. Without a band of its own
 *   the run reaches 100 % in the worker and then sits there while that half runs, which reads as a hang.
 * - It is an estimate, like every fraction here (`base-progress.md` N5): the worker half is usually dominant, while
 *   a very large result's install can own more. The number is stated once, here, for every command that hops.
 */
inline constexpr double kWorkerStageShare = 0.8;

/**
 * @brief Starts one command's own [0, 1] scale and returns the root scope its stages are carved from.
 *
 * @details
 * - Called once per run, on the application thread, before the hop: it resets the execution's indicator (through
 *   `OperationProgress::scope()`), which is what makes the stages that follow portions of ONE scale instead of two
 *   runs of the bar.
 * - The name becomes the host's stage label; the scope itself carries no name (`OperationProgress::scope()`).
 * - With no host the returned scope is detached and every stage carved from it is inert, so a command keeps one
 *   code path instead of branching around its progress (`G4`).
 *
 * @param progress This execution's progress surface; inert when it has no host.
 * @param label    What the scale starts as; each stage announces its own label.
 * @return The root scope covering the whole [0, 1] scale; inactive when the execution is unobserved.
 */
inline progress::ProgressScope beginOperationProgress(OperationProgress progress, const String& label)
{
    return progress.scope(label, 1.0);
}

/**
 * @brief Carves the worker stage (the first kWorkerStageShare of the scale) out of the operation's scale.
 *
 * @details
 * - Carved HERE, on the application thread that owns @p root: the scope/range graph is single-threaded, and the
 *   worker only takes the already-carved range over, so no thread mutates a graph another thread owns (`G10`).
 *
 * @param root The scope beginOperationProgress() returned.
 * @return The portion the worker call reports into; inert when @p root is detached.
 */
inline progress::ProgressRange workerStage(progress::ProgressScope& root)
{
    return root.next(kWorkerStageShare);
}

/**
 * @brief Opens the install stage: what is left of the operation's scale after the worker stage.
 *
 * @details
 * - The caller keeps the returned scope for the whole application-thread block that follows the worker and lets it
 *   close when that block ends: the bar then reaches 100 % WITH the result, not before it.
 * - The label is written on the host here: the block is synchronous and gives the event loop no turn to repaint, so
 *   an observer that samples during it and a presenter that paints once the command returns read the same stage from
 *   the same field.
 *
 * @param progress This execution's progress surface; inert when it has no host.
 * @param root     The scope beginOperationProgress() returned.
 * @param label    What the bar says while the install runs.
 * @return The install stage's scope; inert when @p root is detached.
 */
inline progress::ProgressScope installStage(OperationProgress progress, progress::ProgressScope& root, const String& label)
{
    // The block is synchronous and gives the event loop no turn to repaint, so an observer that samples during it
    // and a presenter that paints once the command returns must read the same stage field.
    progress.setLabel(label);
    return progress::ProgressScope(root.next(1.0 - kWorkerStageShare), label.as_std_str(), 1.0);
}

/**
 * @brief Runs one callable on a worker thread, handing it a stage of the execution's scale.
 *
 * @details
 * - This is the command layer's bridge between appfw's progress surface and a library's
 *   `vn::progress::ProgressRange` (`appfw-progress.md`): the framework owns the host and hands this execution its
 *   reporting surface, while the command owns the stages of its scale. One helper, so a second command that copies
 *   the moving parts (label, stage, lifetime) is a second answer waiting to drift (`G1`, `G5`).
 * - @p stage is the range the caller carved with workerStage(); the callable CONSUMES it and decides how its own work
 *   divides it. There is no fraction to convert and no stop token to carry: the range's indicator observes the
 *   execution's own stop source, so the callee's cancellation check IS this command's Cancel button (`C5`).
 * - The worker is what makes the bar visible at all: the calling thread is the application thread, and a synchronous
 *   read would keep the event loop from painting the bar or taking the cancel click (`appfw-command-manager.md`).
 *   An empty range (no host) is inert, so the call still runs unobserved.
 *
 * @tparam Work Callable taking a `vn::progress::ProgressRange` and returning the work's result.
 * @param progress    This execution's progress surface; inert when it has no host.
 * @param stage       Portion of the operation's scale this call reports into; inert when there is no host.
 * @param stage_label What the bar says while the call runs.
 * @param work        The work to run on the worker.
 * @return A task completing with the call's result, resumed on the worker that ran it.
 */
template <typename Work>
auto runOnWorker(OperationProgress progress, progress::ProgressRange stage, String stage_label, Work work)
    -> async::Task<std::invoke_result_t<Work, progress::ProgressRange>>
{
    using Result = std::invoke_result_t<Work, progress::ProgressRange>;

    // The coroutine starts on the caller's thread - the application thread - so the label is written where the
    // presenter reads it, before the hop. An unobserved execution's setLabel() is a no-op.
    progress.setLabel(stage_label);

    co_return co_await async::run([stage = std::move(stage), work = std::move(work)]() mutable -> Result {
        return work(std::move(stage));
    });
}

VN_APPFW_NS_END
