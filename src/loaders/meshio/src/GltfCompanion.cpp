#include "GltfCompanion.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "UriCodec.hpp"

VN_MESHIO_NS_BEGIN

namespace detail
{

namespace
{

/**
 * @brief Names the temporary buffer path Assimp derives from the export path it is given.
 *
 * @details
 * - Assimp's glTF2 exporter builds its buffer id by dropping the text from the last `.gltf` onward and appends
 *   `.bin`; for a path with no `.gltf` suffix it appends `.bin` to the whole path. This mirrors the writer's rule
 *   for any export path, so the companion it emitted can be found and adopted.
 *
 * @param gltf_path Path passed to the glTF writer.
 * @return Path of the buffer file Assimp writes.
 */
std::filesystem::path assimpGltfBufferPath(const std::filesystem::path& gltf_path)
{
    std::u8string     name   = gltf_path.u8string();
    const std::size_t suffix = name.rfind(u8".gltf");
    if (suffix != std::u8string::npos) {
        name.resize(suffix);
    }
    name += u8".bin";
    return std::filesystem::path(name);
}

/**
 * @brief Names the buffer companion of a non-binary glTF file.
 *
 * @details
 * - The companion is the main file's full name plus `.data` (`model.gltf` + `model.gltf.data`), so the pair is
 *   unmistakable in a directory and the buffer is not mistaken for a standalone `.bin` artifact of another format.
 *
 * @param gltf_path Path of the `.gltf` JSON file.
 * @return Path of its binary buffer companion.
 */
std::filesystem::path gltfCompanionPath(const std::filesystem::path& gltf_path)
{
    std::u8string name = gltf_path.u8string();
    name += u8".data";
    return std::filesystem::path(name);
}

/**
 * @brief Returns the file name of @p path as UTF-8 bytes.
 *
 * @param path Path whose final component is read.
 * @return The file name text; empty when the path has no final component.
 */
std::string filenameUtf8(const std::filesystem::path& path)
{
    const std::u8string name = path.filename().u8string();
    return std::string(reinterpret_cast<const char*>(name.data()), name.size());
}

/**
 * @brief Encodes @p text as a JSON string literal, surrounding quotes included.
 *
 * @param text Raw UTF-8 text.
 * @return The escaped JSON string token.
 */
std::string jsonStringLiteral(std::string_view text)
{
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::string                         literal;
    literal.reserve(text.size() + 2u);
    literal.push_back('"');
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        switch (byte) {
        case '"': literal += "\\\""; break;
        case '\\': literal += "\\\\"; break;
        case '\b': literal += "\\b"; break;
        case '\f': literal += "\\f"; break;
        case '\n': literal += "\\n"; break;
        case '\r': literal += "\\r"; break;
        case '\t': literal += "\\t"; break;
        default:
            if (byte < 0x20u) {
                literal += "\\u00";
                literal.push_back(kHex[byte >> 4u]);
                literal.push_back(kHex[byte & 0x0Fu]);
            }
            else {
                literal.push_back(character);
            }
            break;
        }
    }
    literal.push_back('"');
    return literal;
}

/**
 * @brief Minimal positional scanner for the JSON document Assimp's glTF writer emits.
 *
 * @details
 * - It decodes no values: it only skips whitespace and string tokens (escapes included), so a member name is matched
 *   outside another string and an array's matching close can be found. That is enough to locate the buffer URI token
 *   without parsing the whole scene or depending on a JSON library this module does not link.
 */
class JsonText final {
  public:
    /**
     * @brief Binds the scanner to the JSON text it reads.
     *
     * @param text JSON text; borrowed and must outlive the scanner.
     */
    explicit JsonText(std::string_view text) noexcept
      : text_(text)
    {}

    /**
     * @brief Advances past JSON whitespace from @p position.
     *
     * @param position Position to start at.
     * @return The first position at or after @p position that is not JSON whitespace, or size().
     */
    std::size_t skipWhitespace(std::size_t position) const noexcept
    {
        while (position < text_.size()) {
            const char character = text_[position];
            if (character != ' ' && character != '\t' && character != '\n' && character != '\r') {
                break;
            }
            ++position;
        }
        return position;
    }

    /**
     * @brief Returns the position just past the JSON string token starting at @p position.
     *
     * @param position Position of the opening quote.
     * @return The position after the closing quote, or `npos` when the string is unterminated.
     */
    std::size_t skipString(std::size_t position) const noexcept
    {
        if (position >= text_.size() || text_[position] != '"') {
            return npos;
        }
        for (std::size_t i = position + 1u; i < text_.size(); ++i) {
            if (text_[i] == '\\') {
                ++i;
                if (i >= text_.size()) {
                    return npos;
                }
            }
            else if (text_[i] == '"') {
                return i + 1u;
            }
        }
        return npos;
    }

    /**
     * @brief Finds the value start of a top-level object member named @p key.
     *
     * @details
     * - Only a string token at the root object's depth followed by `:` is a member name, so a string value or a
     *   nested member spelled like @p key is not mistaken for it.
     *
     * @param key Unescaped member name to look for.
     * @return The value's first non-whitespace position, or `npos` when the member is absent.
     */
    std::size_t rootMemberValue(std::string_view key) const noexcept
    {
        std::size_t position = skipWhitespace(0u);
        if (position >= text_.size() || text_[position] != '{') {
            return npos;
        }
        ++position;
        std::size_t depth = 1u;
        while (position < text_.size()) {
            const char character = text_[position];
            if (character == '"') {
                const std::size_t end = skipString(position);
                if (end == npos) {
                    return npos;
                }
                if (depth == 1u && text_.substr(position + 1u, end - position - 2u) == key) {
                    const std::size_t colon = skipWhitespace(end);
                    if (colon < text_.size() && text_[colon] == ':') {
                        return skipWhitespace(colon + 1u);
                    }
                }
                position = end;
                continue;
            }
            if (character == '{' || character == '[') {
                ++depth;
            }
            else if (character == '}' || character == ']') {
                --depth;
            }
            ++position;
        }
        return npos;
    }

    /**
     * @brief Finds the value start of a member named @p key within [@p from, @p limit).
     *
     * @param from Position to start scanning at.
     * @param limit Exclusive end of the scanned range.
     * @param key  Unescaped member name to look for.
     * @return The value's first non-whitespace position, or `npos` when the member is absent.
     */
    std::size_t memberValue(std::size_t from, std::size_t limit, std::string_view key) const noexcept
    {
        std::size_t position = from;
        while (position < limit) {
            const std::size_t quote = text_.find('"', position);
            if (quote == npos || quote >= limit) {
                return npos;
            }
            const std::size_t end = skipString(quote);
            if (end == npos || end > limit) {
                return npos;
            }
            if (text_.substr(quote + 1u, end - quote - 2u) == key) {
                const std::size_t colon = skipWhitespace(end);
                if (colon < limit && text_[colon] == ':') {
                    return skipWhitespace(colon + 1u);
                }
            }
            position = end;
        }
        return npos;
    }

    /**
     * @brief Finds the closing bracket matching the JSON array opened at @p open_bracket.
     *
     * @param open_bracket Position of the opening `[`.
     * @return The position of the matching `]`, or `npos` when the array is unterminated.
     */
    std::size_t arrayEnd(std::size_t open_bracket) const noexcept
    {
        if (open_bracket >= text_.size() || text_[open_bracket] != '[') {
            return npos;
        }
        std::size_t depth = 0u;
        for (std::size_t position = open_bracket; position < text_.size();) {
            const char character = text_[position];
            if (character == '"') {
                position = skipString(position);
                if (position == npos) {
                    return npos;
                }
                continue;
            }
            if (character == '[' || character == '{') {
                ++depth;
            }
            else if (character == ']' || character == '}') {
                if (depth == 0u) {
                    return npos;
                }
                --depth;
                if (depth == 0u) {
                    return position;
                }
            }
            ++position;
        }
        return npos;
    }

    /// Not-found sentinel, the same value `std::string_view` uses.
    static constexpr std::size_t npos = std::string_view::npos;

  private:
    std::string_view text_; // The JSON text being scanned; borrowed.
};

/**
 * @brief Finds the quoted value token of the first `uri` member in the top-level `buffers` array.
 *
 * @param json JSON text to scan.
 * @return The token's [start, end) positions, or null when the writer layout has no such member.
 */
std::optional<std::pair<std::size_t, std::size_t>> findBufferUriToken(std::string_view json)
{
    const JsonText    scan(json);
    const std::size_t buffers_value = scan.rootMemberValue("buffers");
    if (buffers_value == JsonText::npos || buffers_value >= json.size() || json[buffers_value] != '[') {
        return std::nullopt;
    }
    const std::size_t buffers_end = scan.arrayEnd(buffers_value);
    if (buffers_end == JsonText::npos) {
        return std::nullopt;
    }
    const std::size_t uri_value = scan.memberValue(buffers_value, buffers_end, "uri");
    if (uri_value == JsonText::npos || uri_value >= buffers_end || json[uri_value] != '"') {
        return std::nullopt;
    }
    const std::size_t uri_end = scan.skipString(uri_value);
    if (uri_end == JsonText::npos || uri_end > buffers_end) {
        return std::nullopt;
    }
    return std::pair{ uri_value, uri_end };
}

/**
 * @brief Reads a whole file into memory.
 *
 * @param path File to read.
 * @return The file bytes, or null when the file cannot be opened or read to the end.
 */
std::optional<std::string> readWholeFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return std::nullopt;
    }
    return bytes;
}

/**
 * @brief Replaces a whole file's contents.
 *
 * @param path  File to write; truncated on open.
 * @param bytes Bytes to write.
 * @return true when every byte was written and the file closed cleanly.
 */
bool writeWholeFile(const std::filesystem::path& path, std::string_view bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return static_cast<bool>(out);
}

} // namespace

vn::io::IoError adoptGltfDataCompanion(const std::filesystem::path& gltf_path)
{
    const std::filesystem::path emitted_buffer = assimpGltfBufferPath(gltf_path);
    const std::filesystem::path data_companion = gltfCompanionPath(gltf_path);

    std::error_code ec;
    if (!std::filesystem::is_regular_file(emitted_buffer, ec) || ec) {
        return vn::io::IoError::IoFailure;
    }

    std::optional<std::string> json = readWholeFile(gltf_path);
    if (!json.has_value()) {
        return vn::io::IoError::IoFailure;
    }

    const std::optional<std::pair<std::size_t, std::size_t>> token = findBufferUriToken(*json);
    if (!token.has_value()) {
        return vn::io::IoError::IoFailure;
    }
    const std::string old_uri = jsonStringLiteral(filenameUtf8(emitted_buffer));
    if (std::string_view(*json).substr(token->first, token->second - token->first) != old_uri) {
        return vn::io::IoError::IoFailure;
    }
    const std::string new_uri =
      jsonStringLiteral(percentEncodeUriPath(filenameUtf8(data_companion)));
    json->replace(token->first, token->second - token->first, new_uri);

    std::filesystem::remove(data_companion, ec);
    ec.clear();
    std::filesystem::rename(emitted_buffer, data_companion, ec);
    if (ec) {
        return vn::io::IoError::IoFailure;
    }
    if (!writeWholeFile(gltf_path, *json)) {
        std::error_code restore_error;
        std::filesystem::rename(data_companion, emitted_buffer, restore_error);
        return vn::io::IoError::IoFailure;
    }
    return vn::io::IoError::Ok;
}

} // namespace detail

VN_MESHIO_NS_END
