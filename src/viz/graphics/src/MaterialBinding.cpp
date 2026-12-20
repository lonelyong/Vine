#include <vine/graphics/MaterialBinding.hpp>

#include <utility>

VN_GRAPHICS_NS_BEGIN

MaterialBinding::MaterialBinding(sptr<Material> asset)
{
    if (asset != nullptr) {
        target_.emplace<sptr<Material>>(std::move(asset));
    }
}

MaterialBinding::MaterialBinding(sptr<MaterialInstance> instance)
{
    if (instance != nullptr) {
        target_.emplace<sptr<MaterialInstance>>(std::move(instance));
    }
}

bool MaterialBinding::empty() const noexcept
{
    return std::holds_alternative<std::monostate>(target_);
}

bool MaterialBinding::isInstance() const noexcept
{
    return std::holds_alternative<sptr<MaterialInstance>>(target_);
}

sptr<Material> MaterialBinding::asset() const
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return *asset;
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return *instance != nullptr ? (*instance)->parent() : sptr<Material>{};
    }
    return {};
}

rptr<MaterialInstance> MaterialBinding::instance() const noexcept
{
    const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_);
    return instance != nullptr ? instance->get() : nullptr;
}

const MaterialParameters& MaterialBinding::resolved() const noexcept
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return (*asset)->resolved();
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return (*instance)->resolved();
    }
    static const MaterialParameters kDefault{};
    return kDefault;
}

std::uint64_t MaterialBinding::revision() const noexcept
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return (*asset)->revision();
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return (*instance)->revision();
    }
    return 0U;
}

sptr<const MaterialDescription> MaterialBinding::description() const
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return (*asset)->description();
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return (*instance)->description();
    }
    return {};
}

sptr<const MaterialDescription> MaterialBinding::cachedDescription() const noexcept
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return (*asset)->cachedDescription();
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return (*instance)->cachedDescription();
    }
    return {};
}

MaterialId MaterialBinding::id() const noexcept
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return (*asset)->id();
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return (*instance)->id();
    }
    return MaterialId{};
}

String MaterialBinding::name() const
{
    if (const auto* asset = std::get_if<sptr<Material>>(&target_)) {
        return (*asset)->name();
    }
    if (const auto* instance = std::get_if<sptr<MaterialInstance>>(&target_)) {
        return (*instance)->name();
    }
    return String{};
}

VN_GRAPHICS_NS_END
