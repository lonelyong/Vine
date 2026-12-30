#include "BrepFrameSelectionCommand.hpp"

#include <algorithm>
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

    std::vector<vn::brep::OccurrencePath> occurrences;
    const std::span<const vn::brep::OccurrencePath> selected_occurrences = view->selection().selectedOccurrences();
    occurrences.assign(selected_occurrences.begin(), selected_occurrences.end());
    for (const PlacedBody& body : view->selection().selectedBodies()) {
        occurrences.push_back(body.occurrence);
    }
    view->selection().forEachSelectedOwner([&](const PlacedBody& owner) {
        occurrences.push_back(owner.occurrence);
    });
    std::sort(occurrences.begin(), occurrences.end());
    occurrences.erase(std::unique(occurrences.begin(), occurrences.end()), occurrences.end());
    if (occurrences.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "Nothing is selected"));
    }
    if (!view->frameOccurrences(occurrences)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "The selected part is not in the scene"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
