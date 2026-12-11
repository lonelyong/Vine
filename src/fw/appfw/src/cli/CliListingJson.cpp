#include "CliListing.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <vine/appfw/CommandDocumentVocabulary.hpp>

#include "CliListingFacts.hpp"
#include "CommandGrammar.hpp"
#include "CommandJsonValue.hpp"

VN_APPFW_NS_BEGIN

namespace
{

// The tokens a consumer reads come from the SDK vocabulary (CommandDocumentVocabulary.hpp); the Qt rendering of a
// value or a shape is the private mechanism in CommandJsonValue.hpp; the spelling of a listing fact is
// CliListingFacts.hpp's. This file owns the DOCUMENT: which node, in which order, under which key.

using detail::fromQByteArray;
using detail::shapeDeclarationJson;
using detail::toQString;
using detail::valueJson;

/// The plugin listing's own schema number: it versions THIS document, not the command vocabulary.
constexpr std::uint32_t kPluginListingSchema = 1;

/**
 * @brief Returns the capability spellings as a JSON array.
 */
QJsonArray capabilitiesJson(HostCapability capabilities)
{
    QJsonArray array;
    for (const std::string& name : detail::capabilityNames(capabilities)) {
        array.append(QString::fromStdString(name));
    }
    return array;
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
    object.insert(QStringLiteral("kind"), toQString(commandParameterKindToken(parameter.kind)));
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
 * @brief Renders the declared outputs as `{name, kind}` rows; a shaped output adds its field table or element.
 */
QJsonArray outputsJson(std::span<const CommandOutput> outputs)
{
    QJsonArray array;
    for (const CommandOutput& output : outputs) {
        QJsonObject object = shapeDeclarationJson(output.shape);
        object.insert(QStringLiteral("name"), toQString(output.name));
        array.append(object);
    }
    return array;
}

/**
 * @brief Builds the facts both listings print in their document root.
 */
QJsonObject listingRoot(const CliListingContext& context)
{
    QJsonObject root;
    root.insert(QStringLiteral("product"), toQString(context.product));
    root.insert(QStringLiteral("product_id"), toQString(context.product_id));

    QJsonObject host;
    host.insert(QStringLiteral("kind"), QString::fromStdString(detail::hostKindName(context.host_kind)));
    host.insert(QStringLiteral("capabilities"), capabilitiesJson(context.capabilities));
    root.insert(QStringLiteral("host"), host);
    return root;
}

/**
 * @brief Builds the plugin-listing document without the rows.
 */
QJsonObject pluginListingRoot(const CliListingContext& context)
{
    QJsonObject root = listingRoot(context);
    root.insert(QStringLiteral("schema"), static_cast<int>(kPluginListingSchema));

    if (!context.plugin_directory.empty()) {
        root.insert(QStringLiteral("plugin_directory"), QString::fromStdString(detail::pathText(context.plugin_directory)));
    }
    if (!context.product_plugin_directory.empty()) {
        root.insert(QStringLiteral("product_plugin_directory"),
                    QString::fromStdString(detail::pathText(context.product_plugin_directory)));
    }
    return root;
}

/**
 * @brief Builds the command-listing document without the rows.
 */
QJsonObject commandListingRoot(const CliListingContext& context)
{
    QJsonObject root = listingRoot(context);
    root.insert(QStringLiteral("schema"), static_cast<int>(kCommandDocumentSchema));
    return root;
}

} // namespace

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
        row.insert(QStringLiteral("domain"), QString::fromStdString(detail::pluginDomainName(entry.domain)));
        row.insert(QStringLiteral("product_id"), toQString(entry.product_id));
        row.insert(QStringLiteral("scope"), QString::fromStdString(detail::pluginScopeName(entry.scope)));
        row.insert(QStringLiteral("state"), toQString(pluginStateName(entry.state)));
        row.insert(QStringLiteral("blocked_by"), toQString(entry.blocked_by));
        row.insert(QStringLiteral("shadowed_by"), toQString(entry.shadowed_by));
        row.insert(QStringLiteral("detail"), toQString(entry.detail));
        row.insert(QStringLiteral("framework_version"), toQString(entry.framework_version));
        row.insert(QStringLiteral("path"), QString::fromStdString(detail::pathText(entry.path)));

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
        for (const std::string& flag : detail::commandFlagNames(row.flags)) {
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
        availability.insert(QStringLiteral("reason"),
                            QString::fromStdString(detail::availabilityReasonName(row.availability.reason)));
        availability.insert(QStringLiteral("detail"), toQString(row.availability.detail));
        command.insert(QStringLiteral("availability"), availability);

        commands.append(command);
    }
    root.insert(QStringLiteral("commands"), commands);
    return fromQByteArray(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

VN_APPFW_NS_END
