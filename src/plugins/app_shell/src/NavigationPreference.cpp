#include "NavigationPreference.hpp"

#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigStandard.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

namespace vn::app_shell
{

namespace
{

constexpr const char8_t* kTurntableValue   = u8"turntable";
constexpr const char8_t* kTrackballValue   = u8"trackball";
constexpr const char8_t* kFirstPersonValue = u8"first_person";

/**
 * @brief The stored value -> live preference subscription.
 *
 * Static, not a member: the shell is installed once and lives as long as the process, exactly like the console
 * router's own config connection. Assigning replaces whatever an earlier installation left behind.
 *
 * @return The connection the shell keeps.
 */
vn::Connection& configSubscription()
{
    static vn::Connection s_subscription;
    return s_subscription;
}

/**
 * @brief The live preference -> stored value subscription (see configSubscription()).
 *
 * @return The connection the shell keeps.
 */
vn::Connection& preferenceSubscription()
{
    static vn::Connection s_subscription;
    return s_subscription;
}

} // namespace

const vn::String& navigationModeConfigKey()
{
    static const vn::String s_key(u8"general.behavior.navigation_mode");
    return s_key;
}

vn::String navigationModeValue(vn::graphics::CameraManipulator::Mode mode)
{
    switch (mode) {
    case vn::graphics::CameraManipulator::Mode::Trackball: return vn::String(kTrackballValue);
    case vn::graphics::CameraManipulator::Mode::FirstPerson: return vn::String(kFirstPersonValue);
    case vn::graphics::CameraManipulator::Mode::Orbit: break;
    }
    return vn::String(kTurntableValue);
}

vn::graphics::CameraManipulator::Mode navigationModeFromValue(const vn::String& value)
{
    if (value == vn::String(kTrackballValue)) {
        return vn::graphics::CameraManipulator::Mode::Trackball;
    }
    if (value == vn::String(kFirstPersonValue)) {
        return vn::graphics::CameraManipulator::Mode::FirstPerson;
    }
    // An unknown value is the default, not an error: a configuration file written by another build must leave the
    // user navigating rather than refuse to start.
    return vn::graphics::CameraManipulator::Mode::Orbit;
}

void registerNavigationPreference(vn::appfw::PluginLoadContext* context)
{
    if (context == nullptr) {
        return;
    }

    // THE PREFERENCE IS A CONFIGURATION ITEM, so the configuration window can state it without the ribbon and the
    // ribbon can state it without the window: both read and write the same key, and neither owns a copy.
    vn::appfw::ConfigItem item(navigationModeConfigKey(), vn::appfw::translate("app_shell", "Navigation mode"),
                               vn::appfw::ConfigItemType::Choice);
    item.description(vn::appfw::translate("app_shell", "How dragging turns the 3D view"))
        .defaultValue(navigationModeValue(vn::graphics::CameraManipulator::Mode::Orbit))
        .choices({
            { navigationModeValue(vn::graphics::CameraManipulator::Mode::Orbit), vn::appfw::translate("app_shell", "Turntable") },
            { navigationModeValue(vn::graphics::CameraManipulator::Mode::Trackball), vn::appfw::translate("app_shell", "Trackball") },
            { navigationModeValue(vn::graphics::CameraManipulator::Mode::FirstPerson), vn::appfw::translate("app_shell", "First person") },
        });
    if (!context->registerConfigItem(vn::appfw::StandardCategory::General, vn::appfw::StandardGroup::Behavior, item)) {
        // A key another plugin already registered: the value still works, it is simply described by that owner.
        VN_LOGW("app_shell: the navigation preference key is already registered by another owner");
    }
}

NavigationPreferenceLink::NavigationPreferenceLink(vn::appfw::ConfigManager& config)
{
    const vn::String& key = navigationModeConfigKey();
    if (config.contains(key)) {
        // The stored value is the starting point: a preference outlives the process that set it.
        vn::graphics::CameraManipulator::setPreferredMode(navigationModeFromValue(config.getString(key, vn::String())));
    }
    else {
        config.setString(key, navigationModeValue(vn::graphics::CameraManipulator::preferredMode()));
    }

    config_to_preference_ = config.changed.connect([](vn::appfw::ConfigManager& manager, vn::appfw::ConfigChangedEventArgs& args) {
        if (args.key() == navigationModeConfigKey()) {
            vn::graphics::CameraManipulator::setPreferredMode(
                navigationModeFromValue(manager.getString(navigationModeConfigKey(), vn::String())));
        }
    });
    preference_to_config_ = vn::graphics::CameraManipulator::preferredModeChanged().connect(
        [&config](vn::graphics::CameraManipulator::Mode mode) { config.setString(navigationModeConfigKey(), navigationModeValue(mode)); });
}

NavigationPreferenceLink::~NavigationPreferenceLink() = default;

} // namespace vn::app_shell
