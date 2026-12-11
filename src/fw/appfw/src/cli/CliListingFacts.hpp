#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <filesystem>
#include <string>
#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/HostProfile.hpp>
#include <vine/appfw/PluginManager.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

// The stable spelling of each fact a listing prints, in ONE place: the text table and the document print the same
// vocabulary, so `shared` or `missing-host-capability` cannot read two ways depending on which medium asked.
//
// These are the front end's own words, not the command documents' vocabulary (`CommandDocumentVocabulary.hpp` spells
// what a command DECLARES and ANSWERS). Qt stays out of this header on purpose: a spelling is a string, and only the
// document renderer turns it into a JSON node.

/**
 * @brief Returns a path as text, so a listing prints one path the same way in both media.
 *
 * @param path Path to name.
 * @return The UTF-8 text of the path.
 */
std::string pathText(const std::filesystem::path& path);

/**
 * @brief Returns the stable spelling of a host kind (`console`, `desktop`, ...).
 *
 * @param kind Kind to spell.
 * @return The spelling; one lowercase word.
 */
std::string hostKindName(HostKind kind);

/**
 * @brief Returns the stable spellings a capability bitmask holds.
 *
 * @param capabilities Mask to spell.
 * @return The spellings, in the enum's order; empty for `None`.
 */
std::vector<std::string> capabilityNames(HostCapability capabilities);

/**
 * @brief Returns the stable spelling of a plugin domain (`shared`, `product`).
 *
 * @param domain Domain to spell.
 * @return The spelling; one lowercase word.
 */
std::string pluginDomainName(PluginDomain domain);

/**
 * @brief Returns the stable spelling of a plugin scope (`builtin`, `user`, `all-users`).
 *
 * @param scope Scope to spell.
 * @return The spelling; one lowercase word. `builtin` is a released token: it is spelled as shipped, not re-hyphenated.
 */
std::string pluginScopeName(PluginScope scope);

/**
 * @brief Returns the stable spelling of an availability refusal; empty for "available".
 *
 * @param reason Reason to spell.
 * @return The spelling, or the empty string when there is no refusal to name.
 */
std::string availabilityReasonName(CommandAvailabilityReason reason);

/**
 * @brief Returns the EXECUTION flags a command carries.
 *
 * @details
 * - Only the characteristics that describe how a run behaves; a target requirement (`NeedsDocument` / `NeedsView`) is
 *   not repeated here, because `CommandRequirements` states it once for the same row (`Command::effectiveRequirements()`
 *   merges the legacy spelling) and a second answer could disagree with the first.
 *
 * @param flags Mask to spell.
 * @return The spellings, in the enum's order; empty for `None`.
 */
std::vector<std::string> commandFlagNames(CommandFlags flags);

} // namespace detail

VN_APPFW_NS_END
