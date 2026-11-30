#include "TestPlugin.hpp"

#include <stdexcept>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/plugin_export.hpp>

#include "commands/HelloCommand.hpp"
#include "commands/WaitCommand.hpp"

namespace vn::test_plugin
{

VN_OBJECT_META_IMPL(TestPlugin, vn::appfw::Plugin)
VN_OBJECT_META_IMPL(WaitCommand, vn::appfw::Command)

TestPlugin::TestPlugin() = default;

vn::async::Task<void> TestPlugin::load(vn::appfw::PluginLoadContext* context)
{
    // Test hook (see the header): a normal run never sets this key.
    if (context != nullptr) {
        if (vn::raw_ptr<vn::appfw::Application> app = context->application(); app != nullptr) {
            if (vn::appfw::ConfigManager* config = app->configManager(); config != nullptr) {
                if (config->getBool(u8"plugins.test_plugin.fail_load", false)) {
                    throw std::runtime_error("test_plugin: plugins.test_plugin.fail_load is set");
                }
            }
        }
    }

    co_await vn::appfw::Plugin::load(context);
}

vn::async::Task<void> TestPlugin::postLoad(vn::appfw::PluginLoadContext* context)
{
    if (context != nullptr) {
        // Ignored on purpose: the plugin is loaded again by later cases in the same process, and a taken name is not an
        // error there (the command is already owned by this plugin).
        static_cast<void>(context->registerCommand<HelloCommand>(String(u8"test_runtime_hello")));
    }

    co_await vn::appfw::Plugin::postLoad(context);
}

} // namespace vn::test_plugin

// 宏在**全局命名空间**展开（VN_DEFINE_MODULE_COMMAND_QUEUE() 在 vn::appfw::detail 里定义函数，
// 要求展开位置必须包着那个命名空间），所以类名写成全限定名 —— 同 demo_plugin 与 model_viewer。
VN_DECLARE_PLUGIN(vn::test_plugin::TestPlugin,
                  u8"8581747e-3f23-4da0-8fea-c0dfdb78e098",
                  u8"test_plugin",
                  u8"测试插件",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"测试插件：依赖应用外壳",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/test_plugin",
                  u8"",
                  { u8"app_shell" })
