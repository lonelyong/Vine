#pragma once

#include <exception>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>
#include <meshstudio/kit/Operation.hpp>

#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

/**
 * @brief The execution's resolved target as a mesh document, or nullptr.
 *
 * @details
 * - A document command declares `document_types = { MeshDocument::kTypeId }`, so the dispatcher has already
 *   refused a context without a mesh document and this cast is the typed read of the same fact.
 * - nullptr therefore means the context was built by hand (a fixture) or the type registration drifted; the
 *   command answers `NotApplicable` with a diagnostic instead of dereferencing it.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The mesh document, or nullptr.
 */
inline MeshDocument* targetMeshDocument(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    return dynamic_cast<MeshDocument*>(document);
}

/**
 * @brief Reads a resolved command target's presentation as a `MeshRenderView`, or nullptr.
 *
 * @details
 * - The availability override (`Command::availability()`) receives the target without an execution context; this
 *   overload lets a command ask the same question before the click that its body asks at dispatch.
 *
 * @param target Resolved command target; borrowed.
 * @return The mesh view, or nullptr when the target has no view or another kind of view.
 */
inline MeshRenderView* targetMeshView(const vn::appfw::CommandTarget& target)
{
    return dynamic_cast<MeshRenderView*>(vn::appfw::gui::targetView(target));
}

/**
 * @brief The execution's resolved target view as a `MeshRenderView`, or nullptr.
 *
 * @details
 * - Commands that read or restore view state (selection, framing) use this instead of each repeating the ability cast
 *   `gui::targetView(target)` plus `dynamic_cast<MeshRenderView*>`. A console host has no target view and gets
 *   nullptr, which the command maps to `NotApplicable`.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The mesh view, or nullptr.
 */
inline MeshRenderView* targetMeshView(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? targetMeshView(context->target()) : nullptr;
}

/**
 * @brief The standard refusal for a command that needs an open mesh document with a model.
 *
 * @return A `NotApplicable` result with the product's "No mesh document is open" sentence.
 */
inline vn::appfw::CommandResult noMeshDocument()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                    vn::appfw::translate("meshstudio", "No mesh document is open"));
}

/**
 * @brief The refusal for an edit whose working copy was superseded before it could be committed.
 *
 * @return A `Failed` result naming the stale edit.
 */
inline vn::appfw::CommandResult staleMeshEditRefusal()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                    vn::appfw::translate("meshstudio", "The document changed while the edit was running"));
}

/**
 * @brief Answers an in-place edit's outcome and installs a changed working copy through the document's commit door.
 *
 * @details
 * - This is the ONE reading of `kit::OperationResult` as a command answer: a refusal is `Failed`, `ok` with nothing
 *   done is `Success` carrying the kit's message, and a changed model is `Success` after
 *   `MeshDocument::commitEdit()` installs the working copy against its revision, pushes the prior snapshot and
 *   announces `changed` exactly once (`meshstudio.md` 2.5). A stale working copy answers `Failed` and leaves the
 *   document untouched.
 * - Every editing command applies its kit operation to the isolated working copy from
 *   `MeshDocument::beginEdit()`; while the copy is being prepared, the document is not mutated. A cancelled, refused
 *   or no-op operation simply drops it.
 * - A no-op announces NOTHING: `changed == false` means the document stays clean, so marking it dirty would claim an
 *   edit that did not happen.
 *
 * @tparam After Optional post-commit action (for example selecting the node a merge produced); invoked once, only
 *               when a changed working copy was committed.
 * @param document The document that owns the content, revision and history.
 * @param request  The edit request whose working copy the operation transformed.
 * @param result   What the kit operation reported.
 * @param after    Callable run after a successful commit; defaults to none.
 * @return The command's answer for @p result.
 */
template <typename After>
vn::appfw::CommandResult commitMeshEdit(MeshDocument& document, const MeshDocument::EditRequest& request,
                                        const kit::OperationResult& result, After after)
{
    if (!result.ok) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }
    if (!document.commitEdit(request, request.model)) {
        return staleMeshEditRefusal();
    }
    after();
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

/**
 * @brief Answers an in-place edit's outcome and installs a changed working copy through the document's commit door.
 *
 * @param document The document that owns the content, revision and history.
 * @param request  The edit request whose working copy the operation transformed.
 * @param result   What the kit operation reported.
 * @return The command's answer for @p result.
 */
inline vn::appfw::CommandResult commitMeshEdit(MeshDocument& document, const MeshDocument::EditRequest& request,
                                               const kit::OperationResult& result)
{
    return commitMeshEdit(document, request, result, [] {});
}

/**
 * @brief Runs one working-copy edit on a worker with one progress scale, then installs it on the application thread.
 *
 * @details
 * - The document door is the command's: `targetMeshDocument()` + `beginEdit()` run on the application thread before the
 *   worker sees the copy, and `commitEdit()` runs after resuming on the application thread. The worker only touches
 *   the isolated working copy, so cancellation, refusal, a stale revision and an exception drop it without changing
 *   the document.
 * - Progress is one scale split by `CommandProgress.hpp`: `work_label` owns the worker stage (0.8), `install_label`
 *   owns the install stage (0.2) which closes after `commitEdit()` and `after` return. The bar therefore stays below
 *   100 % while the view rebuilds its scene in `changed`, instead of sitting at 100 % during the install.
 * - The helper is the one progress/worker skeleton for mesh edits that can be slow; a command supplies only its work
 *   callable, labels and optional post-commit action. An unobserved execution (CLI, test fixture) gets inert progress
 *   and takes the same path.
 *
 * @tparam Work  Callable `(vn::models::Model&, vn::progress::ProgressRange) -> kit::OperationResult`.
 * @tparam After Callable run once on the application thread after a changed working copy was committed.
 * @param context       Execution context of the command; borrowed.
 * @param work_label    Label of the worker stage.
 * @param install_label Label of the document-install stage.
 * @param work          The kit operation to run on the working copy; invoked on a worker thread.
 * @param after         Optional post-commit action (for example selecting a merged node); must touch only the
 *                      application thread's view state.
 * @return The command result.
 */
template <typename Work, typename After>
vn::async::Task<vn::appfw::CommandResult> runMeshWorkerEdit(vn::appfw::CommandExecutionContext* context,
                                                             const vn::String& work_label,
                                                             const vn::String& install_label, Work work, After after)
{
    if (context == nullptr) {
        co_return noMeshDocument();
    }
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }

    MeshDocument::EditRequest request = document->beginEdit();
    if (request.model == nullptr) {
        co_return noMeshDocument();
    }

    vn::appfw::OperationProgress    progress       = context->progress();
    vn::progress::ProgressScope     root           = vn::appfw::beginOperationProgress(progress, work_label);
    vn::progress::ProgressRange     compute_stage  = vn::appfw::workerStage(root);
    vn::sptr<vn::models::Model>     working        = request.model;
    kit::OperationResult            result;
    try {
        result = co_await vn::appfw::runOnWorker(
          progress, std::move(compute_stage), work_label,
          [working, work = std::move(work)](vn::progress::ProgressRange range) mutable {
              return work(*working, std::move(range));
          });
    }
    catch (const std::exception& e) {
        VN_LOGE("meshstudio: an edit threw on the worker: {}", e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The mesh edit failed"));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled, result.message);
    }
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    vn::progress::ProgressScope installing = vn::appfw::installStage(progress, root, install_label);
    if (!document->commitEdit(request, request.model)) {
        co_return staleMeshEditRefusal();
    }
    after();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

/**
 * @brief Runs one working-copy edit on a worker with no post-commit action.
 *
 * @param context       Execution context of the command; borrowed.
 * @param work_label    Label of the worker stage.
 * @param install_label Label of the document-install stage.
 * @param work          The kit operation to run on the working copy; invoked on a worker thread.
 * @return The command result.
 */
template <typename Work>
vn::async::Task<vn::appfw::CommandResult> runMeshWorkerEdit(vn::appfw::CommandExecutionContext* context,
                                                             const vn::String& work_label,
                                                             const vn::String& install_label, Work work)
{
    return runMeshWorkerEdit(context, work_label, install_label, std::move(work), [] {});
}

} // namespace meshstudio
