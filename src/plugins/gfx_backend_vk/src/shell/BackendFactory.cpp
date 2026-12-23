#include <vine/backend_vk/shell/BackendFactory.hpp>

#include <vine/backend_vk/internal/Device.hpp>

VN_BACKEND_VK_NS_BEGIN

BackendFactory::BackendFactory()  = default;
BackendFactory::~BackendFactory() = default;

vn::graphics::RenderBackendInfo BackendFactory::info() const
{
    return vn::graphics::RenderBackendInfo{
        u8"vk",                            // name
        u8"vk (直连 Vulkan)",               // display_name
        u8"直接调用 Vulkan 的渲染后端",      // description
        u8"0.1.0",                          // version
        u8"Vine",                           // vendor
        vn::graphics::RenderApi::Vulkan,    // api_flags
    };
}

vn::sptr<vn::graphics::RenderBackend> BackendFactory::create(const vn::graphics::DeviceDesc& desc)
{
    // THE DEFAULT IS APPLIED HERE, ONCE (see the header): the device below never has to ask who created it.
    vn::graphics::DeviceDesc effective = desc;
    if (effective.cache_directory.empty()) {
        effective.cache_directory = default_cache_directory_;
    }
    return vn::make_shared<Device>(effective);
}

void BackendFactory::setDefaultCacheDirectory(vn::String directory)
{
    default_cache_directory_ = std::move(directory);
}

const vn::String& BackendFactory::defaultCacheDirectory() const noexcept
{
    return default_cache_directory_;
}

VN_BACKEND_VK_NS_END
