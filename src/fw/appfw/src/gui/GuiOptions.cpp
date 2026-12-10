#include <vine/appfw/gui/GuiOptions.hpp>

#include <cstddef>

#include <QCoreApplication>
#include <QStringList>

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Converts one Qt argument to the framework string.
 *
 * @details
 * - UTF-16 to UTF-8 is the one conversion `vn::String` does not spell itself; `String::fromUtf16()` is the shared
 *   rule for it (`ConfigManager` and the widget wrappers convert the same way), so a path outside ASCII survives the
 *   round trip on every platform.
 *
 * @param text Argument as Qt holds it.
 * @return The same text as UTF-8.
 */
String fromQString(const QString& text)
{
    return String::fromUtf16(reinterpret_cast<const char16_t*>(text.utf16()), static_cast<std::size_t>(text.size()));
}

} // namespace

GuiInvocation parseGuiInvocation(std::span<const String> after_program)
{
    GuiInvocation invocation;

    bool options_ended = false;
    for (std::size_t index = 0; index < after_program.size(); ++index)
    {
        const String& token = after_program[index];
        if (!options_ended)
        {
            if (token == u8"--")
            {
                options_ended = true;
                continue;
            }
            if (token == u8"--open")
            {
                if (index + 1 < after_program.size())
                {
                    invocation.open_type_id = after_program[++index];
                }
                // A missing value is a malformed invocation, not a file: nothing consumes the next token either way.
                continue;
            }
            if (!token.empty() && token[0] == u8'-')
            {
                continue; // An option this grammar does not know; a path that starts with '-' is passed after `--`.
            }
        }
        invocation.files.emplace_back(token.as_std_u8str());
    }
    return invocation;
}

GuiInvocation parseGuiInvocation()
{
    const QStringList arguments = QCoreApplication::arguments();

    std::vector<String> tokens;
    if (arguments.size() > 1)
    {
        tokens.reserve(static_cast<std::size_t>(arguments.size() - 1));
        for (qsizetype index = 1; index < arguments.size(); ++index) // [0] is the program name.
        {
            tokens.push_back(fromQString(arguments[index]));
        }
    }
    return parseGuiInvocation(std::span<const String>(tokens));
}

VN_APPFWGUI_NS_END
