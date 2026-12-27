#include "DeleteFaceCommand.hpp"

#include <span>
#include <utility>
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

    FaceSelection             selection;
    vn::appfw::CommandResult refusal;
    if (!collectFaceSelection(*view, selection, refusal)) {
        co_return refusal;
    }

    const vn::String stage_label = vn::appfw::translate("brepstudio", "Deleting faces");
    co_return co_await runBrepEditCommand(
      context, document, stage_label,
      [part = selection.part, body = selection.body, face_ids = selection.face_ids](
        const BrepDocument::EditRequest& request, vn::progress::ProgressRange progress) {
          return kit::deleteFacesInAssembly(*request.assembly, part, body, face_ids, request.options, request.cache,
                                            std::move(progress));
      });
}

} // namespace brepstudio
