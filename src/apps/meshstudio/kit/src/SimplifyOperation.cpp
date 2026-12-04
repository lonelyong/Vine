#include <meshstudio/kit/SimplifyOperation.hpp>

namespace meshstudio::kit
{

SimplifyOperation::SimplifyOperation(const SimplifyOptions& options) noexcept
    : options_(options)
{
}

vn::String SimplifyOperation::name() const
{
    return vn::String(u8"simplify");
}

OperationResult SimplifyOperation::apply(vn::models::Model& model) const
{
    return simplify(model, options_);
}

} // namespace meshstudio::kit
