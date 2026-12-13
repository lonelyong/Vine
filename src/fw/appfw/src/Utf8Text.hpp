#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <filesystem>
#include <string>
#include <string_view>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

// The module's one conversion from a String (or a path) to the text a log line carries.
//
// Two spellings, because the callers differ: a VIEW is for the calls that sit inside catch blocks and detached
// coroutines, where an allocation or a logger failure would turn a handled error into a std::terminate(), while an
// owned std::string is for fmt-based logging that needs a stable object. vn::String is UTF-8-backed, so both spellings
// are a reinterpret of the same bytes - no conversion, no loss.
//
// One home for all of them: the same two lines had been copied into five translation units, which is how one copy
// could have started measuring a text differently without anyone noticing (`G1`, `G5`).
namespace detail
{

/**
 * @brief Views a String's UTF-8 bytes without allocating.
 *
 * @details
 * - For logging inside catch blocks and detached coroutines: an allocation or a logger failure there would turn a
 *   handled error into a std::terminate(). Logging guarantees it never throws; passing a view keeps this side
 *   allocation-free as well.
 *
 * @param text Text to view.
 * @return The same bytes as a view; valid while @p text lives.
 */
inline std::string_view toUtf8View(const String& text) noexcept
{
    return { reinterpret_cast<const char*>(text.data()), text.size() };
}

/**
 * @brief Copies a String's UTF-8 bytes into a std::string, for fmt-based logging.
 *
 * @param text Text to copy.
 * @return The same bytes, owned.
 */
inline std::string toUtf8(const String& text)
{
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/**
 * @brief Converts a filesystem path to UTF-8 text, for logging.
 *
 * @details
 * - path::string() uses the native narrow encoding, which throws for characters the ANSI code page cannot represent;
 *   the project is UTF-8 throughout, so paths are converted through u8string().
 *
 * @param path Path to convert.
 * @return The path as UTF-8 text.
 */
inline std::string toUtf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

} // namespace detail

VN_APPFW_NS_END
