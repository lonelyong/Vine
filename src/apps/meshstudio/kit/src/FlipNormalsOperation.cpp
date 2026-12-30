#include <meshstudio/kit/FlipNormalsOperation.hpp>

namespace meshstudio::kit
{
vn::String FlipNormalsOperation::name() const
{
    return vn::String(u8"flip_normals");
}
OperationResult FlipNormalsOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    (void)progress;
    return flipNormals(model);
}
} // namespace meshstudio::kit
