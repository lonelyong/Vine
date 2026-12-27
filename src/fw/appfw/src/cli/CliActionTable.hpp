#pragma once

#include <cstdint>
#include <span>

#include <vine/appfw/appfw_global.hpp>

#include <vine/String.hpp>

#include <vine/appfw/cli/CliAction.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

/// How an action reads the tokens that follow its options.
enum class ActionArguments : std::uint8_t
{
    Command,    ///< One command name, then every token verbatim.
    None,       ///< No positional token.
    ActionName, ///< Zero or one action name.
};

/**
 * @brief One row of the built-in action vocabulary: everything the parser, `help` and the refusals read.
 *
 * @details
 * - The table is indexed by `CliAction` (checked at compile time), so the row of an action is an index rather than a
 *   search and a forgotten row cannot compile.
 * - `preboot` marks the actions answered before an `Application` exists: they take no PROCESS option, because an
 *   option describes the run that this answer arrives before. `--json`, which chooses which of the action's own
 *   documents to print, is not one of those and stays legal.
 */
struct BuiltinActionSpec
{
    CliAction       action;
    const char*     name;    ///< The word that selects it.
    const char*     usage;   ///< The line `help` prints for it, after the program name.
    const char*     summary; ///< One sentence for the action table.
    bool            takes_json;
    bool            takes_format;
    bool            preboot;
    ActionArguments arguments;
};

/**
 * @brief Returns the built-in action table, in `CliAction` enumerator order.
 *
 * @return The table; its size is the number of built-in actions (the product-action slot is not a row).
 */
VN_APPFW_API std::span<const BuiltinActionSpec> builtinActions() noexcept;

/**
 * @brief Returns the built-in action whose name is exactly `name`, or nullptr.
 *
 * @param name Action token to resolve.
 * @return The table row, or nullptr when the token names no built-in action.
 */
VN_APPFW_API const BuiltinActionSpec* findBuiltinAction(const String& name);

/**
 * @brief Returns the product action whose name is exactly `name`, or nullptr.
 *
 * @param name    Action token to resolve.
 * @param actions Validated product action table supplied by the front end.
 * @return The matching declaration, or nullptr.
 */
VN_APPFW_API const CliProductAction* findProductAction(const String& name, std::span<const CliProductAction> actions);

/**
 * @brief Returns the canonical name of a built-in action.
 *
 * @param action Action enumerator; must be a built-in action, not `CliAction::ProductAction`.
 * @return The action's spelling.
 */
VN_APPFW_API String actionName(CliAction action);

} // namespace detail

VN_APPFW_NS_END
