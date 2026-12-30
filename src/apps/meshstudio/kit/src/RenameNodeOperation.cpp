#include <meshstudio/kit/RenameNodeOperation.hpp>

#include <utility>

namespace meshstudio::kit
{

RenameNodeOperation::RenameNodeOperation(const std::uint32_t node, vn::String name)
  : node_(node)
  , name_(std::move(name))
{
}

vn::String RenameNodeOperation::name() const
{
    return vn::String(u8"rename_node");
}

OperationResult RenameNodeOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    (void)progress;
    return renameNode(model, node_, name_);
}

} // namespace meshstudio::kit
