#include "CliOutput.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "CommandGrammar.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief Converts an SDK string to a QString.
 */
QString toQString(const String& text)
{
    return QString::fromUtf8(text.std_str_view().data(), static_cast<int>(text.size()));
}

/**
 * @brief Converts a Qt byte array to an SDK string.
 */
String fromQByteArray(const QByteArray& bytes)
{
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief Copies an SDK string into a std::string for the text tables.
 */
std::string toStdString(const String& text)
{
    return std::string(text.std_str_view());
}

/**
 * @brief Copies a path into a std::string as UTF-8.
 */
std::string pathText(const std::filesystem::path& path)
{
    return String(path.u8string()).as_std_str();
}

/**
 * @brief Returns the lower-case spelling of a host kind.
 */
std::string hostKindName(HostKind kind)
{
    switch (kind) {
    case HostKind::Unspecified: return "unspecified";
    case HostKind::Desktop: return "desktop";
    case HostKind::Console: return "console";
    case HostKind::Server: return "server";
    case HostKind::Test: return "test";
    }
    return "unspecified";
}

/**
 * @brief Appends the capability spellings a bitmask holds.
 */
void appendCapabilities(HostCapability capabilities, std::vector<std::string>& names)
{
    if (testFlag(capabilities, HostCapability::Widgets)) {
        names.emplace_back("widgets");
    }
    if (testFlag(capabilities, HostCapability::Render)) {
        names.emplace_back("render");
    }
}

/**
 * @brief Returns the capability spellings as a JSON array.
 */
QJsonArray capabilitiesJson(HostCapability capabilities)
{
    std::vector<std::string> names;
    appendCapabilities(capabilities, names);

    QJsonArray array;
    for (const std::string& name : names) {
        array.append(QString::fromStdString(name));
    }
    return array;
}

/**
 * @brief Returns the lower-case spelling of a plugin domain.
 */
std::string domainName(PluginDomain domain)
{
    return domain == PluginDomain::Product ? "product" : "shared";
}

/**
 * @brief Returns the lower-case spelling of an install scope.
 */
std::string scopeName(PluginScope scope)
{
    switch (scope) {
    case PluginScope::BuiltIn: return "builtin";
    case PluginScope::User: return "user";
    case PluginScope::AllUsers: return "all-users";
    }
    return "builtin";
}

/**
 * @brief Returns the stable spelling of an availability reason; empty for "available".
 */
std::string reasonName(CommandAvailabilityReason reason)
{
    switch (reason) {
    case CommandAvailabilityReason::None: return {};
    case CommandAvailabilityReason::NotRegistered: return "not-registered";
    case CommandAvailabilityReason::Disabled: return "disabled";
    case CommandAvailabilityReason::NeedsDocument: return "needs-document";
    case CommandAvailabilityReason::WrongDocumentType: return "wrong-document-type";
    case CommandAvailabilityReason::NeedsView: return "needs-view";
    case CommandAvailabilityReason::MissingHostCapability: return "missing-host-capability";
    case CommandAvailabilityReason::NotInteractive: return "not-interactive";
    case CommandAvailabilityReason::NotApplicable: return "not-applicable";
    case CommandAvailabilityReason::Unavailable: return "unavailable";
    }
    return {};
}

/**
 * @brief Returns the execution flags as a list of spellings.
 */
std::vector<std::string> flagNames(CommandFlags flags)
{
    std::vector<std::string> names;
    if (testFlag(flags, CommandFlags::Undoable)) {
        names.emplace_back("undoable");
    }
    if (testFlag(flags, CommandFlags::Exclusive)) {
        names.emplace_back("exclusive");
    }
    if (testFlag(flags, CommandFlags::LongRunning)) {
        names.emplace_back("long-running");
    }
    if (testFlag(flags, CommandFlags::NeedsDocument)) {
        names.emplace_back("needs-document");
    }
    if (testFlag(flags, CommandFlags::NeedsView)) {
        names.emplace_back("needs-view");
    }
    return names;
}

/**
 * @brief Joins spellings with ", "; empty input answers "none".
 */
std::string joinOrNone(const std::vector<std::string>& names)
{
    if (names.empty()) {
        return "none";
    }

    std::string text;
    for (const std::string& name : names) {
        if (!text.empty()) {
            text += ", ";
        }
        text += name;
    }
    return text;
}

/**
 * @brief Pads a text to a column width (bytes; the listing's vocabulary is ASCII).
 */
std::string padded(std::string_view text, std::size_t width)
{
    std::string cell(text);
    if (cell.size() < width) {
        cell.append(width - cell.size(), ' ');
    }
    return cell;
}

/**
 * @brief Renders the requirement facts as one line.
 */
std::string requirementsText(const CommandRequirements& requirements)
{
    std::vector<std::string> parts;
    if (requirements.needs_document) {
        parts.emplace_back("document");
    }
    if (!requirements.document_types.empty()) {
        std::vector<std::string> types;
        types.reserve(requirements.document_types.size());
        for (const String& type : requirements.document_types) {
            types.push_back(toStdString(type));
        }
        parts.push_back("document types: " + joinOrNone(types));
    }
    if (requirements.needs_view) {
        parts.emplace_back("view");
    }
    if (requirements.host_capabilities != HostCapability::None) {
        std::vector<std::string> capabilities;
        appendCapabilities(requirements.host_capabilities, capabilities);
        parts.push_back("host: " + joinOrNone(capabilities));
    }
    if (requirements.interactive) {
        parts.emplace_back("interactive");
    }
    return joinOrNone(parts);
}

/**
 * @brief Renders the declared availability as "yes" or "no (reason: detail)".
 */
std::string availabilityText(const CommandAvailability& availability)
{
    if (availability.isAvailable()) {
        return "yes";
    }

    std::string text = "no (";
    text += reasonName(availability.reason);
    if (!availability.detail.empty()) {
        text += ": ";
        text += toStdString(availability.detail);
    }
    text += ")";
    return text;
}

/**
 * @brief Returns the stable machine spelling of a parameter kind.
 *
 * @details
 * - This is the schema vocabulary (`string`, `integer`, `double`, `point3d`, `file`, `directory`, `choice`), not the
 *   human phrase kindLabel() renders: a machine contract does not change when a sentence does (G4).
 */
std::string parameterKindName(CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::String: return "string";
    case CommandParameterKind::Integer: return "integer";
    case CommandParameterKind::Double: return "double";
    case CommandParameterKind::Point3d: return "point3d";
    case CommandParameterKind::File: return "file";
    case CommandParameterKind::Directory: return "directory";
    case CommandParameterKind::Choice: return "choice";
    }
    return "string";
}

/**
 * @brief Returns the stable machine spelling of a command status.
 */
std::string statusName(CommandStatus status)
{
    switch (status) {
    case CommandStatus::Success: return "success";
    case CommandStatus::Failed: return "failed";
    case CommandStatus::NotApplicable: return "not_applicable";
    case CommandStatus::Cancelled: return "cancelled";
    case CommandStatus::InvalidArguments: return "invalid_arguments";
    }
    return "failed";
}

/**
 * @brief Renders a short option name; empty text when the parameter declares none.
 */
QString shortNameText(char8_t short_name)
{
    if (short_name == 0) {
        return {};
    }
    const char text[2] = { static_cast<char>(short_name), '\0' };
    return QString::fromUtf8(text, 1);
}

/**
 * @brief Renders one produced value in the JSON type of its DECLARED kind.
 *
 * @details
 * - The kind decides the shape, never the value's own storage: a Double is a JSON number even when it was supplied
 *   as an integer token, and a Point3d is an object with x/y/z rather than the record's `x,y,z` text.
 * - A value that does not hold the declared kind is a framework invariant (dispatch converts it); the fallback to
 *   the canonical text keeps a diagnostic readable instead of dropping the field.
 */
QJsonValue valueJson(const CommandValue& value, CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::Integer:
        if (const int* number = value.integerValue()) {
            return QJsonValue(*number);
        }
        break;
    case CommandParameterKind::Double:
        if (const double* number = value.doubleValue()) {
            return QJsonValue(*number);
        }
        if (const int* number = value.integerValue()) {
            return QJsonValue(static_cast<double>(*number));
        }
        break;
    case CommandParameterKind::Point3d:
        if (const math::Point3d* point = value.pointValue()) {
            QJsonObject object;
            object.insert(QStringLiteral("x"), point->x);
            object.insert(QStringLiteral("y"), point->y);
            object.insert(QStringLiteral("z"), point->z);
            return object;
        }
        break;
    case CommandParameterKind::String:
    case CommandParameterKind::File:
    case CommandParameterKind::Directory:
    case CommandParameterKind::Choice:
        if (const String* text = value.stringValue()) {
            return toQString(*text);
        }
        break;
    }
    return toQString(value.toString());
}

/**
 * @brief Renders one interval end as `{value, excluded}`, or null when the end is unbounded.
 */
QJsonValue boundJson(const std::optional<CommandNumberBound>& bound)
{
    if (!bound.has_value()) {
        return QJsonValue();
    }
    QJsonObject object;
    object.insert(QStringLiteral("value"), bound->value);
    object.insert(QStringLiteral("excluded"), bound->excluded);
    return object;
}

/**
 * @brief Renders a declared constraint as the closed shape a consumer can check against.
 */
QJsonValue constraintJson(const CommandParameter& parameter)
{
    if (!parameter.constraint.has_value()) {
        return QJsonValue();
    }
    if (const auto* text = std::get_if<CommandTextConstraint>(&*parameter.constraint)) {
        QJsonObject object;
        object.insert(QStringLiteral("type"), QStringLiteral("text"));
        object.insert(QStringLiteral("min_length"),
                      text->min_length.has_value() ? QJsonValue(*text->min_length) : QJsonValue());
        object.insert(QStringLiteral("max_length"),
                      text->max_length.has_value() ? QJsonValue(*text->max_length) : QJsonValue());
        object.insert(QStringLiteral("pattern"), toQString(text->pattern));
        return object;
    }
    const CommandNumberInterval& interval = std::get<CommandNumberInterval>(*parameter.constraint);
    QJsonObject                  object;
    object.insert(QStringLiteral("type"), QStringLiteral("number"));
    object.insert(QStringLiteral("lower"), boundJson(interval.lower));
    object.insert(QStringLiteral("upper"), boundJson(interval.upper));
    return object;
}

/**
 * @brief Renders one declared parameter as the schema row a consumer calls it with.
 */
QJsonObject parameterJson(const CommandParameter& parameter)
{
    QJsonObject object;
    object.insert(QStringLiteral("name"), toQString(parameter.name));
    object.insert(QStringLiteral("short_name"), shortNameText(parameter.short_name));
    object.insert(QStringLiteral("kind"), QString::fromStdString(parameterKindName(parameter.kind)));
    object.insert(QStringLiteral("position"), parameter.position);
    object.insert(QStringLiteral("required"), parameter.required);
    object.insert(QStringLiteral("default"), parameter.default_value.has_value()
                                                  ? valueJson(*parameter.default_value, parameter.kind)
                                                  : QJsonValue());

    QJsonArray choices;
    for (const String& choice : parameter.choices) {
        choices.append(toQString(choice));
    }
    object.insert(QStringLiteral("choices"), choices);
    object.insert(QStringLiteral("description"), toQString(parameter.description));
    object.insert(QStringLiteral("label"), toQString(parameter.label));

    // A picker fact belongs to the kind that has a picker: `require_existing = true` on a Choice would state that
    // the value must name an existing file, which is not a fact of the declaration (G4).
    if (parameter.kind == CommandParameterKind::File || parameter.kind == CommandParameterKind::Directory) {
        QJsonArray extensions;
        for (const String& extension : parameter.extensions) {
            extensions.append(toQString(extension));
        }
        object.insert(QStringLiteral("extensions"), extensions);
        object.insert(QStringLiteral("require_existing"), parameter.require_existing);
    }
    if (parameter.kind == CommandParameterKind::String) {
        object.insert(QStringLiteral("names_object"), parameter.names_object);
    }
    object.insert(QStringLiteral("constraint"), constraintJson(parameter));
    return object;
}

/**
 * @brief Renders the declared parameter sets, each a complete spelling with its own parameter table.
 */
QJsonArray parameterSetsJson(std::span<const CommandParameterSet> sets)
{
    QJsonArray array;
    for (const CommandParameterSet& set : sets) {
        QJsonObject object;
        object.insert(QStringLiteral("name"), toQString(set.name));
        object.insert(QStringLiteral("is_default"), set.is_default);
        object.insert(QStringLiteral("description"), toQString(set.description));

        QJsonArray parameters;
        for (const CommandParameter& parameter : set.parameters) {
            parameters.append(parameterJson(parameter));
        }
        object.insert(QStringLiteral("parameters"), parameters);
        array.append(object);
    }
    return array;
}

/**
 * @brief Renders one produced value as the JSON shape its DECLARED shape states.
 *
 * @details
 * - A leaf is valueJson() of its kind; a record is an object keyed by the declared field names; a list is an array of
 *   its element's renderings. The declaration decides, so a sequence value needs no tag of its own (`G4`).
 * - A value that does not fit the shape is a framework invariant (the result funnel refused it); the fallback to the
 *   canonical text keeps a diagnostic readable instead of dropping the field, and a record of another arity is one
 *   such case rather than an out-of-bounds read.
 */
QJsonValue shapeValueJson(const CommandValue& value, const CommandShape& shape)
{
    if (shape.kind == CommandShape::Kind::Leaf) {
        return valueJson(value, shape.leaf_kind);
    }

    const std::vector<CommandValue>* items = value.listValue();
    if (items == nullptr) {
        return toQString(value.toString());
    }

    if (shape.kind == CommandShape::Kind::List) {
        QJsonArray array;
        for (const CommandValue& item : *items) {
            array.append(shapeValueJson(item, shape.children.front()));
        }
        return array;
    }

    if (items->size() != shape.children.size()) {
        return toQString(value.toString());
    }
    QJsonObject object;
    for (std::size_t index = 0; index < shape.children.size(); ++index) {
        const CommandShape& field = shape.children[index];
        object.insert(toQString(field.name), shapeValueJson((*items)[index], field));
    }
    return object;
}

/**
 * @brief Returns the stable machine spelling of a declared output shape's outer node.
 *
 * @details
 * - A leaf keeps the kind vocabulary (`integer`, `text`, ...), so a scalar output's document does not change when
 *   shapes arrive; a record and a list are named by their shape.
 */
std::string outputKindName(const CommandShape& shape)
{
    switch (shape.kind) {
    case CommandShape::Kind::Leaf: return parameterKindName(shape.leaf_kind);
    case CommandShape::Kind::Record: return "record";
    case CommandShape::Kind::List: return "list";
    }
    return "value";
}

/**
 * @brief Renders one shape as the declaration document states it, with no name.
 */
QJsonObject shapeJson(const CommandShape& shape)
{
    QJsonObject object;
    object.insert(QStringLiteral("kind"), QString::fromStdString(outputKindName(shape)));
    if (shape.kind == CommandShape::Kind::Record) {
        QJsonArray fields;
        for (const CommandShape& field : shape.children) {
            QJsonObject row = shapeJson(field);
            row.insert(QStringLiteral("name"), toQString(field.name));
            fields.append(row);
        }
        object.insert(QStringLiteral("fields"), fields);
    }
    else if (shape.kind == CommandShape::Kind::List) {
        object.insert(QStringLiteral("element"), shapeJson(shape.children.front()));
    }
    return object;
}

/**
 * @brief Renders the declared outputs as `{name, kind}` rows; a shaped output adds its field table or element.
 */
QJsonArray outputsJson(std::span<const CommandOutput> outputs)
{
    QJsonArray array;
    for (const CommandOutput& output : outputs) {
        QJsonObject object = shapeJson(output.shape);
        object.insert(QStringLiteral("name"), toQString(output.name));
        array.append(object);
    }
    return array;
}

/**
 * @brief Appends the generated usage block, indenting every line so a second parameter set stays part of its row.
 *
 * @param text  Text to append to.
 * @param usage Usage text generated by commandUsageText().
 */
void appendUsageBlock(std::string& text, const String& usage)
{
    std::size_t begin = 0;
    while (true) {
        std::size_t end = usage.find(u8'\n', begin);
        if (end == String::npos) {
            end = usage.size();
        }
        text += "  ";
        text.append(reinterpret_cast<const char*>(usage.data() + begin), end - begin);
        text += "\n";
        if (end == usage.size()) {
            break;
        }
        begin = end + 1;
    }
}

/**
 * @brief Builds the context header shared by both listings.
 */
std::string listingHeader(const CliListingContext& context, const char* count_label, std::size_t count)
{
    std::string text;
    text += "Product: " + toStdString(context.product);
    if (!context.product_id.empty()) {
        text += " (" + toStdString(context.product_id) + ")";
    }
    text += "\nHost: " + hostKindName(context.host_kind);

    std::vector<std::string> capabilities;
    appendCapabilities(context.capabilities, capabilities);
    text += " (capabilities: " + joinOrNone(capabilities) + ")\n";
    text += std::string(count_label) + ": " + std::to_string(count) + "\n";
    return text;
}

/**
 * @brief Appends the two plugin roots to a text header.
 */
void appendPluginRoots(std::string& text, const CliListingContext& context)
{
    if (!context.plugin_directory.empty()) {
        text += "Plugin directory: " + pathText(context.plugin_directory) + "\n";
    }
    if (!context.product_plugin_directory.empty()) {
        text += "Product plugin directory: " + pathText(context.product_plugin_directory) + "\n";
    }
}

/**
 * @brief Builds the plugin-listing JSON document.
 */
QJsonObject pluginListingRoot(const CliListingContext& context)
{
    QJsonObject root;
    root.insert(QStringLiteral("schema"), 1);
    root.insert(QStringLiteral("product"), toQString(context.product));
    root.insert(QStringLiteral("product_id"), toQString(context.product_id));

    QJsonObject host;
    host.insert(QStringLiteral("kind"), QString::fromStdString(hostKindName(context.host_kind)));
    host.insert(QStringLiteral("capabilities"), capabilitiesJson(context.capabilities));
    root.insert(QStringLiteral("host"), host);

    if (!context.plugin_directory.empty()) {
        root.insert(QStringLiteral("plugin_directory"), QString::fromStdString(pathText(context.plugin_directory)));
    }
    if (!context.product_plugin_directory.empty()) {
        root.insert(QStringLiteral("product_plugin_directory"),
                    QString::fromStdString(pathText(context.product_plugin_directory)));
    }
    return root;
}

/**
 * @brief Builds the command-listing JSON document without the rows.
 */
QJsonObject commandListingRoot(const CliListingContext& context)
{
    QJsonObject root;
    root.insert(QStringLiteral("schema"), 1);
    root.insert(QStringLiteral("product"), toQString(context.product));
    root.insert(QStringLiteral("product_id"), toQString(context.product_id));

    QJsonObject host;
    host.insert(QStringLiteral("kind"), QString::fromStdString(hostKindName(context.host_kind)));
    host.insert(QStringLiteral("capabilities"), capabilitiesJson(context.capabilities));
    root.insert(QStringLiteral("host"), host);
    return root;
}

} // namespace

String cliPluginListText(const CliListingContext& context, std::span<const PluginEntry> entries)
{
    std::string text = listingHeader(context, "Plugins", entries.size());
    appendPluginRoots(text, context);
    text += "\n";

    // Five table columns; the details and the path belong to their row but not in the table, because either can be a
    // long diagnostic or an absolute path. Keeping them on their own indented line makes the listing readable in a
    // terminal and keeps one plugin's row from wrapping into the next one's.
    using Row = std::array<std::string, 5>;
    std::vector<Row> rows;
    rows.reserve(entries.size());
    for (const PluginEntry& entry : entries) {
        rows.push_back(Row{ toStdString(entry.info.name),
                            toStdString(entry.info.version),
                            domainName(entry.domain),
                            scopeName(entry.scope),
                            toStdString(pluginStateName(entry.state)) });
    }

    std::array<std::size_t, 5> widths{};
    const Row                  header{ "NAME", "VERSION", "DOMAIN", "SCOPE", "STATE" };
    for (const Row& row : rows) {
        for (std::size_t column = 0; column < widths.size(); ++column) {
            widths[column] = std::max(widths[column], row[column].size());
        }
    }
    for (std::size_t column = 0; column < widths.size(); ++column) {
        widths[column] = std::max(widths[column], header[column].size());
    }

    const auto append_row = [&text, &widths](const Row& row) {
        for (std::size_t column = 0; column < widths.size(); ++column) {
            text += padded(row[column], widths[column] + 2);
        }
        text += "\n";
    };

    append_row(header);
    for (std::size_t index = 0; index < entries.size(); ++index) {
        append_row(rows[index]);

        const PluginEntry& entry = entries[index];
        if (!entry.blocked_by.empty()) {
            text += "  blocked by: " + toStdString(entry.blocked_by) + "\n";
        }
        if (!entry.shadowed_by.empty()) {
            text += "  shadowed by: " + toStdString(entry.shadowed_by) + "\n";
        }
        if (!entry.detail.empty()) {
            text += "  detail: " + toStdString(entry.detail) + "\n";
        }
        if (!entry.path.empty()) {
            text += "  path: " + pathText(entry.path) + "\n";
        }
    }
    if (rows.empty()) {
        text += "(no plugins found)\n";
    }
    return String::fromUtf8(text);
}

String cliPluginListJson(const CliListingContext& context, std::span<const PluginEntry> entries)
{
    QJsonObject root = pluginListingRoot(context);

    QJsonArray plugins;
    for (const PluginEntry& entry : entries) {
        QJsonObject row;
        row.insert(QStringLiteral("name"), toQString(entry.info.name));
        row.insert(QStringLiteral("display_name"), toQString(entry.info.display_name));
        row.insert(QStringLiteral("version"), toQString(entry.info.version));
        row.insert(QStringLiteral("description"), toQString(entry.info.description));
        row.insert(QStringLiteral("vendor"), toQString(entry.info.vendor));
        row.insert(QStringLiteral("domain"), QString::fromStdString(domainName(entry.domain)));
        row.insert(QStringLiteral("product_id"), toQString(entry.product_id));
        row.insert(QStringLiteral("scope"), QString::fromStdString(scopeName(entry.scope)));
        row.insert(QStringLiteral("state"), toQString(pluginStateName(entry.state)));
        row.insert(QStringLiteral("blocked_by"), toQString(entry.blocked_by));
        row.insert(QStringLiteral("shadowed_by"), toQString(entry.shadowed_by));
        row.insert(QStringLiteral("detail"), toQString(entry.detail));
        row.insert(QStringLiteral("framework_version"), toQString(entry.framework_version));
        row.insert(QStringLiteral("path"), QString::fromStdString(pathText(entry.path)));

        QJsonArray dependencies;
        for (const String& dependency : entry.info.dependencies) {
            dependencies.append(toQString(dependency));
        }
        row.insert(QStringLiteral("dependencies"), dependencies);

        plugins.append(row);
    }
    root.insert(QStringLiteral("plugins"), plugins);
    return fromQByteArray(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

String cliCommandListText(const CliListingContext& context, std::span<const CliCommandRow> rows)
{
    std::string text = listingHeader(context, "Commands", rows.size());
    text += "\n";

    for (const CliCommandRow& row : rows) {
        text += toStdString(row.info.name);
        text += "  [";
        text += row.info.owner.empty() ? "host" : toStdString(row.info.owner);
        text += "]\n";
        if (!row.info.description.empty()) {
            text += "  " + toStdString(row.info.description) + "\n";
        }
        if (!row.info.group.empty()) {
            text += "  group: " + toStdString(row.info.group) + "\n";
        }
        std::vector<std::string> aliases;
        aliases.reserve(row.info.aliases.size());
        for (const String& alias : row.info.aliases) {
            aliases.push_back(toStdString(alias));
        }
        appendUsageBlock(text, commandUsageText(row.info.name, row.info.parameter_sets));
        text += "  flags: " + joinOrNone(flagNames(row.flags)) + "; aliases: " + joinOrNone(aliases) + "\n";
        text += "  requirements: " + requirementsText(row.info.requirements) + "\n";
        text += "  availability: " + availabilityText(row.availability) + "\n\n";
    }
    if (rows.empty()) {
        text += "(no commands registered)\n";
    }
    return String::fromUtf8(text);
}

String cliCommandListJson(const CliListingContext& context, std::span<const CliCommandRow> rows)
{
    QJsonObject root = commandListingRoot(context);

    QJsonArray commands;
    for (const CliCommandRow& row : rows) {
        QJsonObject command;
        command.insert(QStringLiteral("name"), toQString(row.info.name));
        command.insert(QStringLiteral("group"), toQString(row.info.group));
        command.insert(QStringLiteral("description"), toQString(row.info.description));
        command.insert(QStringLiteral("owner"), toQString(row.info.owner));
        command.insert(QStringLiteral("enabled"), row.info.enabled);

        QJsonArray aliases;
        for (const String& alias : row.info.aliases) {
            aliases.append(toQString(alias));
        }
        command.insert(QStringLiteral("aliases"), aliases);

        QJsonArray flags;
        for (const std::string& flag : flagNames(row.flags)) {
            flags.append(QString::fromStdString(flag));
        }
        command.insert(QStringLiteral("flags"), flags);

        command.insert(QStringLiteral("usage"), toQString(commandUsageText(row.info.name, row.info.parameter_sets)));
        command.insert(QStringLiteral("parameter_sets"), parameterSetsJson(row.info.parameter_sets));
        command.insert(QStringLiteral("outputs"), outputsJson(row.info.outputs));

        QJsonObject requirements;
        requirements.insert(QStringLiteral("needs_document"), row.info.requirements.needs_document);
        requirements.insert(QStringLiteral("needs_view"), row.info.requirements.needs_view);
        requirements.insert(QStringLiteral("interactive"), row.info.requirements.interactive);

        QJsonArray document_types;
        for (const String& type : row.info.requirements.document_types) {
            document_types.append(toQString(type));
        }
        requirements.insert(QStringLiteral("document_types"), document_types);

        requirements.insert(QStringLiteral("host_capabilities"),
                            capabilitiesJson(row.info.requirements.host_capabilities));
        command.insert(QStringLiteral("requirements"), requirements);

        QJsonObject availability;
        availability.insert(QStringLiteral("available"), row.availability.isAvailable());
        availability.insert(QStringLiteral("reason"), QString::fromStdString(reasonName(row.availability.reason)));
        availability.insert(QStringLiteral("detail"), toQString(row.availability.detail));
        command.insert(QStringLiteral("availability"), availability);

        commands.append(command);
    }
    root.insert(QStringLiteral("commands"), commands);
    return fromQByteArray(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

String cliResultText(const CommandResult& result)
{
    std::string text;
    if (!result.message().empty()) {
        text += toStdString(result.message());
        text += '\n';
    }
    else if (result.status() != CommandStatus::Success) {
        switch (result.status()) {
        case CommandStatus::NotApplicable: text += "the command does not apply here\n"; break;
        case CommandStatus::Cancelled: text += "the command was cancelled\n"; break;
        case CommandStatus::InvalidArguments: text += "the command line does not match the command's parameters\n"; break;
        case CommandStatus::Failed:
        case CommandStatus::Success: text += "the command failed\n"; break;
        }
    }

    // The declared outputs follow the message: they are the part of the result a caller asked for by name, and the
    // canonical spelling is what a recorded invocation and the future JSON document carry too. A sequence (a declared
    // record or list) has no token spelling and therefore no line of its own: its human form is the command's own
    // presentation (a table, whose columns and wording belong to the subject), and the ONE generic rendering of it is
    // the JSON document.
    for (const std::pair<String, CommandValue>& entry : result.outputs()) {
        if (entry.second.kind() == CommandValue::Kind::List) {
            continue;
        }
        text += toStdString(entry.first);
        text += ": ";
        text += toStdString(entry.second.toString());
        text += '\n';
    }
    return String::fromUtf8(text);
}

String cliResultJson(const CommandResult& result, std::span<const CommandOutput> declared)
{
    QJsonObject root;
    root.insert(QStringLiteral("schema"), 1);
    root.insert(QStringLiteral("status"), QString::fromStdString(statusName(result.status())));
    root.insert(QStringLiteral("message"), toQString(result.message()));

    // The declaration is the contract: walk IT, not the produced list, so the order is canonical and each value is
    // read with the kind the declaration states. Dispatch has already refused a produced value the table does not
    // declare, so the missing case here is a framework invariant, not a caller-visible possibility.
    const auto produced = result.outputs();
    QJsonArray outputs;
    for (const CommandOutput& output : declared) {
        const auto entry = std::find_if(produced.begin(), produced.end(), [&output](const std::pair<String, CommandValue>& candidate) {
            return candidate.first == output.name;
        });
        if (entry == produced.end()) {
            continue;
        }
        QJsonObject object;
        object.insert(QStringLiteral("name"), toQString(output.name));
        object.insert(QStringLiteral("kind"), QString::fromStdString(outputKindName(output.shape)));
        object.insert(QStringLiteral("value"), shapeValueJson(entry->second, output.shape));
        outputs.append(object);
    }
    root.insert(QStringLiteral("outputs"), outputs);
    return fromQByteArray(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

void cliPrintResultJson(const CommandResult& result, std::span<const CommandOutput> declared)
{
    // stdout for every status: the document IS the answer, and the process exit code carries the outcome.
    std::cout << cliResultJson(result, declared).as_std_str() << '\n';
    std::cout.flush();
}

void cliPrintResult(const CommandResult& result)
{
    const String text = cliResultText(result);
    if (text.empty()) {
        return;
    }

    // The stream follows the status exactly as the message always did: a result the shell can consume goes to stdout,
    // a result that explains why the work did not happen goes to stderr.
    std::ostream& stream = result.status() == CommandStatus::Success ? std::cout : std::cerr;
    stream << text.as_std_str();
    stream.flush();
}

VN_APPFW_NS_END
