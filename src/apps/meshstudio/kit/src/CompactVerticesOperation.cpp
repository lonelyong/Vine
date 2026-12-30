#include <meshstudio/kit/CompactVerticesOperation.hpp>

namespace meshstudio::kit
{
vn::String CompactVerticesOperation::name() const
{
    return vn::String(u8"compact_vertices");
}
OperationResult CompactVerticesOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    (void)progress;
    return compactVertices(model);
}
} // namespace meshstudio::kit
