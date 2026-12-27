#include <meshstudio/kit/GenerateNormalsOperation.hpp>

#include <utility>

namespace meshstudio::kit
{

GenerateNormalsOperation::GenerateNormalsOperation(const GenerateNormalsOptions& options) noexcept
    : options_(options)
{
}

vn::String GenerateNormalsOperation::name() const
{
    return vn::String(u8"generate_normals");
}

OperationResult GenerateNormalsOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    return generateNormals(model, options_, std::move(progress));
}

} // namespace meshstudio::kit
