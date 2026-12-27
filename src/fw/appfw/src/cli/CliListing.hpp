#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstddef>
#include <filesystem>
#include <span>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/HostProfile.hpp>
#include <vine/appfw/PluginManager.hpp>

VN_APPFW_NS_BEGIN

// What a console ACTION answers about the process: the plugin listing and the command listing, each as a text table
// (`--json` off) or as one document (`--json`).
//
// The words are SDK names, not front-end ones: a command document's fields are named by CommandDocumentVocabulary.hpp,
// a plugin's state/domain/scope by PluginManager.hpp, so a second host reads the same vocabulary. This file and its two
// renderers own their MEDIUM only - CliListingText.cpp lays rows and columns out, CliListingJson.cpp assembles nodes -
// and the rendering of one command RESULT is a different subject, in CliResult.hpp.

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
 * - The row exists because the registry answers its two halves separately: `CommandInfo` is the metadata a listing
 *   walks, while the flags and the declared availability are resolved per row by the caller. A plugin row needs no
 *   such wrapper, because `PluginEntry` already carries every fact its row prints.
 * - The flags come from the registry cache (`CommandManager::commandFlags()`) and are the EXECUTION characteristics
 *   only; a target requirement is stated once, by `info.requirements`, which the manager built by merging the legacy
 *   target flags. Repeating `needs-document` in both would be one fact answered twice in one row.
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
 * @param columns Display columns the terminal offers (the table stacks what does not fit).
 * @return The text, ending with a newline.
 */
VN_APPFW_API String cliPluginListText(const CliListingContext& context, std::span<const PluginEntry> entries,
                                      std::size_t columns);

/**
 * @brief Formats the plugin listing as one JSON document.
 *
 * @details
 * - The schema is stable and carries its own number (`schema`, `1`): the plugin listing is a front end's answer, not a
 *   command document, so this number versions THIS shape alone and moves independently of `kCommandDocumentSchema`.
 * - Keys: `product`, `product_id`, `host { kind, capabilities }`, `plugin_directory`,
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
 * - The schema is stable and versioned by the command vocabulary number (`schema`, `kCommandDocumentSchema`): `product`, `product_id`, `host { kind, capabilities }`,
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

VN_APPFW_NS_END
