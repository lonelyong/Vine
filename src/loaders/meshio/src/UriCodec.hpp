#pragma once

#include <vine/meshio/meshio_global.hpp>

#include <cstddef>
#include <string>
#include <string_view>

VN_MESHIO_NS_BEGIN

namespace detail
{

/**
 * @brief Percent-encodes a UTF-8 path as an RFC 3986 relative URI path reference.
 *
 * @details
 * - Only unreserved ASCII (`A-Z`, `a-z`, `0-9`, `-`, `.`, `_`, `~`) is emitted as itself; every other UTF-8 byte
 *   becomes a `%XX` escape. A glTF `buffers[].uri` is a URI reference, so spaces and non-ASCII companion names must be
 *   encoded rather than written as raw bytes.
 *
 * @param text UTF-8 path text; borrowed.
 * @return The percent-encoded path.
 */
inline std::string percentEncodeUriPath(std::string_view text)
{
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string                         encoded;
    encoded.reserve(text.size());
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        const bool unreserved =
          (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
          byte == '-' || byte == '.' || byte == '_' || byte == '~';
        if (unreserved) {
            encoded.push_back(character);
        }
        else {
            encoded.push_back('%');
            encoded.push_back(kHex[byte >> 4u]);
            encoded.push_back(kHex[byte & 0x0Fu]);
        }
    }
    return encoded;
}

/**
 * @brief Decodes valid `%XX` escapes from a URI path so an encoded sibling file name opens.
 *
 * @details
 * - Malformed escapes and `%00` stay literal; only a well-formed two-hex-digit escape becomes its byte. The result
 *   is the raw UTF-8 path Assimp's default IOSystem expects.
 *
 * @param text URI path text; borrowed.
 * @return The decoded path.
 */
inline std::string percentDecodeUriPath(std::string_view text)
{
    if (text.find('%') == std::string_view::npos) {
        return std::string(text);
    }
    const auto hexValue = [](char character) -> int {
        if (character >= '0' && character <= '9') {
            return character - '0';
        }
        if (character >= 'a' && character <= 'f') {
            return 10 + character - 'a';
        }
        if (character >= 'A' && character <= 'F') {
            return 10 + character - 'A';
        }
        return -1;
    };

    std::string decoded;
    decoded.reserve(text.size());
    for (std::size_t index = 0u; index < text.size();) {
        if (text[index] == '%' && index + 2u < text.size()) {
            const int high = hexValue(text[index + 1u]);
            const int low  = hexValue(text[index + 2u]);
            if (high >= 0 && low >= 0) {
                const auto byte = static_cast<unsigned char>((high << 4) | low);
                if (byte != 0u) {
                    decoded.push_back(static_cast<char>(byte));
                    index += 3u;
                    continue;
                }
            }
        }
        decoded.push_back(text[index]);
        ++index;
    }
    return decoded;
}

} // namespace detail

VN_MESHIO_NS_END
