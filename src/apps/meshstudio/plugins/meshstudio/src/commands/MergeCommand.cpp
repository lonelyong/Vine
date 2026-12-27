#include "MergeCommand.hpp"

#include <span>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(MergeCommand, vn::appfw::Command)

vn::String MergeCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String MergeCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Merge the selected node subtree into one node");
}

vn::appfw::CommandRequirements MergeCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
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
    scope.description   = vn::appfw::translate("meshstudio", "Merge the selected node or the whole model");

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();
    set.parameters  = { scope };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> MergeCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }

    bool                 selection_scope = true;
    if (context != nullptr) {
        if (const auto scope = context->arguments().value<vn::String>(u8"scope"); scope.has_value()) {
            selection_scope = scope->as_std_u8str() == u8"selection";
        }
    }

    kit::MergeOptions options;
    options.scope = selection_scope ? kit::MergeScope::Selection : kit::MergeScope::Model;

    auto* view = targetMeshView(context);

    std::vector<std::uint32_t> roots;
    if (selection_scope) {
        if (view == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to merge the selected node in"));
        }
        const auto node = view->selectedNode();
        if (!node.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No node is selected"));
        }
        roots.push_back(*node);
    }

    const kit::MergeResult merged = kit::mergeNodes(*document->model(), roots, options);

    // The merge's extra step rides on the announcement: the produced node is selected in the scene the broadcast has
    // just rebuilt.
    co_return commitMeshEdit(merged.result, [view, merged, document] {
        document->commitChange();
        if (view != nullptr && merged.node < view->nodeCount()) {
            view->selectNode(merged.node); // show the result the merge produced
        }
    });
}

} // namespace meshstudio
