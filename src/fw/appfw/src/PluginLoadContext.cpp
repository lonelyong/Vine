#include <vine/appfw/PluginLoadContext.hpp>

#include <filesystem>
#include <system_error>
#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/logging/Log.hpp>

#include "RegistrationOwnerScope.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief Converts a String to a std::string for fmt-based logging.
 */
std::string toUtf8(const String& s)
{
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

} // namespace

struct PluginLoadContext::Impl {
    Application* app = nullptr;
    String       plugin_name;
};

PluginLoadContext::PluginLoadContext(Application* app, String plugin_name)
  : d(new Impl)
{
    d->app         = app;
    d->plugin_name = std::move(plugin_name);
}

PluginLoadContext::~PluginLoadContext() = default;

raw_ptr<Application> PluginLoadContext::application() const
{
    return d->app;
}

std::stop_token PluginLoadContext::stopToken() const
{
    // The token belongs to the boot, which reports through the process-wide sink; without a boot (a plugin loaded by a
    // test or a tool) there is nothing to cancel, and the default token says exactly that.
    if (const StartupProgress* const progress = StartupProgress::current(); progress != nullptr) {
        return progress->stopToken();
    }
    return {};
}

raw_ptr<ConfigRegistry> PluginLoadContext::configRegistry() const
{
    return d->app ? d->app->configRegistry() : nullptr;
}

raw_ptr<CommandManager> PluginLoadContext::commandManager() const
{
    return d->app ? d->app->commandManager() : nullptr;
}

raw_ptr<EventBus> PluginLoadContext::eventBus() const
{
    return d->app ? d->app->eventBus() : nullptr;
}

const String& PluginLoadContext::pluginName() const
{
    return d->plugin_name;
}

std::filesystem::path PluginLoadContext::ensureDataDirectory()
{
    if (d->app == nullptr || d->plugin_name.empty()) {
        return {};
    }

    // Keyed by the plugin name so the same plugin keeps its files when its
    // library is moved (e.g. a user-installed plugin living outside the
    // application directory).
    const std::u8string   name(d->plugin_name);
    std::filesystem::path dir = d->app->pluginDataDirectory() / std::filesystem::path(name);

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        VN_LOGW("Could not create the data directory '{}' for plugin '{}': {}", dir.string(), toUtf8(d->plugin_name), ec.message());
        return {};
    }
    return dir;
}

bool PluginLoadContext::registerConfigItem(StandardCategory cat, StandardGroup grp, const ConfigItem& item)
{
    auto* reg = configRegistry();
    return reg ? reg->addItem(cat, grp, item, d->plugin_name) : false;
}

bool PluginLoadContext::registerCommand(TypeId command_class, String name, std::function<Command*()> factory)
{
    CommandManager* const commands = commandManager();
    if (commands == nullptr || d->plugin_name.empty()) {
        return false;
    }

    // The tag is set around THIS call and restored straight away: a hook that registers after a `co_await` is still
    // attributed to its plugin, and nothing the main thread delivers while the hook is suspended is (see the note on
    // the declaration).
    RegistrationOwnerScope owner_scope(commands, d->plugin_name);
    return commands->registerCommand(command_class, std::move(name), std::move(factory));
}

std::vector<const ConfigItem*> PluginLoadContext::registeredConfigs() const
{
    auto* reg = configRegistry();
    return reg ? reg->itemsForPlugin(d->plugin_name) : std::vector<const ConfigItem*>{};
}

bool PluginLoadContext::registerCommandOutputFormatter(std::unique_ptr<ICommandOutputFormatter> formatter)
{
    CommandManager* const commands = commandManager();
    if (commands == nullptr) {
        return false;
    }

    // The tag is set around THIS call, exactly as registerCommand() does it: a hook that registers after a `co_await`
    // is still attributed to its plugin, and nothing the main thread delivers while the hook is suspended is.
    RegistrationOwnerScope owner_scope(commands, d->plugin_name);
    return commands->registerCommandOutputFormatter(std::move(formatter));
}

VN_APPFW_NS_END
