#pragma once

#include <stop_token>
#include <type_traits>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/async/ThreadPoolScheduler.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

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
 *   `OperationProgress::range()`), which is what makes the stages that follow portions of ONE scale instead of two
 *   runs of the bar.
 * - A run uses either this or `OperationProgress::scope()`, never both - both reset the indicator.
 * - With no host the returned scope is detached and every stage carved from it is inert, so a command keeps one code
 *   path instead of branching around its progress.
 *
 * @param progress This execution's progress surface; inert when it has no host.
 * @param label    What the scale starts as; each stage announces its own label.
 * @return The root scope covering the whole [0, 1] scale; inactive when the execution is unobserved.
 */
inline vn::progress::ProgressScope beginOperationProgress(vn::appfw::OperationProgress progress, const vn::String& label)
{
    // An unobserved execution's range() is empty, so the scope is inert and the command keeps one code path.
    // range() resets the indicator and hands out the one-shot root handle; the scope takes it over here, so the
    // move-only ProgressRange never escapes this file.
    return vn::progress::ProgressScope(progress.range(), label.as_std_str(), 1.0);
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
 * - The label is written on the host here as well as on the scope: the block is synchronous and gives the event loop no
 *   turn to repaint, so an observer that samples during it (the console reporter) and a presenter that paints once the
 *   command returns must read the same stage from the same field.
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
 * @brief Runs one kit call on a worker thread, reporting its fraction into one stage of the operation's scale.
 *
 * @details
 * - This is the command layer's bridge between the kit's borrowed `OperationContext` and appfw's progress surface
 *   (`meshstudio.md` 2.16): the framework owns the host and hands this execution its reporting surface, while the
 *   command owns the stop token and the stages of its scale; this function is the ONE place that turns a fraction
 *   into a `ProgressScope` - a second command that copies the four moving parts (label, scope, monotonic step,
 *   lifetime) is a second answer waiting to drift (`G5`).
 * - The worker is what makes the bar visible at all: the calling thread is the application thread, and a synchronous
 *   load or simplify there would keep the event loop from painting the bar or taking the cancel click
 *   (`appfw-command-manager.md` 2.9).
 * - `stage` is the range the caller carved with workerStage(); the scope is created inside the worker callable, because
 *   a `ProgressScope` belongs to one thread and reports on the thread that advances it. Closing the scope closes this
 *   stage only, never the whole scale, so the caller's install stage is still owed its portion. The surface borrows
 *   the host for the call: the manager that built this execution drives it to its end, so the host (and whatever the
 *   work borrows, a document or a path) outlives the hop.
 *
 * @tparam Work Callable taking `const kit::OperationContext&` and returning the kit call's result.
 * @param progress    This execution's progress surface; inert when it has no host.
 * @param stage       Portion of the operation's scale this call reports into; inert when there is no host.
 * @param stage_label What the bar says while the call runs; also the scope's name.
 * @param cancel      The chain's cancellation token, handed to the kit unchanged.
 * @param work        The kit call to run.
 * @return A task completing with the call's result, resumed on the worker that ran it.
 */
template <typename Work>
auto runOnWorker(vn::appfw::OperationProgress progress, vn::progress::ProgressRange stage, vn::String stage_label, std::stop_token cancel, Work work)
    -> vn::async::Task<std::invoke_result_t<Work, const kit::OperationContext&>>
{
    using Result = std::invoke_result_t<Work, const kit::OperationContext&>;

    // The coroutine starts on the caller's thread - the application thread - so the label is written where the
    // presenter reads it, before the hop. An unobserved execution's setLabel() is a no-op.
    progress.setLabel(stage_label);

    co_return co_await vn::async::run([stage = std::move(stage), stage_label = std::move(stage_label), cancel, work = std::move(work)]() mutable -> Result {
        kit::OperationContext context;
        context.cancel = cancel;
        if (!stage.isActive()) {
            // No host (a fixture, or an embedder that never built one): the call still runs, unobserved.
            return work(context);
        }

        // The range carries one portion of the scale; this scope consumes it, so its destructor closes that portion
        // (or the part still owed on a throw) and nothing else.
        vn::progress::ProgressScope scope(std::move(stage), stage_label.as_std_str(), 1.0);
        double                      last = 0.0;
        context.progress                 = [&scope, &last](double fraction) {
            const double step = fraction - last;
            if (step <= 0.0) {
                return; // The kit reports a monotonic fraction; a repeat has nothing to advance.
            }
            last = fraction;
            scope.next(step);
        };
        return work(context);
    });
}

} // namespace meshstudio
