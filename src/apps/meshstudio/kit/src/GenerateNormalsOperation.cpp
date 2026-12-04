#include <vine/meshstudio/kit/GenerateNormalsOperation.hpp>

namespace vn::meshstudio::kit
{

GenerateNormalsOperation::GenerateNormalsOperation(const NormalsOptions& options) noexcept
    : options_(options)
{
}

vn::String GenerateNormalsOperation::name() const
{
    return vn::String(u8"generate_normals");
}

OperationResult GenerateNormalsOperation::apply(vn::models::Model& model) const
{
    return generateNormals(model, options_);
}

} // namespace vn::meshstudio::kit
