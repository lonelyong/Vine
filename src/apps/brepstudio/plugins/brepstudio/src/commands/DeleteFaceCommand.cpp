#include "DeleteFaceCommand.hpp"

#include <algorithm>
#include <cstdint>
#include <unordered_set>
#include <vector>

#include <vine/appfw/Translation.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(DeleteFaceCommand, vn::appfw::Command)

vn::String DeleteFaceCommand::group() const
{
    return vn::appfw::translate("brepstudio", "B-Rep");
}

vn::String DeleteFaceCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Delete the selected faces");
}

vn::appfw::CommandRequirements DeleteFaceCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> DeleteFaceCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetBrepView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::NotApplicable,
          vn::appfw::translate("brepstudio", "No 3D view to take the face selection from"));
    }

    BrepDocument* document = targetBrepDocument(context);
    if (document == nullptr || document->assembly() == nullptr) {
        co_return noBrepDocument();
    }

    const std::vector<BrepElementAddress> selected = view->selection().selectedElements(ElementKind::Face);
    if (selected.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "No face is selected"));
    }

    const vn::brep::PartId part = selected.front().owner.part;
    const vn::brep::BodyId body = selected.front().owner.body;
    if (std::any_of(selected.begin(), selected.end(), [part, body](const BrepElementAddress& address) {
            return address.owner.part != part || address.owner.body != body;
        })) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::Failed,
          vn::appfw::translate("brepstudio", "Select faces of one body at a time"));
    }

    std::vector<vn::brep::ElementId> face_ids;
    std::unordered_set<vn::brep::ElementId::Value> seen;
    face_ids.reserve(selected.size());
    for (const BrepElementAddress& address : selected) {
        if (seen.insert(address.element.value()).second) {
            face_ids.push_back(address.element);
        }
    }

    const kit::AssemblyEditResult result = document->deleteFaces(part, body, face_ids);
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.reason);
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
