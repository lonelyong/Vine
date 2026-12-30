#include "FlipNormalsCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(FlipNormalsCommand, vn::appfw::Command)

vn::String FlipNormalsCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String FlipNormalsCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Flip triangle winding and normals");
}

vn::appfw::CommandRequirements FlipNormalsCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> FlipNormalsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }
    MeshDocument::EditRequest request = document->beginEdit();
    if (request.model == nullptr) {
        co_return noMeshDocument();
    }
    co_return commitMeshEdit(*document, request, kit::flipNormals(*request.model));
}

} // namespace meshstudio
