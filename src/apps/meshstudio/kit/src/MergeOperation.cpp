#include <meshstudio/kit/MergeOperation.hpp>

#include <utility>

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

OperationResult MergeOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    return mergeNodes(model, roots_, options_, std::move(progress)).result;
}

} // namespace meshstudio::kit
