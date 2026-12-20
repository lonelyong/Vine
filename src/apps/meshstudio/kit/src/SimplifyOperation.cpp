#include <meshstudio/kit/SimplifyOperation.hpp>

#include <utility>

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

OperationResult SimplifyOperation::apply(vn::models::Model& model, vn::progress::ProgressRange progress) const
{
    return simplify(model, options_, std::move(progress));
}

} // namespace meshstudio::kit
