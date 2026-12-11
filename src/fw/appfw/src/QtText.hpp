#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstddef>
#include <initializer_list>
#include <string_view>

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

// Qt's side of the framework's text: the ONE set of conversions between a String and the Qt types a host hands over or
// takes back (QString, QByteArray), and `formatQt`, the `%1` dialect a catalogue sentence is filled in.
//
// The header is named after that subject rather than after its medium: `Format` already means core's `vn::format`
// (`vine/Format.hpp`, the `{}` dialect), so a private `Format.hpp` beside it was a second thing by one name - and a
// trap, because `#include "Format.hpp"` and `#include <vine/Format.hpp>` then picked different files.
//
// A conversion is named after the Qt type it targets or reads: `toQString` / `fromQString` (a QString),
// `toQByteArray` / `fromQByteArray` (a document's encoded bytes). `toQtText` is the one other name, and it names the
// ARGUMENT `QString::arg` takes rather than a type: the text types convert, and a number passes through so that Qt,
// not this header, writes it.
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

inline int toQtText(int value)
{
    return value;
}

inline unsigned int toQtText(unsigned int value)
{
    return value;
}

inline long toQtText(long value)
{
    return value;
}

inline unsigned long toQtText(unsigned long value)
{
    return value;
}

inline long long toQtText(long long value)
{
    return value;
}

inline unsigned long long toQtText(unsigned long long value)
{
    return value;
}

inline double toQtText(float value)
{
    return static_cast<double>(value);
}

inline double toQtText(double value)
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
