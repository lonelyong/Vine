#pragma once

#include "appfw_global.hpp"

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandDeclaration.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Metadata of one registered command used for listing.
 *
 * @details
 * - The type is the REGISTRATION snapshot, not the command instance: a listing, a completion popup and a document
 *   consumer read it without constructing the command, so its lifetime is the registration's.
 * - It lives beside the declaration vocabulary (`CommandDeclaration.hpp` / `CommandAvailability.hpp`), not in
 *   `CommandManager.hpp`: `Plugin::commandInfos()` and `PluginManager::commandInfosForPlugin()` answer with this value,
 *   and their consumers must not include the manager to name it (`G1`, `G2`).
 */
struct CommandInfo {
    /// Canonical command name.
    String name;

    /// Group the command belongs to (may be empty).
    String group;

    /// Short human-readable description (may be empty).
    String description;

    /// Aliases resolving to this command.
    std::vector<String> aliases;

    /// Name of the plugin that registered this command; empty for host commands.
    String owner;

    /// false while the user disabled the command: it stays registered and listed,
    /// but it cannot be executed until it is enabled again.
    bool enabled = true;

    /// Effective availability requirements cached at registration (flags merged): the listing and the item's
    /// enabled state read this instead of instantiating the command.
    CommandRequirements requirements;
    /// Declared parameter sets cached at registration (empty when the command declares none).
    ///
    /// The dispatcher reads this to validate an invocation, and listing/help/completion read it
    /// without instantiating the command; it is immutable for the process lifetime.
    std::vector<CommandParameterSet> parameter_sets;

    /// Declared results cached at registration (empty when the command declares none).
    ///
    /// The listing and the machine-readable result renderer name an output's kind from here; it is the
    /// declaration fact Command::outputs() states, with the same lifetime as the parameter sets.
    std::vector<CommandOutput> outputs;
};

VN_APPFW_NS_END
