#pragma once

#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/AppInfo.hpp>

namespace vn::apps {

/**
 * @brief What distinguishes one installed front end from another while both are the same product.
 *
 * @details
 * - `AppConfig::name` and the data directory stay "Vine" for every front end, so plugins installed once, the
 *   configuration and the user's plugin preferences are shared. This struct carries only what differs: the name shown
 *   to the user and the product plugin domain.
 * - `product_id` is the same stable, path-safe id `vn_add_product(... ID <id>)` gives the target: it selects
 *   `plugins/vine/<product_id>` and must match the build. Empty means "shared domain only". A product's two front ends
 *   - the GUI `vntest` and the console `vntest-cli` - declare the same id and differ only in their display names, so a
 *   content plugin installed once is visible to both.
 *
 * @note A product that needs isolation changes `AppConfig::name` in its own code; the framework does not special-case
 * a front end.
 */
struct ProductIdentity {
    /// Display name (`AppInfo::name`): "Vine Test" for the GUI, "Vine Test CLI" for the console front end, "Vine Mesh Studio" for meshstudio.
    String display_name;

    /// Product plugin domain id ("vntest", "meshstudio"); empty selects the shared plugin domain only.
    String product_id;

    /// One-line description shown by the about surfaces; empty leaves the description unset.
    String description;

    /// Application mark (Qt resource or file path) used for the window/taskbar icon, startup frame and about logo;
    /// empty leaves `AppInfo::logo` empty, and the framework's built-in mark applies at read time.
    String app_icon;

    /// Optional dark-theme variant of `app_icon` for the startup frame, about page and ribbon title mark; empty (or
    /// unreadable) falls back to `app_icon`.
    String app_icon_dark;
};

/**
 * @brief Builds the product manifest every front end shares.
 *
 * @details
 * - The shared facts live here once: the process name "Vine" (data directory, plugin registrations, user preference),
 *   the version the build system generated, the copyright, the licence, the project links and the credits.
 * - The standard about content comes from here too - the shell's logo and `buildFacts()` - so a front end that shows
 *   the about page does not repeat either. The caller appends product-specific rows or replaces the logo afterwards.
 *
 * @param identity What distinguishes this front end: display name, product id and description.
 * @return A configuration with the shared identity applied.
 */
appfw::AppConfig productConfig(const ProductIdentity& identity);

/**
 * @brief Returns the build facts every GUI front end shows in its about content.
 *
 * @details
 * - One list for every product: the Qt release this build runs, the compiler that built it and the build kind.
 * - A product appends its own rows (a commit id, a plugin count) to the returned list; it does not build a second one.
 *
 * @return "Qt", "Compiler" and "Build" rows in that order.
 */
std::vector<appfw::AppInfoRow> buildFacts();

/**
 * @brief Returns the build kind as the about surfaces and the crash identity report it.
 *
 * @return "Debug" or "Release", decided by NDEBUG.
 */
String buildKind();

/**
 * @brief Composes the one line naming the application and the build at the top of a crash report.
 *
 * @details
 * - Composed here, not in the crash module: an identity line is application knowledge, and the module stays
 *   product-agnostic (it knows nothing about Vine).
 *
 * @param info Application identity the host declared in its AppConfig.
 * @return "Vine Test CLI 1.0.0 (Debug)", or just the name when no version was declared.
 */
String crashIdentityLine(const appfw::AppInfo& info);

} // namespace vn::apps
