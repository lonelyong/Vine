#include <vine/appfw/gui/GuiOptions.hpp>

#include <cstddef>

#include <QCoreApplication>
#include <QStringList>

#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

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
            tokens.push_back(vn::appfw::detail::fromQString(arguments[index]));
        }
    }
    return parseGuiInvocation(std::span<const String>(tokens));
}

VN_APPFWGUI_NS_END
