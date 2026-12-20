#include <vine/graphics/LightSet.hpp>

#include <utility>

VN_GRAPHICS_NS_BEGIN

LightSet::LightSet(std::vector<LightValue> values)
  : values_(std::move(values))
{
}

sptr<const LightSet> LightSet::create(std::vector<LightValue> values)
{
    // One block for the control record and the set, made here and never again for this publication (the friend
    // declaration in the class lets `vn::make_shared` reach the private constructor).
    return vn::make_shared<LightSet>(std::move(values));
}

std::span<const LightValue> LightSet::values() const noexcept
{
    return std::span<const LightValue>(values_.data(), values_.size());
}

std::size_t LightSet::size() const noexcept
{
    return values_.size();
}

bool LightSet::empty() const noexcept
{
    return values_.empty();
}

VN_GRAPHICS_NS_END
