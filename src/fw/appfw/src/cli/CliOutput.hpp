#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <filesystem>
#include <span>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/HostProfile.hpp>
#include <vine/appfw/PluginManager.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Facts a CLI listing prints beside the rows.
 *
 * @details
 * - The product identity and the two plugin roots make "why is this plugin absent" answerable from the output alone:
 *   a plugin that is not listed can be missing because the policy excluded it, because the root is not what the
 *   operator expected, or because the product has no product id.
 */
struct CliListingContext
{
    /// Product display name ("Vine Test CLI").
    String product;

    /// Product plugin id ("vntest"); empty when the process uses the shared domain only.
    String product_id;

    /// Host kind this process resolved.
    HostKind host_kind = HostKind::Console;

    /// Host capabilities this process resolved.
    HostCapability capabilities = HostCapability::None;

    /// Shared built-in plugin root that was scanned.
    std::filesystem::path plugin_directory;

    /// Product plugin root that was scanned; empty when no product id is set.
    std::filesystem::path product_plugin_directory;
};

/**
 * @brief One command row: metadata, execution characteristics and the declared answer.
 *
 * @details
 * - The flags come from the registry cache (`CommandManager::commandFlags()`); the requirements are the effective ones
 *   cached at registration (legacy target flags already merged). Both are snapshots, because the manager resolves the
 *   state once and the listing only renders it.
 */
struct CliCommandRow
{
    /// Name, group, description, aliases, owner and effective requirements.
    CommandInfo info;

    /// Execution characteristics (Undoable / Exclusive / LongRunning).
    CommandFlags flags = CommandFlags::None;

    /// Declared availability for the context the listing was built with.
    CommandAvailability availability;
};

/**
 * @brief Formats the plugin listing as a human-readable table.
 *
 * @param context Facts printed in the header.
 * @param entries Plugins to list, in the manager's order.
 * @return The text, ending with a newline.
 */
VN_APPFW_API String cliPluginListText(const CliListingContext& context, std::span<const PluginEntry> entries);

/**
 * @brief Formats the plugin listing as one JSON document.
 *
 * @details
 * - The schema is stable: `product`, `product_id`, `host { kind, capabilities }`, `plugin_directory`,
 *   `product_plugin_directory` (present when set) and `plugins []`. Every plugin row carries name, display name,
 *   version, description, vendor, domain, product id, scope, state, blocked_by, shadowed_by, detail, framework version,
 *   dependencies and path.
 *
 * @param context Facts printed in the header.
 * @param entries Plugins to list.
 * @return One compact JSON document.
 */
VN_APPFW_API String cliPluginListJson(const CliListingContext& context, std::span<const PluginEntry> entries);

/**
 * @brief Formats the command listing as human-readable blocks.
 *
 * @param context Facts printed in the header.
 * @param rows Commands to list, in the manager's order.
 * @return The text, ending with a newline.
 */
VN_APPFW_API String cliCommandListText(const CliListingContext& context, std::span<const CliCommandRow> rows);

/**
 * @brief Formats the command listing as one JSON document.
 *
 * @details
 * - The schema is stable and versioned (`schema`): `product`, `product_id`, `host { kind, capabilities }`,
 *   `commands []`. Each command carries name, group, description, owner, aliases, enabled, the generated `usage`
 *   text, flags, the DECLARATION (`parameter_sets` and `outputs`) and requirements (`needs_document`, `needs_view`,
 *   `document_types`, `host_capabilities`, `interactive`) and availability (`available`, `reason`, `detail`).
 * - `parameter_sets` is the machine schema of the grammar: each set names its parameters with kind, position,
 *   required, typed default, choices, description, label, file policy and constraint. A consumer reads it instead
 *   of parsing the human `usage` line.
 *
 * @param context Facts printed in the header.
 * @param rows Commands to list.
 * @return One compact JSON document.
 */
VN_APPFW_API String cliCommandListJson(const CliListingContext& context, std::span<const CliCommandRow> rows);

/**
 * @brief Formats a command result as the CLI's human-readable text block.
 *
 * @details
 * - The ANSWER is commandResultText() - the renderer the GUI console panel calls too, so a declared answer cannot
 *   read two ways in the two hosts. This function adds the CLI's own chrome: when the result says nothing (its
 *   message is empty) and did not succeed, one status line, so a failure that explains itself in no words still
 *   reads as a failure in a script's log. The panel supplies its own translated sentence there instead, which is
 *   why that sentence is not part of the shared renderer.
 * - This is the HUMAN rendering; cliResultJson() is the machine one. `CommandResult::data()` is never part of
 *   either channel.
 *
 * @param result   Result to render.
 * @param declared Outputs the command declares; empty when it declares none.
 * @return The text block, ending with a newline; empty when there is nothing to say.
 */
VN_APPFW_API String cliResultText(const CommandResult& result, std::span<const CommandOutput> declared);

/**
 * @brief Formats a command result as one JSON document.
 *
 * @details
 * - The shape is stable and versioned (`schema`): `status`, `message` and `outputs []`, where an output is
 *   `{name, kind, value}`. `kind` is the leaf kind for a scalar output (`integer`, `text`, ...) and `record` or
 *   `list` for a shaped one; a record's `value` is an object keyed by its declared field names, a list's is an array.
 * - The DECLARATION is the contract: outputs are rendered in declaration order, and each value's kind is the
 *   declared kind, never inferred from the value. A result is validated against its declaration before it reaches
 *   the caller, so a produced value the declaration does not name cannot appear here.
 * - `CommandResult::data()` is never serialised: it is an opaque host payload with no contract.
 *
 * @param result   Result to render.
 * @param declared Outputs the command declares; empty when it declares none.
 * @return One compact JSON document.
 */
VN_APPFW_API String cliResultJson(const CommandResult& result, std::span<const CommandOutput> declared);

/**
 * @brief Writes cliResultJson() to stdout as the process's only document.
 *
 * @details
 * - Unlike cliPrintResult(), the document goes to stdout for EVERY status: under a format flag the answer is the
 *   document and the exit code carries success or failure. The human result channel is off in such a run
 *   (ConsoleUserIO::setResultEnabled()), so the document is the only answer printed.
 *
 * @param result   Result to write.
 * @param declared Outputs the command declares.
 */
VN_APPFW_API void cliPrintResultJson(const CommandResult& result, std::span<const CommandOutput> declared);

/**
 * @brief Writes cliResultText() to stdout on success and to stderr otherwise.
 *
 * @details
 * - One writer for both the one-shot entry and the REPL, so the two modes cannot disagree about which stream a result
 *   belongs on or about how its declared outputs are shown.
 *
 * @param result   Result to write.
 * @param declared Outputs the command declares; empty when it declares none.
 */
VN_APPFW_API void cliPrintResult(const CommandResult& result, std::span<const CommandOutput> declared);

VN_APPFW_NS_END
