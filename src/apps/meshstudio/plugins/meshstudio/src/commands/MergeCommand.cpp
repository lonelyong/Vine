#include "MergeCommand.hpp"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"
#include "MeshViewSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(MergeCommand, vn::appfw::Command)

vn::String MergeCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String MergeCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Merge node subtrees into one node");
}

vn::appfw::CommandRequirements MergeCommand::requirements() const
{
    // `--scope model` needs no view, so the requirement is checked in the body once the scope is known.
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability MergeCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return requireMeshFaces(context, requirements());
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
    scope.label         = vn::appfw::translate("meshstudio", "Scope");
    scope.description   = vn::appfw::translate("meshstudio", "Merge the selected node subtrees, or flatten the whole model into one node");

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
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No 3D view to merge the selected nodes in"));
        }
        const std::span<const std::uint32_t> selected_nodes = view->selectedNodes();
        if (selected_nodes.empty()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No node is selected"));
        }
        roots.assign(selected_nodes.begin(), selected_nodes.end());
    }

    // The merge's extra step rides on the commit: the produced node is selected in the scene the broadcast has just
    // rebuilt. The worker writes the node index into this frame's slot; it is read only after the worker completion
    // resumes this coroutine on the application thread.
    std::uint32_t merged_node = 0u;
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Merging nodes"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [roots = std::move(roots), options, &merged_node](vn::models::Model& working, vn::progress::ProgressRange range) {
          kit::MergeResult merged = kit::mergeNodes(working, roots, options, std::move(range));
          merged_node             = merged.node;
          return merged.result;
      },
      [view, &merged_node] {
          if (view != nullptr && merged_node < view->nodeCount()) {
              view->selectNode(merged_node); // show the result the merge produced
          }
      });
}

} // namespace meshstudio
