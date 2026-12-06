#pragma once

#include <type_traits>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/async/ThreadPoolScheduler.hpp>
#include <vine/progress/ProgressRange.hpp>

#include <meshstudio/kit/Operation.hpp>

namespace meshstudio
{

/**
 * @brief Share of one command's progress scale its worker call reports into; the install stage owns the rest.
 *
 * @details
 * - The install stage is what the command does on the application thread AFTER the worker returned: create or install
 *   the document, show it, build the view's scene and draw the first frame. Without a band of its own the run reached
 *   100 % in the worker and then sat there while that work ran, which reads as a hang on a large model.
 * - It is an estimate, like every fraction here (`meshstudio.md` N10): the read is usually the dominant half, while a
 *   huge model's scene build can own more. The number is stated once, here, for every command that hops.
 */
inline constexpr double kWorkerStageShare = 0.8;

/**
 * @brief Starts one command's own [0, 1] scale and returns the root scope its stages are carved from.
 *
 * @details
 * - Called once per run, on the application thread, before the hop: it resets the execution's indicator (through
 *   `OperationProgress::scope()`), which is what makes the stages that follow portions of ONE scale instead of two
 *   runs of the bar.
 * - The name follows `OperationProgress::scope()`'s rule: it becomes the host's stage label, and the scope itself
 *   carries no name.
 * - With no host the returned scope is detached and every stage carved from it is inert, so a command keeps one code
 *   path instead of branching around its progress.
 *
 * @param progress This execution's progress surface; inert when it has no host.
 * @param label    What the scale starts as; each stage announces its own label.
 * @return The root scope covering the whole [0, 1] scale; inactive when the execution is unobserved.
 */
inline vn::progress::ProgressScope beginOperationProgress(vn::appfw::OperationProgress progress, const vn::String& label)
{
    // An unobserved execution returns the inert scope, so the command keeps one code path: the surface hides the
    // one-shot ProgressRange exactly as it does for a live host.
    return progress.scope(label, 1.0);
}

/**
 * @brief Carves the worker stage (the first kWorkerStageShare of the scale) out of the operation's scale.
 *
 * @details
 * - Carved HERE, on the application thread that owns @p root: the scope/range graph is single-threaded, and the worker
 *   only takes the already-carved range over, so no thread mutates a graph another thread owns.
 *
 * @param root The scope beginOperationProgress() returned.
 * @return The portion the worker call reports into; inert when @p root is detached.
 */
inline vn::progress::ProgressRange workerStage(vn::progress::ProgressScope& root)
{
    return root.next(kWorkerStageShare);
}

/**
 * @brief Opens the install stage: what is left of the operation's scale after the worker stage.
 *
 * @details
 * - The caller keeps the returned scope for the whole application-thread block that follows the worker and lets it
 *   close when that block ends: the bar then reaches 100 % WITH the picture, not before it.
 * - The label is written on the host here: the block is synchronous and gives the event loop no turn to repaint, so an
 *   observer that samples during it (the console reporter) and a presenter that paints once the command returns must
 *   read the same stage from the same field.
 *
 * @param progress This execution's progress surface; inert when it has no host.
 * @param root     The scope beginOperationProgress() returned.
 * @param label    What the bar says while the install runs.
 * @return The install stage's scope; inert when @p root is detached.
 */
inline vn::progress::ProgressScope installStage(vn::appfw::OperationProgress progress, vn::progress::ProgressScope& root, const vn::String& label)
{
    // The block is synchronous and gives the event loop no turn to repaint, so an observer that samples during it
    // (the console reporter) and a presenter that paints once the command returns must read the same stage field.
    progress.setLabel(label);
    return vn::progress::ProgressScope(root.next(1.0 - kWorkerStageShare), label.as_std_str(), 1.0);
}

/**
 * @brief Runs one kit call on a worker thread, handing it a stage of the operation's scale.
 *
 * @details
 * - This is the command layer's bridge between appfw's progress surface and the kit's `vn::progress::ProgressRange`
 *   (`meshstudio.md` 2.16): the framework owns the host and hands this execution its reporting surface, while the
 *   command owns the stages of its scale; this function is the ONE place that hops a kit call onto a worker - a second
 *   command that copies the moving parts (label, stage, lifetime) is a second answer waiting to drift (`G5`).
 * - `stage` is the range the caller carved with workerStage(); the kit call CONSUMES it and decides how its own work
 *   divides it. There is no fraction to convert and no stop token to carry: the range's indicator observes the
 *   execution's own stop source, so the kit's `isCancelled()` IS this command's Cancel button.
 * - The worker is what makes the bar visible at all: the calling thread is the application thread, and a synchronous
 *   load or simplify there would keep the event loop from painting the bar or taking the cancel click
 *   (`appfw-command-manager.md` 2.9). An empty range (no host) is inert, so the call still runs unobserved.
 *
 * @tparam Work Callable taking a `vn::progress::ProgressRange` and returning the kit call's result.
 * @param progress    This execution's progress surface; inert when it has no host.
 * @param stage       Portion of the operation's scale this call reports into; inert when there is no host.
 * @param stage_label What the bar says while the call runs.
 * @param work        The kit call to run.
 * @return A task completing with the call's result, resumed on the worker that ran it.
 */
template <typename Work>
auto runOnWorker(vn::appfw::OperationProgress progress, vn::progress::ProgressRange stage, vn::String stage_label, Work work)
    -> vn::async::Task<std::invoke_result_t<Work, vn::progress::ProgressRange>>
{
    using Result = std::invoke_result_t<Work, vn::progress::ProgressRange>;

    // The coroutine starts on the caller's thread - the application thread - so the label is written where the
    // presenter reads it, before the hop. An unobserved execution's setLabel() is a no-op.
    progress.setLabel(stage_label);

    co_return co_await vn::async::run([stage = std::move(stage), work = std::move(work)]() mutable -> Result {
        return work(std::move(stage));
    });
}

} // namespace meshstudio
