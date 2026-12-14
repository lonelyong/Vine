#pragma once

#include "appfw_global.hpp"

#include <cstdint>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Why `PluginManager::installPlugin()` did not install the plugin.
 *
 * @details
 * - One value per refusal the manager can state, so a host that can act on a refusal does not parse a sentence:
 *   `RootNotWritable` is the AllUsers-without-privileges case a dialog offers the per-user scope for, `BundleBusy` is
 *   "the loaded module is still mapped, restart and try again", and `NotOnePlugin` / `UnusablePlugin` separate "that
 *   location is not an installable plugin" from "the filesystem failed".
 * - `None` is the installed answer; `PluginInstallResult::isInstalled()` derives from it.
 */
enum class PluginInstallRefusal : std::uint8_t
{
    None,            // The plugin was installed.
    InvalidSource,   // The path is empty, missing or not a readable location.
    NotOnePlugin,    // The location holds no plugin library, or more than one.
    UnusablePlugin,  // The library is not a Vine plugin, or this host's ABI/release refuses it.
    ScopeRefused,    // PluginScope::BuiltIn: what ships with the application is not user-installed.
    NoProductRoot,   // A product install was asked for without a product id.
    InvalidId,       // Neither the plugin name nor the module stem is a usable file name.
    RootNotWritable, // No writable registration/install root for that scope and domain.
    BundleBusy,      // The installed bundle is still mapped; restart the application and retry.
    WriteFailed,     // The staging copy, the swap or the registration write failed.
};

/**
 * @brief The outcome of one `PluginManager::installPlugin()` call: the registration id, or why there is none.
 *
 * @details
 * - THE OUTCOME IS ONE FACT: the refusal kind is the whole answer and `isInstalled()` derives from it, so a result
 *   cannot carry an id AND a refusal (`G1`, `G4`). `id` is the registration id on success and empty otherwise;
 *   `reason` is an English sentence for a log, a test or a host that cannot translate its own message.
 * - The type is built by the manager's factories, not by a caller: `installed(id)` and `refused(kind, reason)` are
 *   the only ways to make one, so the two fields cannot disagree.
 * - `RootNotWritable` is what a UI tests before offering "install for the current user only"; `BundleBusy` is the
 *   "restart first" case. A host presents its own translated sentence for the refusal kind and uses `reason` for the
 *   diagnostic line.
 */
class VN_APPFW_API PluginInstallResult {
  public:
    PluginInstallResult() = delete;

    /**
     * @brief Records a successful install.
     *
     * @param id Registration id the install wrote; must not be empty.
     * @return The installed outcome.
     */
    static PluginInstallResult installed(String id);

    /**
     * @brief Records a refused install.
     *
     * @param refusal Why nothing was installed; must not be `None`.
     * @param reason  English sentence naming the failure; may be empty.
     * @return The refused outcome.
     */
    static PluginInstallResult refused(PluginInstallRefusal refusal, String reason);

  public:
    /**
     * @brief Returns whether the plugin was installed.
     *
     * @return true exactly when refusal() is `None`.
     */
    [[nodiscard]] bool isInstalled() const noexcept;

    /**
     * @brief Returns the registration id.
     *
     * @return The id on success; empty when the install was refused.
     */
    [[nodiscard]] const String& id() const noexcept;

    /**
     * @brief Returns why the install was refused.
     *
     * @return The refusal kind; `None` exactly when the plugin was installed.
     */
    [[nodiscard]] PluginInstallRefusal refusal() const noexcept;

    /**
     * @brief Returns the manager's English sentence for the failure.
     *
     * @return The sentence; empty for a successful install.
     */
    [[nodiscard]] const String& reason() const noexcept;

  private:
    PluginInstallResult(PluginInstallRefusal refusal, String id, String reason);

    String               id_;
    PluginInstallRefusal refusal_;
    String               reason_;
};

/**
 * @brief Why `PluginManager::uninstallPlugin()` did not remove the registration.
 *
 * @details
 * - `None` is the removed answer; `NotFound` means no registration with that id exists in the named scope/domain,
 *   and `WriteFailed` means the registration file could not be deleted. A bundle that stays behind after its
 *   registration is gone is NOT a failure: the plugin no longer loads, and the manager logs the stray directory.
 */
enum class PluginUninstallRefusal : std::uint8_t
{
    None,          // The registration was removed.
    InvalidId,     // The id is not a usable registration id.
    NotFound,      // No registration with that id exists in the named scope/domain.
    WriteFailed,   // The registration file exists but could not be removed.
};

/**
 * @brief The outcome of one `PluginManager::uninstallPlugin()` call.
 *
 * @details
 * - One stored fact, like `PluginInstallResult`: the refusal kind, with `isRemoved()` derived from `None`.
 *   `reason` is the manager's English sentence for a diagnostic.
 */
class VN_APPFW_API PluginUninstallResult {
  public:
    PluginUninstallResult() = delete;

    /**
     * @brief Records a successful uninstall.
     *
     * @return The removed outcome.
     */
    static PluginUninstallResult removed();

    /**
     * @brief Records a refused uninstall.
     *
     * @param refusal Why nothing was removed; must not be `None`.
     * @param reason  English sentence naming the failure; may be empty.
     * @return The refused outcome.
     */
    static PluginUninstallResult refused(PluginUninstallRefusal refusal, String reason);

  public:
    /**
     * @brief Returns whether the registration was removed.
     *
     * @return true exactly when refusal() is `None`.
     */
    [[nodiscard]] bool isRemoved() const noexcept;

    /**
     * @brief Returns why the uninstall was refused.
     *
     * @return The refusal kind; `None` exactly when the registration was removed.
     */
    [[nodiscard]] PluginUninstallRefusal refusal() const noexcept;

    /**
     * @brief Returns the manager's English sentence for the failure.
     *
     * @return The sentence; empty for a successful uninstall.
     */
    [[nodiscard]] const String& reason() const noexcept;

  private:
    explicit PluginUninstallResult(PluginUninstallRefusal refusal, String reason);

    PluginUninstallRefusal refusal_;
    String                 reason_;
};

VN_APPFW_NS_END
