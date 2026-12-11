#pragma once

#include <cstdint>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The version the command documents state, so a consumer knows which vocabulary it is reading.
 *
 * @details
 * - Both command documents carry it: the declaration listing (`list-commands --json`) and a result
 *   (`exec --format json`). One number for the tokens a consumer may meet in either is the point - two documents that
 *   describe one vocabulary must not be versioned apart.
 * - A token is added, renamed or dropped only with a new number. The tokens are the contract; the prose that explains
 *   them is not.
 * - A front end's own documents (the plugin listing, the version line) are not command documents and carry their own
 *   shape.
 */
inline constexpr std::uint32_t kCommandDocumentSchema = 1;

/**
 * @brief Returns the document token of a parameter kind: `string`, `integer`, `double`, `point3d`, `file`,
 * `directory` or `choice`.
 *
 * @details
 * - This is the DOCUMENT vocabulary, never UI text. `CommandGrammar.hpp` owns the words a prompt and a usage line
 *   show, and a document reads none of them, because a translated label is not a contract (`G4`).
 * - It is public because `ICommandOutputFormatter` is: a plugin that writes a document reads the same token instead of
 *   keeping its own copy of the spellings (`G1`). The Qt rendering of a VALUE stays private, because a value's
 *   accessors are public and its JSON shape is the host's business, while a token is not derivable at all.
 *
 * @param kind Kind to spell.
 * @return The token; one lowercase word.
 */
VN_APPFW_API String commandParameterKindToken(CommandParameterKind kind);

/**
 * @brief Returns the document token of a command status: `success`, `failed`, `not_applicable`, `cancelled` or
 * `invalid_arguments`.
 *
 * @details
 * - The status is the result's machine outcome, so its token is what a script branches on; the human sentence beside
 *   it is the command's `message`, which is translated and therefore never parsed.
 *
 * @param status Status to spell.
 * @return The token; one lowercase word.
 */
VN_APPFW_API String commandStatusToken(CommandStatus status);

/**
 * @brief Returns the document token of a declared output shape's outer node.
 *
 * @details
 * - A leaf answers its own kind's token, so a scalar output's document did not change when shapes arrived; a record
 *   and a list answer their own words and keep their fields or element beside the token.
 *
 * @param shape Shape whose outer node is spelled.
 * @return The token; one lowercase word.
 */
VN_APPFW_API String commandShapeKindToken(const CommandShape& shape);

VN_APPFW_NS_END
