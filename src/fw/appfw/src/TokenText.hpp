#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstddef>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

// The token vocabulary - what separates a line into tokens and how one token is spelled inside it. Like
// CommandGrammar.hpp this is MECHANISM, not SDK surface, and it lives in src/ for that reason.
//
// The declarations carry VN_APPFW_API because the module's own tests include this header and link the shared library:
// on Windows an unannotated declaration is an unresolved external at the test's link, while on Linux the macro is empty
// and every symbol is visible, so an omission would not show there (`scripts/check_export_annotations.py`).
namespace detail
{

/**
 * @brief Whether a character separates tokens.
 *
 * @details
 * - Only ASCII whitespace separates: the line comes from a console or a process command line, so a comma or a semicolon
 *   is part of the value and never needs quoting.
 *
 * @param ch Character to test.
 * @return true when ch separates tokens outside quotes.
 */
VN_APPFW_API bool isTokenSeparator(char8_t ch) noexcept;

/**
 * @brief Whether a token has to be quoted to survive tokenizeCommandLine() unchanged.
 *
 * @param token Token to test.
 * @return true for an empty token or one holding whitespace or a quote.
 */
VN_APPFW_API bool tokenNeedsQuoting(const String& token) noexcept;

/**
 * @brief The token's spelling inside a command line: itself, or quoted and escaped when it has to be.
 *
 * @details
 * - ONE spelling with two readers: the canonical record (`CommandArguments::toString()`) and a generated usage line's
 *   default (`--label <text>="a box"`). The line a user copies back has to be the line the tokenizer reads back as the
 *   same tokens, or the usage would describe a call it cannot express (`G1`, `G6`).
 * - The escaping inverts the tokenizer's: a run of n backslashes before a quote becomes 2n+1 backslashes plus the
 *   quote, and backslashes directly before the closing quote are doubled, so the C runtime rules recover the original
 *   token.
 *
 * @param token Token to spell.
 * @return The token, quoted only when it has to be.
 */
VN_APPFW_API String quotedToken(const String& token);

} // namespace detail

VN_APPFW_NS_END
