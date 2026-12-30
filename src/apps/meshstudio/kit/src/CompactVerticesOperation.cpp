#include <meshstudio/kit/CompactVerticesOperation.hpp>

#include <utility>

namespace meshstudio::kit
{
vn::String CompactVerticesOperation::name() const
{
    return vn::String(u8"compact_vertices");
}
OperationResult CompactVerticesOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    return compactVertices(model, std::move(progress));
}
} // namespace meshstudio::kit
