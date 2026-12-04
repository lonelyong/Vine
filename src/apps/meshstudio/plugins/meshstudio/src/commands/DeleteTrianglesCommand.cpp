#include "DeleteTrianglesCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/meshstudio/ModelDocument.hpp>

#include "ModelCommandSupport.hpp"
#include "ModelRenderView.hpp"

namespace vn::meshstudio
{

VN_OBJECT_META_IMPL(DeleteTrianglesCommand, vn::appfw::Command)

vn::String DeleteTrianglesCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String DeleteTrianglesCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Delete the selected triangles");
}

vn::appfw::CommandRequirements DeleteTrianglesCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    requirements.needs_view     = true; // the selection lives in the view
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> DeleteTrianglesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = context != nullptr ? dynamic_cast<ModelRenderView*>(vn::appfw::gui::targetView(context->target())) : nullptr;
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to take the triangle selection from"));
    }

    const std::span<const ops::TriangleRef> selected = view->selectedTriangles();
    if (selected.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No triangle is selected"));
    }

    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No model document is open"));
    }

    const ops::OperationResult result = ops::deleteTriangles(*document->model(), selected);
    if (!result.implemented) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, result.message);
    }
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    // The view clears its triangle selection in the rebuild this announces: the ordinals renumbered.
    document->commitChange();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::meshstudio
