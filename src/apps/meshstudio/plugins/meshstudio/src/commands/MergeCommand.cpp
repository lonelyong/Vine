#include "MergeCommand.hpp"

#include <span>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/meshstudio/ModelDocument.hpp>

#include "ModelCommandSupport.hpp"
#include "ModelRenderView.hpp"

namespace vn::meshstudio
{

VN_OBJECT_META_IMPL(MergeCommand, vn::appfw::Command)

vn::String MergeCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String MergeCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Merge the selected part into one part");
}

vn::appfw::CommandRequirements MergeCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    // `--scope model` needs no view, so the requirement is checked in the body once the scope is known.
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> MergeCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameter scope;
    scope.name          = u8"scope";
    scope.kind          = CommandParameterKind::Choice;
    scope.choices       = { u8"selection", u8"model" };
    scope.default_value = CommandValue(u8"selection");
    scope.description   = vn::appfw::translate("meshstudio", "Merge the selected part or the whole model");

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();
    set.parameters  = { scope };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> MergeCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No model document is open"));
    }

    bool                 selection_scope = true;
    if (context != nullptr) {
        if (const auto scope = context->arguments().value<vn::String>(u8"scope"); scope.has_value()) {
            selection_scope = scope->as_std_u8str() == u8"selection";
        }
    }

    ops::MergeOptions options;
    options.scope = selection_scope ? ops::MergeScope::Selection : ops::MergeScope::Model;

    auto* view = context != nullptr ? dynamic_cast<ModelRenderView*>(vn::appfw::gui::targetView(context->target())) : nullptr;

    std::vector<std::uint32_t> roots;
    if (selection_scope) {
        if (view == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to merge the selected part in"));
        }
        const auto node = view->selectedNode();
        if (!node.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No part is selected"));
        }
        roots.push_back(*node);
    }

    const ops::MergeResult merged = ops::mergeNodes(*document->model(), roots, options);
    if (!merged.result.implemented) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, merged.result.message);
    }
    if (!merged.result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, merged.result.message);
    }
    if (!merged.result.changed) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, merged.result.message);
    }

    document->commitChange();
    if (view != nullptr && merged.node < view->nodeCount()) {
        view->selectNode(merged.node); // show the result the merge produced
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::meshstudio
