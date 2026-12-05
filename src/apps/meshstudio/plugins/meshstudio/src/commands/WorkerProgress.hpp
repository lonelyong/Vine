#pragma once

#include <stop_token>
#include <type_traits>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/ProgressHost.hpp>
#include <vine/async/ThreadPoolScheduler.hpp>
#include <vine/progress/ProgressScope.hpp>

#include <meshstudio/kit/Operation.hpp>

namespace meshstudio
{

/**
 * @brief Runs one kit call on a worker thread, reporting its fraction into the ambient progress host.
 *
 * @details
 * - This is the command layer's bridge between the kit's borrowed `OperationContext` and appfw's ambient host
 *   (`meshstudio.md` 2.16): the command owns the host, the stop token and the translation of a fraction into a
 *   `ProgressScope`, and this function is the ONE place that does it - a second command that copies the four moving
 *   parts (label, scope, monotonic step, lifetime) is a second answer waiting to drift (`G5`).
 * - The worker is what makes the bar visible at all: the calling thread is the application thread, and a synchronous
 *   load or simplify there would keep the event loop from painting the bar or taking the cancel click
 *   (`appfw-command-manager.md` 2.9).
 * - The scope is created inside the worker callable, because a `ProgressScope` belongs to one thread and reports on
 *   the thread that advances it. `host` is borrowed for the call: the manager that built this execution drives it to
 *   its end, so the host (and whatever the work borrows, a document or a path) outlives the hop.
 *
 * @tparam Work Callable taking `const kit::OperationContext&` and returning the kit call's result.
 * @param host        The ambient host to report into, or nullptr when there is none (a fixture).
 * @param stage_label What the bar says while the call runs; also the scope's name.
 * @param cancel      The chain's cancellation token, handed to the kit unchanged.
 * @param work        The kit call to run.
 * @return A task completing with the call's result, resumed on the worker that ran it.
 */
template <typename Work>
auto runOnWorker(vn::appfw::ProgressHost* host, vn::String stage_label, std::stop_token cancel, Work work)
    -> vn::async::Task<std::invoke_result_t<Work, const kit::OperationContext&>>
{
    using Result = std::invoke_result_t<Work, const kit::OperationContext&>;

    if (host != nullptr) {
        // The coroutine starts on the caller's thread - the application thread - so the label is written where the
        // presenter reads it, before the hop. Writing it later from the worker would also be safe; doing it here keeps
        // the bar's text and the scope's name from being decided in two places.
        host->setLabel(stage_label);
    }

    co_return co_await vn::async::run([host, stage_label = std::move(stage_label), cancel, work = std::move(work)]() mutable -> Result {
        kit::OperationContext context;
        context.cancel = cancel;
        if (host == nullptr) {
            // No host (a fixture, or an embedder that never built one): the call still runs, unobserved.
            return work(context);
        }

        vn::progress::ProgressScope scope = host->scope(stage_label, 1.0);
        double                      last  = 0.0;
        context.progress                  = [&scope, &last](double fraction) {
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
