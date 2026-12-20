#pragma once

#include <exception>
#include <filesystem>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/async/Task.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "ModelRead.hpp"

namespace meshstudio
{

/**
 * @brief Runs one "a model file becomes content" command: the read on a worker, the install on the application thread.
 *
 * @details
 * - This is the shape `open_mesh` and `reload_document` share, written once: hop the read onto a worker with the
 *   worker stage of the execution's one scale (`appfw/CommandProgress.hpp`), then resume on the application thread to
 *   install the result. Only the install differs - `open_mesh` creates a document, reload replaces a document's
 *   content - so that part is the caller's callable and everything around it lives here (`G1`, `G5`).
 * - The read is `readModelFile()`, the one reading rule; this function decides WHEN it runs on a worker, never HOW a
 *   file becomes a model.
 * - Every failure has one answer: a worker that threw, a read the viewer refused and a stop request each produce the
 *   command's own result (`Failed` with the sentence, or `Cancelled`), and the install does not run. The install band
 *   is open while @p install runs, so a command never reports 100 % before its application-thread half is done
 *   (`G4`, `meshstudio.md` 2.17).
 * - Like every command body it resumes on the application thread before touching document state, so @p install may
 *   read and write the document the caller holds (`appfw-command-manager.md` 2.9).
 *
 * @tparam Install Callable taking the read by move and answering the result the command reports; called on the
 *                 application thread, inside the install stage.
 * @param context    The execution whose progress surface and stop this run uses.
 * @param path       The model file to read.
 * @param verb_label The translated verb for the read stage (`Opening`, `Reload`); the file name is appended.
 * @param install    What to do with the read; returns the result the command reports.
 * @return The install's result, or the failure/cancel result when there is nothing to install.
 */
template <typename Install>
auto readAndInstallModelFile(vn::appfw::CommandExecutionContext* context, const std::filesystem::path& path, const vn::String& verb_label,
                             Install install) -> vn::async::Task<vn::appfw::CommandResult>
{
    const vn::String stage_label = verb_label + vn::String(u8" ") + kit::pathText(path.filename());

    vn::appfw::OperationProgress progress = context->progress();

    // ONE scale in two stages: the read owns the worker stage (which it splits again into loader and validation), the
    // install owns the rest. Carved here, on the thread that owns the scope graph; the worker only takes its range.
    vn::progress::ProgressScope root       = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange read_stage = vn::appfw::workerStage(root);

    ModelFileReadResult read;
    try {
        read = co_await vn::appfw::runOnWorker(progress, std::move(read_stage), stage_label, [path](vn::progress::ProgressRange read_progress) {
            return readModelFile(path, std::move(read_progress));
        });
    }
    catch (const std::exception& e) {
        VN_LOGE("reading {} threw on the worker: {}", kit::pathText(path).as_std_str(), e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The file could not be read"));
    }

    // Back on the application thread: what follows touches documents and the views subscribed to them.
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    // A stop is a status of the run, not a failure of the read: it installs nothing.
    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (read.model == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
    }

    vn::progress::ProgressScope installing = vn::appfw::installStage(progress, root, vn::appfw::translate("meshstudio", "Building the scene"));
    co_return install(std::move(read));
}

} // namespace meshstudio
