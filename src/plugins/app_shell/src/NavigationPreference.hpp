#pragma once

#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/graphics/CameraManipulator.hpp>

namespace vn::appfw
{
class ConfigManager;
class PluginLoadContext;
} // namespace vn::appfw

namespace vn::app_shell
{

/**
 * @brief The configuration key the navigation preference is stored under.
 *
 * @details
 * - `general.behavior.*` is where a habit about the APPLICATION lives - it is neither theme (appearance) nor a
 *   rendering rule, so it does not sit under `rendering`.
 * - The stored value is one of the strings `navigationModeValue()` produces, never the enumerator's number: a
 *   configuration file is read by more than one build, and a number would silently change meaning the day the
 *   enumerator grows (`G4`).
 *
 * @return The dot-separated key; it lives as long as the process.
 */
const vn::String& navigationModeConfigKey();

/**
 * @brief The stable value a mode is stored and identified by (`turntable` / `trackball` / `first_person`).
 *
 * @details
 * - ONE VOCABULARY, TWO READERS: the configuration item and the ribbon combo's item ids are the same three strings,
 *   so "what the user picked" needs no translation between the two (`G1`).
 *
 * @param mode Mode to name.
 * @return The value string.
 */
vn::String navigationModeValue(vn::graphics::CameraManipulator::Mode mode);

/**
 * @brief The mode a stored value names; an unknown or empty value is the default (`Orbit`).
 *
 * @param value Stored value (see navigationModeValue()).
 * @return The mode, or `Orbit` when the value names none.
 */
vn::graphics::CameraManipulator::Mode navigationModeFromValue(const vn::String& value);

/**
 * @brief Describes the preference in the configuration window, under `General / Behavior`.
 *
 * @details
 * - Registration is only the DESCRIPTOR: it makes the key readable and editable where the user states preferences,
 *   and the load context records which plugin owns it. A host with no load context (a console front end, a suite)
 *   reads the same value through `CameraManipulator::preferredMode()` and persists nothing.
 * - A key another owner already registered is not an error: the value still works and is described by that owner.
 *
 * @param context The shell plugin's load context; may be null, in which case nothing is registered.
 */
void registerNavigationPreference(vn::appfw::PluginLoadContext* context);

/**
 * @brief Keeps the stored value and the live preference in step while it exists, and disconnects when it dies.
 *
 * @details
 * - The LIVE value is `CameraManipulator::preferredMode()` - every manipulator starts in it and follows it - and this
 *   link makes the stored value follow the live one and the live one follow the stored one. The two writes cannot
 *   echo: `setPreferredMode()` ignores a write of the value it already has, and `ConfigManager` only raises `changed`
 *   for a value it actually stored.
 * - The stored value is the STARTING point when it exists (a preference outlives the process that set it); otherwise
 *   the current preference is written down, so the configuration window shows what is in force.
 * - AN OBJECT, NOT A FUNCTION WITH STATIC CONNECTIONS (`G1` `G10`): whoever installs the link owns it, so the two
 *   subscriptions end with their owner instead of outliving the configuration manager they name. The shell keeps one
 *   for the process; a case keeps one for its scope and lets it go.
 * - Separate from `registerNavigationPreference()` on purpose: the descriptor needs a plugin context, the link needs
 *   only a `ConfigManager`, so a case drives the link without building an application.
 */
class NavigationPreferenceLink {
  public:
    /**
     * @brief Links a configuration manager to the live navigation preference.
     *
     * @param config The application's configuration manager; BORROWED and it must outlive this link.
     */
    explicit NavigationPreferenceLink(vn::appfw::ConfigManager& config);

    NavigationPreferenceLink(const NavigationPreferenceLink&)            = delete;
    NavigationPreferenceLink& operator=(const NavigationPreferenceLink&) = delete;
    NavigationPreferenceLink(NavigationPreferenceLink&&)                 = delete;
    NavigationPreferenceLink& operator=(NavigationPreferenceLink&&)      = delete;

    /// Disconnects both directions; the value each side last stated stays as it is.
    ~NavigationPreferenceLink();

  private:
    /// Stored value -> live preference.
    vn::Connection config_to_preference_;
    /// Live preference -> stored value.
    vn::Connection preference_to_config_;
};

} // namespace vn::app_shell
