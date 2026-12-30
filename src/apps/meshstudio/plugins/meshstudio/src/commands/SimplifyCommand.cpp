#include "SimplifyCommand.hpp"

#include <exception>

#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(SimplifyCommand, vn::appfw::Command)

vn::String SimplifyCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String SimplifyCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Simplify the current model");
}

vn::appfw::CommandRequirements SimplifyCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SimplifyCommand::parameterSets() const
{
    using vn::appfw::CommandNumberBound;
    using vn::appfw::CommandNumberInterval;
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter ratio;
    ratio.name          = u8"ratio";
    ratio.kind          = CommandParameterKind::Double;
    ratio.default_value = CommandValue(0.5);
    ratio.description   = vn::appfw::translate("meshstudio", "Fraction of triangles to keep");
    // The numbers are the kit's, not a copy: `kit::simplify()` refuses a ratio outside that domain, and this declaration
    // states the same interval so the call is refused before the instance exists (appfw-command-constraints.md 2.10).
    ratio.constraint = CommandNumberInterval{ .lower = CommandNumberBound{ kit::kMinimumTriangleRatio, true },
                                              .upper = CommandNumberBound{ kit::kMaximumTriangleRatio, false } };

    set.parameters = { ratio };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SimplifyCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }

    kit::SimplifyOptions options;
    if (const auto ratio = context->arguments().value<double>(u8"ratio"); ratio.has_value()) {
        options.ratio = *ratio;
    }

    // The edit runs on an isolated working copy: the worker never touches the document's model, and the result is
    // installed on the application thread only when the document is still at the revision this copy was taken from.
    MeshDocument::EditRequest request = document->beginEdit();
    if (request.model == nullptr) {
        co_return noMeshDocument();
    }

    // The body runs OFF the application thread: this command is LongRunning, and a synchronous algorithm on the
    // application thread would block the event loop, so the bar could not paint and the cancel button could not be
    // clicked (appfw-command-manager.md 2.9). The manager hands this execution its progress surface (inert when the
    // run is unobserved); one shared bridge (runOnWorker) hands the kit call the worker stage of the scale, whose
    // range also carries the cancellation.
    vn::appfw::OperationProgress progress    = context->progress();
    const vn::String             stage_label = vn::appfw::translate("meshstudio", "Simplifying");

    // ONE scale, in two stages: the algorithm owns the worker stage and the announcement below (which rebuilds the
    // view's scene) owns the rest, so a large model does not park the bar at 100 % while that rebuild runs.
    vn::progress::ProgressScope root          = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange compute_stage = vn::appfw::workerStage(root);

    vn::sptr<vn::models::Model> working = request.model;
    kit::OperationResult        result;
    try {
        result = co_await vn::appfw::runOnWorker(progress, std::move(compute_stage), stage_label, [working, options](vn::progress::ProgressRange compute_progress) {
            return kit::simplify(*working, options, std::move(compute_progress));
        });
    }
    catch (const std::exception& e) {
        VN_LOGE("simplify threw on the worker: {}", e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The simplification failed"));
    }

    // The coroutine resumes on the thread that completed the hop - the worker. Everything below touches the document
    // and the views subscribed to it, so the body comes back to the application thread first (a host with no event
    // loop continues here, which is the only option left and is safe: there is no UI to touch).
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    // The stop request is read back from the chain's own source: the kit stopped because this command's user asked it
    // to, and cancellation is a status of the run, not a failure of the algorithm.
    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled, result.message);
    }

    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    // The install stage opens only when there is something to announce: the bar stays below 100 % while the changed
    // model's broadcast rebuilds the view's scene and draws, so it reaches its end WITH the picture - and a run that
    // changed nothing announces nothing, leaving the document clean.
    vn::progress::ProgressScope installing =
      vn::appfw::installStage(progress, root, vn::appfw::translate("meshstudio", "Building the scene"));
    if (!document->commitEdit(request, request.model)) {
        co_return staleMeshEditRefusal();
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
