#include "DeleteFaceCommand.hpp"

#include <cstdint>
#include <optional>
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

    if (view->selection().count(ElementKind::Face) == 0u) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "No face is selected"));
    }

    std::optional<vn::brep::PartId> part;
    std::optional<vn::brep::BodyId> body;
    bool                            mixed_bodies = false;
    std::vector<vn::brep::ElementId> face_ids;
    std::unordered_set<vn::brep::ElementId::Value> seen;
    view->selection().forEachSelectedElement(ElementKind::Face,
                                             [&](const BrepElementOwner& owner, ElementKind, vn::brep::ElementId id) {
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
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "No face is selected"));
    }
    if (mixed_bodies) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::Failed,
          vn::appfw::translate("brepstudio", "Select faces of one body at a time"));
    }

    const kit::AssemblyEditResult result = document->deleteFaces(*part, *body, face_ids);
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.reason);
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
