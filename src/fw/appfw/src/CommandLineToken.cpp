#include "CommandLineToken.hpp"

VN_APPFW_NS_BEGIN

namespace detail
{

namespace
{

/**
 * @brief Whether a token has to be quoted to survive tokenizeCommandLine() unchanged.
 *
 * @details
 * - The predicate behind quotedToken(): an empty token, or one holding a separator or a quote, needs the quotes.
 * - File-local on purpose: no other reader asks this question, so the header names only the two shared facts
 *   (`G8`).
 *
 * @param token Token to test.
 * @return true for an empty token or one holding whitespace or a quote.
 */
bool tokenNeedsQuoting(const String& token) noexcept
{
    if (token.empty()) {
        return true;
    }
    for (std::size_t i = 0; i < token.size(); ++i) {
        const char8_t ch = token.data()[i];
        if (isTokenSeparator(ch) || ch == u8'"') {
            return true;
        }
    }
    return false;
}

} // namespace

bool isTokenSeparator(char8_t ch) noexcept
{
    return ch == u8' ' || ch == u8'\t' || ch == u8'\r' || ch == u8'\n';
}

String quotedToken(const String& token)
{
    if (!tokenNeedsQuoting(token)) {
        return token;
    }

    String out(u8"\"");
    std::size_t backslashes = 0;
    for (std::size_t i = 0; i < token.size(); ++i) {
        const char8_t ch = token.data()[i];
        if (ch == u8'\\') {
            ++backslashes;
            continue;
        }
        if (ch == u8'"') {
            out.append(backslashes * 2 + 1, u8'\\');
            out.push_back(u8'"');
            backslashes = 0;
            continue;
        }
        out.append(backslashes, u8'\\');
        backslashes = 0;
        out.push_back(ch);
    }
    // Backslashes directly before the closing quote would otherwise escape it.
    out.append(backslashes * 2, u8'\\');
    out.push_back(u8'"');
    return out;
}

} // namespace detail

VN_APPFW_NS_END
