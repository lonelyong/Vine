#include "TokenText.hpp"

VN_APPFW_NS_BEGIN

namespace detail
{

bool isTokenSeparator(char8_t ch) noexcept
{
    return ch == u8' ' || ch == u8'\t' || ch == u8'\r' || ch == u8'\n';
}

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
