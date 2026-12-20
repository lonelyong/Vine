#include <vine/appfw/gui/GuiAppBuilder.hpp>

#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

VN_APPFWGUI_NS_BEGIN

std::unique_ptr<GuiApplication> createGuiApplication(const AppConfig& config, int argc, char** argv)
{
    if (!config.built_in_plugin_dir.empty()) {
        PluginManager::setBuiltInPluginDirectory(config.built_in_plugin_dir);
    }

    // The leaf resolves the one capability it structurally guarantees: a windowed application can build widgets. The
    // product still declares Render itself, because a QApplication says nothing about a render backend. The whole
    // config is copied, so the caller's value is not modified and no later reader can see a different host.
    AppConfig resolved           = config;
    resolved.host.capabilities   = resolved.host.capabilities | HostCapability::Widgets;
    if (resolved.host.kind == HostKind::Unspecified) {
        resolved.host.kind = HostKind::Desktop;
    }

    // The constructor does the rest: the identity, the QApplication, the user IO, the configuration file and the
    // windows. The startup frame comes from AppConfig::splash and resolves an empty title to the application name
    // itself, so nothing has to be patched in here.
    return std::make_unique<GuiApplication>(resolved, argc, argv);
}

VN_APPFWGUI_NS_END
