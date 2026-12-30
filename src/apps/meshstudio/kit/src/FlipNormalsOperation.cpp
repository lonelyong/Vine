#include <meshstudio/kit/FlipNormalsOperation.hpp>

#include <utility>

namespace meshstudio::kit
{
vn::String FlipNormalsOperation::name() const
{
    return vn::String(u8"flip_normals");
}
OperationResult FlipNormalsOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    return flipNormals(model, std::move(progress));
}
} // namespace meshstudio::kit
