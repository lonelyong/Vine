#pragma once

#include <initializer_list>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/Translation.hpp>

namespace vn::app_shell::detail
{

/**
 * @brief Answers whether any field contains the filter text, case-insensitively.
 *
 * @details
 * - An empty filter matches everything: the parameter is optional, and "no filter" is the ordinary listing.
 * - The match is a substring of the lowered text, so a caller may type a part of a name - the console's own query
 *   idiom - instead of a full one.
 *
 * @param filter Text to look for; empty accepts every field.
 * @param fields The texts one row exposes to the filter (name, alias, description, ...).
 * @return true when the filter is empty or one field contains it.
 */
inline bool matchesFilter(const String& filter, std::initializer_list<String> fields)
{
    if (filter.empty()) {
        return true;
    }
    const String needle = filter.toLower();
    for (const String& field : fields) {
        if (!field.empty() && field.toLower().find(needle) != String::npos) {
            return true;
        }
    }
    return false;
}

/**
 * @brief The one optional positional `filter` parameter a `list_*` command declares.
 *
 * @details
 * - Positional and optional, so the console form is `list_commands document`; the same declaration also accepts
 *   `--filter` / `-f`, and completion offers all three.
 * - One helper keeps every listing's parameter identical, so the commands cannot drift in their grammar.
 *
 * @param description Prompt and usage text the command states for its own subject.
 * @return A one-parameter default set.
 */
inline vn::appfw::CommandParameterSet filterParameterSet(const String& description)
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default = true;
    set.parameters.push_back(CommandParameter{
        .name        = u8"filter",
        .short_name  = u8'f',
        .kind        = CommandParameterKind::String,
        .position    = 0,
        .required    = false,
        .description = description,
    });
    return set;
}

/**
 * @brief The shape of one listed row: a record of leaf fields, in the order a row carries them.
 *
 * @details
 * - One field per column, and the first field is the row's subject (its name, number or key); the same record shape
 *   serves a list of rows and a query that answers one row, so the two cannot state a row two ways.
 *
 * @param fields One `(name, kind)` pair per column, in the order a row carries them.
 * @return The declared record shape.
 */
inline vn::appfw::CommandShape rowShape(
    std::initializer_list<std::pair<vn::String, vn::appfw::CommandParameterKind>> fields)
{
    return vn::appfw::CommandShape::record(fields);
}

/**
 * @brief The shape a `list_*` command declares for its rows: a list whose element is rowShape()'s record.
 *
 * @details
 * - One row per listed match, and the field order given here IS the order rowValue() must produce, so a listing
 *   states its columns once and its data answer cannot drift from them.
 *
 * @param fields One `(name, kind)` pair per column, in the order a row carries them.
 * @return The declared `rows` shape.
 */
inline vn::appfw::CommandShape rowsShape(
    std::initializer_list<std::pair<vn::String, vn::appfw::CommandParameterKind>> fields)
{
    return vn::appfw::CommandShape::list(rowShape(fields));
}

/**
 * @brief One row as a value: the column values in the order rowsShape() declares them.
 *
 * @param fields One value per declared column, in the same order.
 * @return The sequence a declared record value holds.
 */
inline vn::appfw::CommandValue rowValue(std::initializer_list<vn::appfw::CommandValue> fields)
{
    return vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>(fields));
}

/**
 * @brief One document as a numbered entry: `1. Title (type id)`.
 *
 * @details
 * - The number is the document's 1-based position in DocumentManager::documents(), which is the creation order; it is
 *   the same number `switch_document` resolves, so a listed row is a fleet copyable argument.
 * - One spelling serves the list, the current-document query and the switch refusal, so the three cannot number or
 *   name the same set differently.
 *
 * @param document Document to summarize.
 * @param index    Zero-based position in the manager's open set.
 * @return The numbered entry.
 */
inline String documentSummary(const vn::appfw::Document& document, std::size_t index)
{
    String text = String::fromUtf8(std::to_string(index + 1));
    text += String(u8". ");
    text += document.title();
    text += String(u8" (") + document.typeId() + String(u8")");
    return text;
}

/**
 * @brief One document as a list row: the current one is marked `*`, and a dirty one carries `[modified]`.
 *
 * @param document Document to render.
 * @param index    Zero-based position in the manager's open set.
 * @param current  Whether this document is DocumentManager::current().
 * @return The row.
 */
inline String documentRow(const vn::appfw::Document& document, std::size_t index, bool current)
{
    String line = current ? String(u8"* ") : String(u8"  ");
    line += documentSummary(document, index);
    if (document.isDirty()) {
        line += vn::appfw::translate("app_shell", "  [modified]");
    }
    return line;
}

/**
 * @brief Returns the translated name of a plugin state, for a text listing.
 *
 * @details
 * - The plugin manager dialog paints the same states from its own catalogue; this is the console's spelling of the same
 *   answer, so `list_plugins` can be read without opening a window.
 *
 * @param state Resolved state of one discovered plugin.
 * @return The translated label.
 */
inline String pluginStateLabel(vn::appfw::PluginState state)
{
    using vn::appfw::PluginState;
    switch (state) {
    case PluginState::Unavailable: return vn::appfw::translate("app_shell", "unavailable");
    case PluginState::Shadowed: return vn::appfw::translate("app_shell", "shadowed");
    case PluginState::Discovered: return vn::appfw::translate("app_shell", "discovered");
    case PluginState::Loaded: return vn::appfw::translate("app_shell", "loaded");
    case PluginState::SkippedByHost: return vn::appfw::translate("app_shell", "skipped by host");
    case PluginState::DeniedByPolicy: return vn::appfw::translate("app_shell", "denied by policy");
    case PluginState::DisabledByPolicy: return vn::appfw::translate("app_shell", "disabled by policy");
    case PluginState::DisabledByUser: return vn::appfw::translate("app_shell", "disabled by user");
    case PluginState::BlockedByDependency: return vn::appfw::translate("app_shell", "blocked by a dependency");
    }
    return {};
}

} // namespace vn::app_shell::detail
