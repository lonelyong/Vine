#include "CompactVerticesCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshEditSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(CompactVerticesCommand, vn::appfw::Command)

vn::String CompactVerticesCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String CompactVerticesCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Remove vertices no face uses");
}

vn::appfw::CommandRequirements CompactVerticesCommand::requirements() const
{
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability CompactVerticesCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return requireMeshFaces(context, requirements());
}

vn::async::Task<vn::appfw::CommandResult> CompactVerticesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Compacting vertices"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::compactVertices(working, std::move(range));
      });
}

} // namespace meshstudio
