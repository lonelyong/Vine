#include <vine/appfw/cli/CliAppBuilder.hpp>

#include <utility>

#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/cli/CliApplication.hpp>

VN_APPFW_NS_BEGIN

std::unique_ptr<CliApplication> createCliApplication(const AppConfig& config,
                                                     CliInvocation    invocation,
                                                     int              argc,
                                                     char**           argv)
{
    AppConfig resolved = config;

    // The console leaf's structural fact: a process with no QApplication cannot build widgets. `Render` stays whatever
    // the product declared, because a headless render server is a legal product.
    resolved.host.kind         = HostKind::Console;
    resolved.host.capabilities = resolved.host.capabilities & ~HostCapability::Widgets;

    // One application of the run flags: persistence, plugin policy and paths are mapped here, and the two process-wide
    // facts (skip list, built-in plugin directory) are set before the manager can discover anything.
    invocation.applyTo(resolved);
    PluginManager::setSkipList(invocation.skip_plugins);
    if (!resolved.built_in_plugin_dir.empty()) {
        PluginManager::setBuiltInPluginDirectory(resolved.built_in_plugin_dir);
    }

    return std::make_unique<CliApplication>(resolved, std::move(invocation), argc, argv);
}

VN_APPFW_NS_END
