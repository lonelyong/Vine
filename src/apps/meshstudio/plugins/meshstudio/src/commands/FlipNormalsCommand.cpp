#include "FlipNormalsCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshEditSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(FlipNormalsCommand, vn::appfw::Command)

vn::String FlipNormalsCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String FlipNormalsCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Reverse face winding and negate normals");
}

vn::appfw::CommandRequirements FlipNormalsCommand::requirements() const
{
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability FlipNormalsCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return requireMeshFaces(context, requirements());
}

vn::async::Task<vn::appfw::CommandResult> FlipNormalsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Flipping normals"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::flipNormals(working, std::move(range));
      });
}

} // namespace meshstudio
