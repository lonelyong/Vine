#pragma once

#include <string_view>

#if !defined(VN_PRODUCT_ID)
#error "VN_PRODUCT_ID is not defined for this target: call vn_add_product(<target> GUI|CONSOLE [ID <id>]) in its CMakeLists - the build is the one statement of a product's id (appfw-app-hosts.md 2.10)"
#endif

namespace vn::apps {

/**
 * @brief The product id this executable's build declared, as UTF-8.
 *
 * @details
 * - A product's id has three uses: the executable name, the product plugin root `plugins/vine/products/<id>` and
 *   `AppConfig::product_id`, which decides whether that root is scanned. `vn_add_product(<target> GUI|CONSOLE
 *   [ID <id>])` states it once - it writes the name, the root and this definition - and the app reads it here
 *   (G1: one fact, one owner; the id selects a directory the build creates, so the build owns it).
 * - Empty when the product declared no id: such a product shares the plugin domain with every other product and
 *   scans the shared root only.
 *
 * @note
 * - A macro rather than a generated header on purpose: `vn_add_product()` already sets the target's properties, and
 *   the definition sits beside them in `cmake/VineProductHelper.cmake`.
 * - The `#error` above turns "the app forgot the helper" into a build failure instead of an empty product domain
 *   nobody notices.
 *
 * @warning
 * - Pass this value on; never copy the id into the source as a literal. `scripts/check_product_ids.py` refuses a
 *   literal that repeats what the build already declared, and it catches exactly the mismatch that is otherwise
 *   silent: no product root scanned, the product's own plugins simply absent (appfw-app-hosts.md N12).
 */
inline constexpr std::string_view kProductId{ VN_PRODUCT_ID };

} // namespace vn::apps
