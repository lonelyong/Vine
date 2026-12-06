#include "SimplifyCommand.hpp"

#include <exception>

#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

#include <meshstudio/kit/Operations.hpp>

#include "ModelCommandSupport.hpp"
#include "ModelDocument.hpp"
#include "WorkerProgress.hpp"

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
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SimplifyCommand::parameterSets() const
{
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
    ratio.description   = vn::appfw::translate("meshstudio", "Fraction of triangles to keep (0-1)");

    set.parameters = { ratio };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SimplifyCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No model document is open"));
    }

    kit::SimplifyOptions options;
    if (const auto ratio = context->arguments().value<double>(u8"ratio"); ratio.has_value()) {
        options.ratio = *ratio;
    }
    if (!(options.ratio > 0.0) || options.ratio > 1.0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "The triangle ratio must be in (0, 1]"));
    }

    vn::models::Model* model = document->model();

    // The body runs OFF the application thread: this command is LongRunning, and a synchronous algorithm on the
    // application thread would block the event loop, so the bar could not paint and the cancel button could not be
    // clicked (appfw-command-manager.md 2.9). The manager hands this execution its progress surface (inert when the
    // run is unobserved); one shared bridge (runOnWorker) turns the kit's fraction into one stage of the scale and
    // hands over the chain's cancel token.
    vn::appfw::OperationProgress progress    = context->progress();
    const std::stop_token        cancel      = context->stopToken();
    const vn::String             stage_label = vn::appfw::translate("meshstudio", "Simplifying");

    // ONE scale, in two stages: the algorithm owns the worker stage and the announcement below (which rebuilds the
    // view's scene) owns the rest, so a large model does not park the bar at 100 % while that rebuild runs.
    vn::progress::ProgressScope root          = beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange compute_stage = workerStage(root);

    kit::OperationResult result;
    try {
        result = co_await runOnWorker(progress, std::move(compute_stage), stage_label, cancel, [model, options](const kit::OperationContext& operation_context) {
            return kit::simplify(*model, options, operation_context);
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
    if (!result.implemented) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, result.message);
    }
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        // Nothing was reduced, so there is nothing to announce: marking the document dirty would claim an edit
        // that did not happen.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    // The install stage: the operation changed the model in place (on the worker); announcing it here - on the
    // application thread, once - is what makes the view rebuild its scene and draw, synchronously, inside this block.
    vn::progress::ProgressScope installing = installStage(progress, root, vn::appfw::translate("meshstudio", "Building the scene"));

    // Counts, dirty flag, view/panel refresh.
    document->commitChange();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
