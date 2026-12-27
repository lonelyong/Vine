#include <vine/appfw/cli/CliOptions.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/Plugin.hpp>

#include "../CommandGrammar.hpp"
#include "CliActionTable.hpp"
#include "CliProcessOptions.hpp"
#include "CommandJsonValue.hpp"
#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

namespace
{

// The string conversions live in CommandJsonValue (the private Qt mechanism); the tokens a command document spells
// live in the SDK header CommandDocumentVocabulary. This file owns the help and version documents.
using detail::fromQByteArray;
using detail::toQString;

/**
 * @brief Returns the usage lines a product action shows in the action list, generated from its declaration.
 *
 * @details
 * - One line per declared parameter set; the first line drops the `usage: ` lead-in the generated grammar carries, and
 *   continuation lines drop their alignment indent so the caller can place every spelling at the same action column.
 * - A multi-set action must show all its spellings here: the action list is the only place a reader learns them before
 *   asking for `help <action>`.
 *
 * @param action Product action declaration.
 * @return The usage lines, in declaration order; never empty.
 */
std::vector<std::string> productActionUsageLines(const CliProductAction& action)
{
    const String             usage = commandUsageText(action.name, action.parameters);
    std::vector<std::string> lines;
    std::size_t              begin = 0;
    while (true) {
        std::size_t end = usage.find(u8'\n', begin);
        if (end == String::npos) {
            end = usage.size();
        }
        String line = usage.substr(begin, end - begin);
        if (lines.empty() && line.startsWith(u8"usage: ")) {
            line = line.substr(7);
        }
        lines.push_back(line.trimmed().as_std_str());
        if (end == usage.size()) {
            break;
        }
        begin = end + 1;
    }
    return lines;
}

/**
 * @brief Builds one product action's help block from its declaration, with the program name in the usage lines.
 *
 * @param program Program name shown before the action name.
 * @param action  Product action declaration.
 * @return The action's help block.
 */
String productActionHelpText(const String& program, const CliProductAction& action)
{
    const String description = action.description.empty() ? action.summary : action.description;
    // The shared help generator already renders multi-set usage lines and indents continuation lines under the command
    // name; passing `program action` as the command name puts the program in every usage line without a string rewrite.
    String text = commandHelpText(program + u8" " + action.name, description, action.parameters, action.outputs);
    if (text.startsWith(u8"usage: ")) {
        text = String(u8"Usage: ") + text.substr(7);
    }
    text += u8"\n\nThis is a standalone product action: it owns its declared arguments and output contract and runs "
            u8"before the application host.\n";
    text += String(u8"Log options (--quiet/--verbose/--debug) and '--result-format <name>' may appear after '")
            + action.name + u8"' (until '--'); host process options are refused.\n";
    return text;
}

} // namespace

String cliVersionText(const AppInfo& info)
{
    // The product name is the host's to declare; the framework names no product, so an unnamed host starts the line at
    // the version rather than borrowing a name that is not its own (G1 / G13).
    String text = info.name;
    if (!info.version.empty()) {
        if (!text.empty()) {
            text += String(u8" ");
        }
        text += info.version;
    }
    text += String(u8" (framework ");
    text += String::fromUtf8(VN_APPFW_VERSION);
    text += String(u8", plugin ABI ");
    text += String::fromUtf8(std::to_string(VN_APPFW_PLUGIN_ABI_VERSION));
    text += String(u8")");
    return text;
}

String cliVersionJson(const AppInfo& info)
{
    QJsonObject object;
    object.insert(QStringLiteral("name"), toQString(info.name));
    object.insert(QStringLiteral("version"), toQString(info.version));
    object.insert(QStringLiteral("framework"), QString::fromUtf8(VN_APPFW_VERSION));
    object.insert(QStringLiteral("plugin_abi"), static_cast<int>(VN_APPFW_PLUGIN_ABI_VERSION));
    return fromQByteArray(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

String cliHelpText(const String& program, const String& action, std::span<const CliProductAction> product_actions)
{
    const std::string name = program.as_std_str();
    std::string       text;

    if (const detail::BuiltinActionSpec* spec = action.empty() ? nullptr : detail::findBuiltinAction(action);
        spec != nullptr) {
        text += "Usage: " + name + " ";
        text += spec->usage;
        text += "\n\n";
        text += spec->summary;
        text += "\n\nOptions:\n";
        if (spec->takes_json) {
            text += "      --json           Print this action's one document\n";
        }
        else {
            text += "      (none)\n";
        }
        text += "\n";
        if (spec->preboot) {
            text += "This action answers before the process exists: it takes no process option and loads no plugin.\n";
        }
        else {
            text += "Process options appear after the action; run '" + name + " help' for the grammar.\n";
        }
        return String::fromUtf8(text);
    }
    if (const CliProductAction* product =
          action.empty() ? nullptr : detail::findProductAction(action, product_actions);
        product != nullptr) {
        return productActionHelpText(program, *product);
    }

    text += "Usage: " + name + " <action> [options] [arguments]\n\n";
    text += "Actions:\n";
    struct ActionRow
    {
        std::string usage;
        std::string summary;
    };
    std::vector<ActionRow> rows;
    const std::span<const detail::BuiltinActionSpec> builtins = detail::builtinActions();
    rows.reserve(builtins.size() + product_actions.size());
    for (const detail::BuiltinActionSpec& row : builtins) {
        rows.push_back(ActionRow{ row.usage, row.summary });
    }
    for (const CliProductAction& product : product_actions) {
        const std::vector<std::string> lines = productActionUsageLines(product);
        rows.push_back(ActionRow{ lines.front(), product.summary.as_std_str() });
        for (std::size_t line = 1; line < lines.size(); ++line) {
            rows.push_back(ActionRow{ lines[line], {} });
        }
    }
    std::size_t width = 0;
    for (const ActionRow& row : rows) {
        width = std::max(width, row.usage.size());
    }
    for (const ActionRow& row : rows) {
        text += "  ";
        text += row.usage;
        if (!row.summary.empty()) {
            text += std::string(width - row.usage.size() + 3, ' ');
            text += row.summary;
        }
        text += "\n";
    }

    text += "\nProcess options (after the action, until '--'):\n";
    const std::span<const detail::ProcessOptionSpec> options = detail::processOptions();
    std::size_t option_width = 0;
    for (const detail::ProcessOptionSpec& option : options) {
        std::size_t length = std::strlen(option.name);
        if (option.takes_value) {
            length += 1 + std::strlen(option.value_label);
        }
        if (length > option_width) {
            option_width = length;
        }
    }
    for (const detail::ProcessOptionSpec& option : options) {
        std::string spelling = "      ";
        spelling += option.name;
        if (option.takes_value) {
            spelling += " ";
            spelling += option.value_label;
        }
        text += spelling;
        text += std::string(option_width - (spelling.size() - 6) + 1, ' ');
        text += option.description;
        text += "\n";
    }
    text += "\nSession commands are not top-level actions: run 'repl' to use them on an open document.\n";
    text += "A product action listed above is a standalone job with its own arguments and configuration.\n";
    text += "Log options (--quiet/--verbose/--debug) apply to every executing action.\n";
    text += "Queries and 'version' take '--json'; a product action selects its machine result document with\n";
    text += "'--result-format <name>'.\n";
    text += "The other process options configure the application host and are refused with a product action.\n";
    text += "\nWithout an action, '--help' prints this grammar; an interactive shell starts when stdin is a terminal.\n";
    text += "\nExit codes: 0 success, 1 failed, 2 usage error, 3 not applicable, 130 cancelled, 143 terminated.\n";
    text += "\nRun '" + name + " help <action>' for an action's options.\n";
    return String::fromUtf8(text);
}

VN_APPFW_NS_END
