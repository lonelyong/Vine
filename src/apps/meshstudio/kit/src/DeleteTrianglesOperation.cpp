#include <vine/meshstudio/kit/DeleteTrianglesOperation.hpp>

#include <utility>

namespace vn::meshstudio::kit
{

DeleteTrianglesOperation::DeleteTrianglesOperation(std::vector<TriangleRef> triangles)
    : triangles_(std::move(triangles))
{
}

void DeleteTrianglesOperation::setTriangles(std::span<const TriangleRef> triangles)
{
    triangles_.assign(triangles.begin(), triangles.end());
}

vn::String DeleteTrianglesOperation::name() const
{
    return vn::String(u8"delete_triangles");
}

OperationResult DeleteTrianglesOperation::apply(vn::models::Model& model) const
{
    return deleteTriangles(model, triangles_);
}

} // namespace vn::meshstudio::kit
