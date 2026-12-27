#include "ModifyFaceCommand.hpp"

#include <cmath>
#include <utility>
#include <vector>

#include <vine/appfw/Translation.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(ModifyFaceCommand, vn::appfw::Command)

vn::String ModifyFaceCommand::group() const
{
    return vn::appfw::translate("brepstudio", "B-Rep");
}

vn::String ModifyFaceCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Offset the selected planar face");
}

std::vector<vn::appfw::CommandParameterSet> ModifyFaceCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameter distance;
    distance.name        = u8"distance";
    distance.kind        = CommandParameterKind::Double;
    distance.position    = 0;
    distance.required    = true;
    distance.description = vn::appfw::translate("brepstudio", "Signed distance along the face outward normal");

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();
    set.parameters  = { distance };
    return { set };
}

vn::appfw::CommandRequirements ModifyFaceCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    requirements.needs_view     = true;
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> ModifyFaceCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* view = targetBrepView(context);
    if (view == nullptr) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::NotApplicable,
          vn::appfw::translate("brepstudio", "No 3D view to take the face selection from"));
    }

    const auto distance = context->arguments().value<double>(u8"distance");
    if (!distance.has_value() || !std::isfinite(*distance) || *distance == 0.0) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::InvalidArguments,
          vn::appfw::translate("brepstudio", "The offset distance must be a non-zero finite number"));
    }

    BrepDocument* document = targetBrepDocument(context);
    if (document == nullptr || document->assembly() == nullptr) {
        co_return noBrepDocument();
    }

    FaceSelection             selection;
    vn::appfw::CommandResult refusal;
    if (!collectFaceSelection(*view, selection, refusal)) {
        co_return refusal;
    }
    if (selection.face_ids.size() != 1u) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "Select one face to modify"));
    }

    const vn::String stage_label = vn::appfw::translate("brepstudio", "Modifying the face");
    co_return co_await runBrepEditCommand(
      context, document, stage_label,
      [part = selection.part, body = selection.body, face_id = selection.face_ids.front(), value = *distance](
        const BrepDocument::EditRequest& request, vn::progress::ProgressRange progress) {
          return kit::offsetFaceInAssembly(*request.assembly, part, body, face_id, value, request.options,
                                           request.cache, std::move(progress));
      });
}

} // namespace brepstudio
