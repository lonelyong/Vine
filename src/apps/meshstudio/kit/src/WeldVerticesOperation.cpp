#include <meshstudio/kit/WeldVerticesOperation.hpp>

namespace meshstudio::kit
{
WeldVerticesOperation::WeldVerticesOperation(const WeldOptions& options) noexcept
  : options_(options)
{}
vn::String WeldVerticesOperation::name() const
{
    return vn::String(u8"weld_vertices");
}
OperationResult WeldVerticesOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    (void)progress;
    return weldVertices(model, options_);
}
} // namespace meshstudio::kit
