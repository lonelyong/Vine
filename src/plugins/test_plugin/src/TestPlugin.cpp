#include "TestPlugin.hpp"

#include <stdexcept>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/plugin_export.hpp>

#include "commands/HelloCommand.hpp"
#include "commands/WaitCommand.hpp"

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(TestPlugin, Plugin)
VN_OBJECT_META_IMPL(WaitCommand, Command)

TestPlugin::TestPlugin() = default;

vn::async::Task<void> TestPlugin::load(PluginLoadContext* context)
{
    // Test hook (see the header): a normal run never sets this key.
    if (context != nullptr) {
        if (raw_ptr<Application> app = context->application(); app != nullptr) {
            if (ConfigManager* config = app->configManager(); config != nullptr) {
                if (config->getBool(u8"plugins.test_plugin.fail_load", false)) {
                    throw std::runtime_error("test_plugin: plugins.test_plugin.fail_load is set");
                }
            }
        }
    }

    co_await Plugin::load(context);
}

vn::async::Task<void> TestPlugin::postLoad(PluginLoadContext* context)
{
    if (context != nullptr) {
        // Ignored on purpose: the plugin is loaded again by later cases in the same process, and a taken name is not an
        // error there (the command is already owned by this plugin).
        static_cast<void>(context->registerCommand<HelloCommand>(String(u8"test_runtime_hello")));
    }

    co_await Plugin::postLoad(context);
}

VN_DECLARE_PLUGIN(TestPlugin,
                  u8"8581747e-3f23-4da0-8fea-c0dfdb78e098",
                  u8"test_plugin",
                  u8"测试插件",
                  u8"1.0.0",
                  u8"测试插件：依赖应用外壳",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/test_plugin",
                  u8"",
                  { u8"app_shell" })

VN_APPFW_NS_END
