#pragma once

#include "core_global.hpp"

#include <cstddef>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include <vine/String.hpp>

/**
 * @brief `vn::String` is written as its UTF-8 bytes, so a format string can address it like any other text.
 */
template <>
struct std::formatter<vn::String> : std::formatter<std::string_view> {
    /**
     * @brief Writes @p value into the formatting context.
     *
     * @param value   Text to write.
     * @param context Formatting context provided by std::format.
     * @return The output iterator the standard formatter returns.
     */
    auto format(const vn::String& value, std::format_context& context) const
    {
        return std::formatter<std::string_view>::format(value.std_str_view(), context);
    }
};

VN_CORE_NS_BEGIN

namespace detail
{

/**
 * @brief Views the text a format template is written in as the bytes `std::format` works on.
 *
 * @details
 * - Every template in this tree is UTF-8: a `u8"..."` literal is an array of UTF-8 code units and a view is a
 *   span of them. `std::format` addresses its template as `std::string_view`, so the conversion is a view over
 *   the same bytes, never a copy.
 * - A literal's length is its array's, so a literal template is viewed without scanning for its terminator.
 *
 * @param text Text to view.
 * @return A view over the same bytes.
 */
inline std::string_view asFormatView(std::string_view text) noexcept
{
    return text;
}

/**
 * @brief Views UTF-8 code units as the bytes `std::format` works on.
 *
 * @param text View to convert.
 * @return A view over the same bytes.
 */
inline std::string_view asFormatView(std::u8string_view text) noexcept
{
    return { reinterpret_cast<const char*>(text.data()), text.size() };
}

/**
 * @brief Views a UTF-8 string literal without its terminator.
 *
 * @param text Literal to view.
 * @return A view over the literal's code units.
 */
template <std::size_t N>
std::string_view asFormatView(const char8_t (&text)[N]) noexcept
{
    return { reinterpret_cast<const char*>(text), N - 1 };
}

/**
 * @brief Formats @p text with the @p values and returns the UTF-8 result.
 *
 * @param text   Format string.
 * @param values Values for the template, in the order its placeholders name them.
 * @return The formatted text.
 */
template <typename... Values>
String formatText(std::string_view text, const Values&... values)
{
    return String::fromUtf8(std::vformat(text, std::make_format_args(values...)));
}

/**
 * @brief Formats @p text with exactly @p Index-count values taken from @p values.
 *
 * @param text   Format string.
 * @param values Values to format; at least as many as the index sequence names.
 * @param indexes Index sequence selecting the values.
 * @return The formatted text.
 */
template <std::size_t... Index>
String formatWith(std::string_view text, const std::string_view* values, std::index_sequence<Index...>)
{
    return String::fromUtf8(std::vformat(text, std::make_format_args(values[Index]...)));
}

/**
 * @brief Dispatches a run-time value count to the compile-time argument pack std::format needs.
 *
 * @details
 * - The caller guarantees @p count is at most the starting template argument, so the recursion always meets it; the
 *   `Count == 0` arm is the empty list, not a failure.
 *
 * @param text   Format string.
 * @param values Values, in placeholder order.
 * @param count  Number of values to use.
 * @return The formatted text.
 */
template <std::size_t Count>
String formatDispatch(std::string_view text, const std::string_view* values, std::size_t count)
{
    if (count == Count) {
        return formatWith(text, values, std::make_index_sequence<Count>{});
    }
    if constexpr (Count > 0) {
        return formatDispatch<Count - 1>(text, values, count);
    }
    return formatWith(text, values, std::make_index_sequence<0>{});
}

/**
 * @brief Formats @p text with a run-time list of string values.
 *
 * @details
 * - `std::format` needs the argument count at compile time, so the list is dispatched over a fixed range instead
 *   of being parsed here; a list longer than kMaxValues is an error rather than a silent truncation.
 *
 * @param text   Format string.
 * @param values Values in placeholder order.
 * @return The formatted text.
 * @throws std::format_error The list is longer than kMaxValues.
 */
inline String formatList(std::string_view text, std::initializer_list<String> values)
{
    static constexpr std::size_t kMaxValues = 16;

    if (values.size() > kMaxValues) {
        throw std::format_error("vn::format: the value list is longer than kMaxValues");
    }

    std::string_view views[kMaxValues] = {};
    std::size_t      count             = 0;
    for (const String& value : values) {
        views[count++] = value.std_str_view();
    }

    return formatDispatch<kMaxValues>(text, views, count);
}

} // namespace detail

/**
 * @brief Text `vn::format()` takes as its template: a `u8"..."` literal, or a UTF-8 / ASCII view.
 *
 * @details
 * - The template is only viewed (see detail::asFormatView), so a literal costs no `String` allocation.
 * - A `vn::String` template is taken by `vn::format()`'s own `String` overloads, not through this concept.
 *
 * @tparam Pattern Text type of the template.
 */
template <typename Pattern>
concept FormatPattern = requires(const Pattern& pattern) { detail::asFormatView(pattern); };

/**
 * @brief Formats text with `std::format`'s syntax and returns a UTF-8 `String`.
 *
 * @details
 * - The template is a run-time string, so the argument list cannot be checked at compile time; a malformed template or a
 *   missing argument throws `std::format_error`, exactly like `std::vformat`.
 * - `vn::String` is formattable as its UTF-8 bytes, so widths and alignment count code units, not characters. Do not use
 *   those features on CJK text.
 * - UI text that goes into a translation catalog uses `appfw::formatQt()` instead: catalogs and Qt widgets speak `%1`.
 *
 * @tparam Pattern Type of the template (see FormatPattern).
 * @tparam Values  Types the placeholders read.
 * @param pattern Template written in `std::format` syntax.
 * @param values  Values for the template, in the order its placeholders name them.
 * @return The formatted text.
 * @throws std::format_error The template is malformed, or it names more arguments than @p values provides.
 */
template <FormatPattern Pattern, typename... Values>
String format(const Pattern& pattern, const Values&... values)
{
    return detail::formatText(detail::asFormatView(pattern), values...);
}

/**
 * @brief Formats text with `std::format`'s syntax, taking the template as a `vn::String`.
 *
 * @details
 * - For a template that already lives in a `String` (a stored or built template); a literal or a view uses the
 *   `FormatPattern` overload, which copies nothing.
 * - The same failure semantics as the `FormatPattern` overload: a malformed template or a missing argument throws
 *   `std::format_error`.
 *
 * @tparam Values Types the placeholders read.
 * @param pattern Template written in `std::format` syntax.
 * @param values  Values for the template, in the order its placeholders name them.
 * @return The formatted text.
 * @throws std::format_error The template is malformed, or it names more arguments than @p values provides.
 */
template <typename... Values>
String format(const String& pattern, const Values&... values)
{
    return detail::formatText(pattern.std_str_view(), values...);
}

/**
 * @brief Formats text with `std::format`'s syntax using a run-time list of string values.
 *
 * @details
 * - Same syntax and the same failures as the variadic overloads: `{}`, `{0}`, `{{` and `}}`, `std::format_error` when
 *   the template is malformed or names more values than the list holds.
 * - A list longer than kMaxValues is an error rather than a silent truncation.
 *
 * @tparam Pattern Type of the template (see FormatPattern).
 * @param pattern Template written in `std::format` syntax.
 * @param values  Values in placeholder order.
 * @return The formatted text.
 * @throws std::format_error The template is malformed, names more values than @p values holds, or the list is longer
 *                           than kMaxValues.
 */
template <FormatPattern Pattern>
String format(const Pattern& pattern, std::initializer_list<String> values)
{
    return detail::formatList(detail::asFormatView(pattern), values);
}

/**
 * @brief Formats text with `std::format`'s syntax using a run-time list of string values, taking the template as a
 *        `vn::String`.
 *
 * @details
 * - The `String` template form of the list overload; see it for the syntax and the failures.
 *
 * @param pattern Template written in `std::format` syntax.
 * @param values  Values in placeholder order.
 * @return The formatted text.
 * @throws std::format_error The template is malformed, names more values than @p values holds, or the list is longer
 *                           than kMaxValues.
 */
inline String format(const String& pattern, std::initializer_list<String> values)
{
    return detail::formatList(pattern.std_str_view(), values);
}

VN_CORE_NS_END
