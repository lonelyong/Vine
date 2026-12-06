#include <meshstudio/kit/MergeOperation.hpp>

namespace meshstudio::kit
{

MergeOperation::MergeOperation(const MergeOptions& options) noexcept
    : options_(options)
{
}

void MergeOperation::setRoots(std::span<const std::uint32_t> roots)
{
    roots_.assign(roots.begin(), roots.end());
}

vn::String MergeOperation::name() const
{
    return vn::String(u8"merge");
}

OperationResult MergeOperation::apply(vn::models::Model& model, vn::progress::ProgressRange) const
{
    return mergeNodes(model, roots_, options_).result;
}

} // namespace meshstudio::kit
