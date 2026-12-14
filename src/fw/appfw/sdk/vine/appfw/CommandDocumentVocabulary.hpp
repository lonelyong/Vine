#pragma once

#include <cstdint>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/HostProfile.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

// The one place a word a COMMAND DOCUMENT carries is spelled: the result document (`exec --format json`) and the
// declaration listing (`list-commands --json`). A consumer that writes or reads either includes this header and copies
// no spelling; a front end renders nodes and columns and states no vocabulary of its own.
//
// A word here is a NAME: `<thing>Name` is the stable machine spelling a document compares, `<thing>Label`
// (ConfigStandard.hpp) is translated text a person reads, and `token` is reserved for a word of a command LINE
// (`CommandArguments::tokens()`, `CommandLineToken.hpp`) - a different fact, which must not borrow the same word.
//
// What is NOT here: a word only a front end's own document carries. A plugin's state, domain and scope are facts of
// the plugin model, so they are spelled on `PluginManager.hpp` beside their type; the plugin listing reuses those
// names and keeps no second copy.

/**
 * @brief The version the command documents state, so a consumer knows which vocabulary it is reading.
 *
 * @details
 * - Both command documents carry it: the declaration listing (`list-commands --json`) and a result
 *   (`exec --format json`). One number for the names a consumer may meet in either is the point - two documents that
 *   describe one vocabulary must not be versioned apart.
 * - A name is added, renamed or dropped only with a new number. The names are the contract; the prose that explains
 *   them is not.
 * - A front end's own documents (the plugin listing, the version line) are not command documents and carry their own
 *   shape.
 */
inline constexpr std::uint32_t kCommandDocumentSchema = 1;

/**
 * @brief Returns the name of a parameter kind: `string`, `integer`, `double`, `point3d`, `file`, `directory` or
 * `choice`.
 *
 * @details
 * - This is the DOCUMENT vocabulary, never UI text. `CommandGrammar.hpp` owns the words a prompt and a usage line
 *   show, and a document reads none of them, because a translated label is not a contract (`G4`).
 * - It is public because `ICommandOutputSerializer` is: a plugin that writes a document reads the same name instead of
 *   keeping its own copy of the spellings (`G1`). The Qt rendering of a VALUE stays private, because a value's
 *   accessors are public and its JSON shape is the host's business, while a name is not derivable at all.
 *
 * @param kind Kind to name.
 * @return The name; one lowercase word.
 */
VN_APPFW_API String commandParameterKindName(CommandParameterKind kind);

/**
 * @brief Returns the name of a command status: `success`, `failed`, `not_applicable`, `cancelled` or
 * `invalid_arguments`.
 *
 * @details
 * - The status is the result's machine outcome, so its name is what a script branches on; the human sentence beside
 *   it is the command's `message`, which is translated and therefore never parsed.
 *
 * @param status Status to name.
 * @return The name; one lowercase word.
 */
VN_APPFW_API String commandStatusName(CommandStatus status);

/**
 * @brief Returns the name of a declared output shape's outer node.
 *
 * @details
 * - A leaf answers its own kind's name, so a scalar output's document did not change when shapes arrived; a record and
 *   a list answer their own words and keep their fields or element beside the name.
 *
 * @param shape Shape whose outer node is named.
 * @return The name; one lowercase word.
 */
VN_APPFW_API String commandShapeKindName(const CommandShape& shape);

/**
 * @brief Returns the name of an availability refusal, or the empty string for `None`.
 *
 * @details
 * - It is the `availability.reason` field of the declaration listing. `None` is "available", which the `available`
 *   field already says, so there is no refusal to name and the answer is empty rather than a word a consumer would
 *   have to learn to ignore.
 * - A listing reports the DECLARED answers; `NotApplicable` (the command's own refuse) and `Unavailable` (it could not
 *   be asked) are the two a run can still produce, and they are named here too, so a consumer reads one vocabulary
 *   whatever produced the answer.
 *
 * @param reason Reason to name.
 * @return The name; one lowercase, hyphenated word, or empty for `None`.
 */
VN_APPFW_API String commandAvailabilityReasonName(CommandAvailabilityReason reason);

/**
 * @brief Returns the names of a command row's execution flags.
 *
 * @details
 * - It is the `flags` field of the declaration listing and the `flags:` line of its text table: the EXECUTION
 *   characteristics - `undoable`, `exclusive`, `long-running`.
 * - A target requirement is not repeated here: `CommandRequirements` states `needs_document` / `needs_view` once for
 *   the same row, and the manager merges the legacy `CommandFlags::NeedsDocument` / `NeedsView` into it
 *   (`Command::effectiveRequirements()`), so spelling `needs-document` again would answer one question twice.
 *
 * @param flags Mask to name.
 * @return The names, in the enum's order; empty for `None`.
 */
VN_APPFW_API std::vector<String> commandFlagNames(CommandFlags flags);

/**
 * @brief Returns the name of a host kind: `unspecified`, `desktop`, `console`, `server` or `test`.
 *
 * @details
 * - It is the `host.kind` field both command documents carry, so it belongs to the document vocabulary even though
 *   `HostKind` is declared in `HostProfile.hpp`: a document writer includes one header and reads every word of the
 *   document.
 *
 * @param kind Kind to name.
 * @return The name; one lowercase word.
 */
VN_APPFW_API String hostKindName(HostKind kind);

/**
 * @brief Returns the names a capability mask holds: `widgets`, `render`.
 *
 * @details
 * - It is the `host.capabilities` array of both command documents: a mask is spelled as the list of the bits it sets,
 *   in the enum's order, and `None` is the empty list - a document consumer counts the entries, so a word meaning
 *   "nothing" would be one more case to handle.
 *
 * @param capabilities Mask to name.
 * @return The names; empty for `None`.
 */
VN_APPFW_API std::vector<String> hostCapabilityNames(HostCapability capabilities);

VN_APPFW_NS_END
