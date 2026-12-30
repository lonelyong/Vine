#include <meshstudio/kit/WeldVerticesOperation.hpp>

#include <utility>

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
    return weldVertices(model, options_, std::move(progress));
}
} // namespace meshstudio::kit
