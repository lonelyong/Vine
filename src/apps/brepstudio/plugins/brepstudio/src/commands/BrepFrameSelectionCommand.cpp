#include "BrepFrameSelectionCommand.hpp"

#include <optional>
#include <vector>

#include <vine/appfw/Translation.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(FrameSelectionCommand, vn::appfw::Command)

vn::String FrameSelectionCommand::group() const
{
    return vn::appfw::translate("brepstudio", "B-Rep");
}

vn::String FrameSelectionCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Frame the selected part in the view");
}

vn::appfw::CommandRequirements FrameSelectionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> FrameSelectionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetBrepView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::NotApplicable,
          vn::appfw::translate("brepstudio", "No 3D view to frame the selection in"));
    }

    std::optional<vn::brep::OccurrencePath> node = view->selectedNode();
    if (!node.has_value()) {
        const std::vector<BrepElementAddress> faces =
          view->elementSelection().selectedElements(ElementKind::Face);
        if (!faces.empty()) {
            node = faces.front().occurrence;
        }
        else {
            const std::vector<BrepElementAddress> edges =
              view->elementSelection().selectedElements(ElementKind::Edge);
            if (!edges.empty()) {
                node = edges.front().occurrence;
            }
        }
    }
    if (!node.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "Nothing is selected"));
    }
    if (!view->frameNode(*node)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "The selected part is not in the scene"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
