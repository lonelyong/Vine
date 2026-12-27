#pragma once

#include <exception>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

/**
 * @brief The execution's resolved target as a `BrepDocument`, or nullptr.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The B-rep document, or nullptr.
 */
inline BrepDocument* targetBrepDocument(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    return dynamic_cast<BrepDocument*>(document);
}

/**
 * @brief The execution's resolved target view as a `BrepRenderView`, or nullptr.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The B-rep view, or nullptr.
 */
inline BrepRenderView* targetBrepView(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<BrepRenderView*>(vn::appfw::gui::targetView(context->target())) : nullptr;
}

/**
 * @brief Standard refusal for a command that needs a B-rep document.
 *
 * @return `NotApplicable` with the product's no-document sentence.
 */
inline vn::appfw::CommandResult noBrepDocument()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                    vn::appfw::translate("brepstudio", "No B-rep document is open"));
}

/**
 * @brief Selected faces collected from one stable `PartId`/`BodyId` definition.
 */
struct FaceSelection {
    vn::brep::PartId                part;      ///< Stable part definition owning the selected faces.
    vn::brep::BodyId                body;      ///< Stable body definition owning the selected faces.
    std::vector<vn::brep::ElementId> face_ids; ///< Unique selected face ids in selection order.
};

/**
 * @brief Collects the view's selected faces, refusing an empty or cross-body selection.
 *
 * @details
 * - Selection is view state addressed by occurrence path plus stable `PartId`/`BodyId`/`ElementId`; every selected
 *   face address must name one stable part/body definition. Duplicate ids of one definition are folded to one entry.
 * - The refusal is written to @p refusal and returned false when no face is selected (`NotApplicable`) or when the
 *   selected faces span more than one part/body definition (`Failed` with the product sentence).
 *
 * @param view    Target B-rep view; borrowed.
 * @param out     Receives the one-body face selection on success.
 * @param refusal Receives the command result on failure.
 * @return true when one stable part/body face set was collected.
 */
inline bool collectFaceSelection(BrepRenderView& view, FaceSelection& out, vn::appfw::CommandResult& refusal)
{
    if (view.selection().count(ElementKind::Face) == 0u) {
        refusal = vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "No face is selected"));
        return false;
    }

    std::optional<vn::brep::PartId> part;
    std::optional<vn::brep::BodyId> body;
    bool                            mixed_bodies = false;
    std::unordered_set<vn::brep::ElementId::Value> seen;
    std::vector<vn::brep::ElementId>               face_ids;
    view.selection().forEachSelectedElement(ElementKind::Face,
                                            [&](const PlacedBody& owner, ElementKind, vn::brep::ElementId id) {
        if (!part.has_value()) {
            part = owner.part;
            body = owner.body;
        }
        else if (owner.part != *part || owner.body != *body) {
            mixed_bodies = true;
        }
        if (seen.insert(id.value()).second) {
            face_ids.push_back(id);
        }
    });
    if (!part.has_value() || !body.has_value()) {
        refusal = vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "No face is selected"));
        return false;
    }
    if (mixed_bodies) {
        refusal = vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "Select faces of one body at a time"));
        return false;
    }

    out.part     = *part;
    out.body     = *body;
    out.face_ids = std::move(face_ids);
    return true;
}

/**
 * @brief Runs one B-rep edit on a worker and commits its validated result on the application thread.
 *
 * @details
 * - `document->editRequest()` captures the immutable source snapshot, projection options, synchronized derived cache
 *   and revision on the calling (application) thread. @p work runs the kit edit/projection on a worker with the
 *   execution's worker progress range; a backend exception becomes a `Failed` result.
 * - After resuming on the application thread, cancellation maps to `CommandStatus::Cancelled`, a refusal maps to
 *   `Failed` with the kit reason, a no-op maps to `Success`, and a changed result opens the install stage and calls
 *   `BrepDocument::commitEdit(request, result)`. A stale revision or invalid pair is refused by the document and
 *   leaves source, projection, undo and dirty state unchanged.
 *
 * @tparam Work Callable `(const BrepDocument::EditRequest&, vn::progress::ProgressRange) -> kit::AssemblyEditResult`.
 * @param context     Execution context; borrowed for the call.
 * @param document    Target B-rep document; borrowed.
 * @param stage_label Translated task/stage label for progress and logs.
 * @param work        Worker edit invoking one kit operation.
 * @return Success, Cancelled, Failed, or NotApplicable when the document has no B-rep source.
 */
template <typename Work>
vn::async::Task<vn::appfw::CommandResult> runBrepEditCommand(vn::appfw::CommandExecutionContext* context,
                                                              BrepDocument* document,
                                                              const vn::String& stage_label,
                                                              Work work)
{
    if (document == nullptr || document->assembly() == nullptr) {
        co_return noBrepDocument();
    }

    const BrepDocument::EditRequest request = document->editRequest();
    if (request.assembly == nullptr) {
        co_return noBrepDocument();
    }

    const vn::appfw::OperationProgress progress = context->progress();
    vn::progress::ProgressScope        root     = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange        work_range = vn::appfw::workerStage(root);

    kit::AssemblyEditResult result;
    try {
        result = co_await vn::appfw::runOnWorker(
          progress, std::move(work_range), stage_label,
          [request, work = std::move(work)](vn::progress::ProgressRange range) mutable {
              return work(request, std::move(range));
          });
    }
    catch (const std::exception& error) {
        VN_LOGE("brepstudio: {} threw on the worker: {}", stage_label.as_std_str(), error.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(error.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "The B-rep edit failed"));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled, result.reason);
    }
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.reason);
    }
    if (!result.changed) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    vn::progress::ProgressScope installing =
      vn::appfw::installStage(progress, root, vn::appfw::translate("brepstudio", "Building the scene"));
    result = document->commitEdit(request, std::move(result));
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.reason);
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
