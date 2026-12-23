#pragma once

#include <vine/appfw/Plugin.hpp>
#include <vine/backend_vk/backend_vk_global.hpp>

VN_APPFW_NS_BEGIN
class PluginLoadContext;
VN_APPFW_NS_END

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief appfw plugin exposing the direct-Vulkan backend ("vk").
 *
 * @details
 * - On `load()` it registers the "vk" factory into `RenderBackendRegistry`, so a host can create the backend by name
 *   without a compile-time dependency on this plugin (`.ai/design/vk-backend.md` 2.1).
 * - `unload()` tears nothing down: the registry does not own the factory and the module stays mapped for the process
 *   lifetime, which is `Plugin`'s contract.
 */
class VN_BACKEND_VK_API Plugin final : public vn::appfw::Plugin {
  public:
    Plugin();
    ~Plugin() override;

  public:
    /**
     * @brief Registers the backend factory, with the plugin's data directory as the default cache directory.
     *
     * @details
     * - The directory comes from `PluginLoadContext::ensureDataDirectory()` and is handed to the factory as a DEFAULT
     *   (a `DeviceDesc` that states its own keeps it).
     * - Registration is the plugin shell's one hand-over: the registry keeps the factory for the process lifetime and
     *   checks the render-backend ABI revision before it trusts it.
     *
     * @param context Load context whose data directory supplies the default cache directory.
     * @return A task that completes when the factory is registered.
     */
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    /**
     * @brief Does nothing (see the class note).
     *
     * @param context Load context.
     */
    void unload(vn::appfw::PluginLoadContext* context) override;
};

VN_BACKEND_VK_NS_END
