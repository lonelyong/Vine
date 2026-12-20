#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

// The module's ONE set of text conversions: how a String becomes the text another party takes or hands back.
//
// The log side has two spellings because its callers differ: a VIEW for the calls inside catch blocks and detached
// coroutines, where an allocation would turn a handled error into std::terminate(), and an owned std::string for a call
// site that builds another text from the bytes. Both delegate to String's own accessors (std_str_view() / as_std_str()),
// so the bytes have one implementation in core; only a PATH is converted here, through u8string(), because
// path::string() uses the platform's narrow code page. A Qt host hands over or takes back QString/QByteArray through
// the functions below, and a catalogue sentence is filled in by formatQt's `%1` dialect.
//
// The header is named after that subject rather than after its medium: `Format` already means core's `vn::format`
// (`vine/Format.hpp`, the `{}` dialect), so a private `Format.hpp` beside it would make `#include "Format.hpp"` and
// `#include <vine/Format.hpp>` name two different files.
//
// A conversion is named after the type it targets or reads: `toQString` / `fromQString` (a QString),
// `toQByteArray` / `fromQByteArray` (a document's encoded bytes), `toPath` (a std::filesystem::path), `toUtf8` (the
// text a log line carries). `toQtText` is the one other name, and it names the ARGUMENT `QString::arg` takes rather
// than a type: text converts, and a number passes through so that Qt, not this header, writes it.
namespace detail
{

/**
 * @brief Converts framework text to a QString, keeping every code unit of it.
 *
 * @details
 * - This is the module's only String-to-QString conversion: the console renderers, the JSON formatter and the GUI all
 *   call it, so one text cannot become a QString one way in a terminal and another in a dialog (`G1`, `G6`).
 * - The length is carried, so an embedded NUL is part of the text rather than its end.
 *
 * @param value UTF-8 text to convert.
 * @return The same text as a QString.
 */
inline QString toQString(const String& value)
{
    const std::string_view bytes = value.std_str_view();
    return QString::fromUtf8(bytes.data(), static_cast<int>(bytes.size()));
}

/**
 * @brief Converts a filesystem path to the QString a Qt API takes.
 *
 * @details
 * - The path's own text goes through UTF-8, so an install path holding non-ASCII is not mangled by the platform's
 *   narrow code page (`G1`).
 *
 * @param path Path to convert.
 * @return The path's own text as a QString.
 */
inline QString toQString(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief Converts a QString back to framework text, keeping every code unit it holds.
 *
 * @param value Text to convert; the UTF-8 length is read, not searched for.
 * @return The same text as a String.
 */
inline String fromQString(const QString& value)
{
    const QByteArray bytes = value.toUtf8();
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief Converts a QString to a filesystem path, through its UTF-8 bytes.
 *
 * @details
 * - The inverse of toQString(path): the bytes a Qt API reported are the path's own text, not the platform's narrow
 *   encoding.
 *
 * @param text Path text to convert.
 * @return The path the text names.
 */
inline std::filesystem::path toPath(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief Wraps framework text as the encoded UTF-8 bytes a Qt writer takes.
 *
 * @details
 * - The inverse of fromQByteArray, and the same care: the length is carried, so an embedded NUL is part of the text.
 *
 * @param value UTF-8 text to encode.
 * @return The same bytes as a QByteArray.
 */
inline QByteArray toQByteArray(const String& value)
{
    const std::string_view bytes = value.std_str_view();
    return QByteArray(bytes.data(), static_cast<int>(bytes.size()));
}

/**
 * @brief Wraps a document's encoded UTF-8 bytes as framework text.
 *
 * @details
 * - `QJsonDocument::toJson()` answers a QByteArray, and what the caller needs back is the document's text, not a Qt
 *   container; so this reads the bytes where they are and names its source type, the way fromQString names its own.
 *
 * @param bytes Encoded document, as Qt's JSON writer produced it.
 * @return The same bytes as a String.
 */
inline String fromQByteArray(const QByteArray& bytes)
{
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief Converts a filesystem path to the UTF-8 text a log line carries.
 *
 * @details
 * - path::string() uses the native narrow encoding, which throws for characters the ANSI code page cannot represent;
 *   the project is UTF-8 throughout, so a path is converted through u8string() (`G6`).
 *
 * @param path Path to convert.
 * @return The path as UTF-8 text.
 */
inline std::string toUtf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/**
 * @brief Views framework text as the UTF-8 bytes a log line carries, without allocating.
 *
 * @details
 * - For the calls inside catch blocks and detached coroutines: an allocation or a logger failure there would turn a
 *   handled error into a std::terminate(). Logging guarantees it never throws, and `String::std_str_view()` is
 *   `noexcept`, so this side stays allocation- and failure-free.
 * - Delegates to `String`, so the bytes have one implementation, in core (`G1`).
 *
 * @param text Text to view.
 * @return The same bytes as a view; valid while @p text lives.
 */
inline std::string_view toUtf8View(const String& text) noexcept
{
    return text.std_str_view();
}

/**
 * @brief Copies framework text into the owned UTF-8 text a call site builds another text from.
 *
 * @details
 * - The owned spelling exists for a caller that concatenates the result; a log line takes the view above instead.
 * - Delegates to `String::as_std_str()`, so the bytes are the same ones, not a conversion.
 *
 * @param text Text to copy.
 * @return The same bytes, owned.
 */
inline std::string toUtf8(const String& text)
{
    return text.as_std_str();
}

// Textual values are handed to QString::arg as they are; numbers deliberately keep their own type so that Qt, not this
// header, decides how they are written (decimal without grouping, shortest round-trip for doubles).
inline QString toQtText(const QString& value)
{
    return value;
}

inline QString toQtText(const QStringView& value)
{
    return value.toString();
}

inline QString toQtText(const String& value)
{
    return toQString(value);
}

inline QString toQtText(const char* value)
{
    return QString::fromUtf8(value);
}

inline QString toQtText(const char8_t* value)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(value));
}

inline double toQtText(float value)
{
    return static_cast<double>(value);
}

/**
 * @brief Passes any other number through unchanged, so QString::arg writes it.
 *
 * @param value Number to pass through.
 * @return The same number, in its own type.
 */
template <typename T>
    requires(std::is_arithmetic_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, float>)
constexpr T toQtText(T value) noexcept
{
    return value;
}

// Qt has no arg(bool): passing one would silently print 0 or 1, so the caller has to word it.
inline void toQtText(bool) = delete;

} // namespace detail

/**
 * @brief Formats text with `QString::arg`'s syntax (`%1`..`%99`) and returns a UTF-8 `String`.
 *
 * @details
 * - Behaviour is `QString(pattern).arg(v0).arg(v1)...`: each value replaces the lowest-numbered placeholder still in the
 *   text, so a template whose first marker is `%2` is filled by the first value, the way Qt fills it.
 * - Numbers keep Qt's own text: an integer is decimal without grouping, a `double` uses Qt's shortest round-trip form.
 *   They must not be converted to text before the call, or the result stops matching `QString::arg`.
 * - A missing value leaves its placeholder in the text; the function never throws.
 * - This is the dialect of the translation catalog, and it matches what the Qt widgets produce for the same sentence.
 *   It stays private to appfw because it needs Qt; `vn::format()` in core is the standard-dialect counterpart.
 *
 * @param pattern Template written with `%1`..`%99` placeholders.
 * @param values  Values in placeholder order; each is converted the way `QString::arg` converts it.
 * @return The formatted text.
 */
template <typename... Values>
String formatQt(const String& pattern, const Values&... values)
{
    QString text = detail::toQString(pattern);
    if constexpr (sizeof...(values) > 0) {
        // A comma fold over this "assignment pack expansion" is a syntax error on MSVC; the initializer list expands
        // the same pack and still evaluates it left to right.
        const int ordered[] = { 0, (text = text.arg(detail::toQtText(values)), 0)... };
        static_cast<void>(ordered);
    }
    return detail::fromQString(text);
}

/**
 * @brief Fills a `%1`..`%99` template from a list of already-textual values.
 *
 * @details
 * - Same behaviour as the variadic overload, and the same `QString::arg` result for text values. It exists so a call
 *   site that already holds a `{ … }` list does not have to spell the values out.
 *
 * @param pattern Template written with `%1`..`%99` placeholders.
 * @param values  Values in placeholder order.
 * @return The formatted text.
 */
inline String formatQt(const String& pattern, std::initializer_list<String> values)
{
    QString text = detail::toQString(pattern);
    for (const String& value : values) {
        text = text.arg(detail::toQString(value));
    }
    return detail::fromQString(text);
}

VN_APPFW_NS_END
