#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/PluginManager.hpp>

#include "cli/CliListing.hpp"
#include "TextTable.hpp"

namespace
{

/// The width these cases pin: the renderer's documented fallback (the host states its own in a real run).
constexpr std::size_t kTextColumns = vn::appfw::detail::kDefaultTextColumns;

using vn::String;
using vn::appfw::CliCommandRow;
using vn::appfw::CliListingContext;
using vn::appfw::CommandAvailability;
using vn::appfw::CommandAvailabilityReason;
using vn::appfw::CommandFlags;
using vn::appfw::CommandInfo;
using vn::appfw::CommandOutput;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandShape;
using vn::appfw::HostCapability;
using vn::appfw::HostKind;
using vn::appfw::PluginDomain;
using vn::appfw::PluginEntry;
using vn::appfw::PluginScope;
using vn::appfw::PluginState;

/**
 * @brief Builds one plugin row with every fact the listing reports.
 */
PluginEntry pluginEntry()
{
    PluginEntry entry;
    entry.info.name         = u8"app_shell";
    entry.info.display_name = u8"Shell";
    entry.info.version      = u8"1.2.3";
    entry.info.vendor       = u8"Vine";
    entry.info.dependencies = { String(u8"core_services") };
    entry.path              = std::filesystem::path("/opt/vine/plugins/vine/app_shell.so");
    entry.scope             = PluginScope::BuiltIn;
    entry.domain            = PluginDomain::Shared;
    entry.state             = PluginState::Loaded;
    entry.framework_version = u8"1.0.0";
    return entry;
}

/**
 * @brief Builds the listing context both formats print.
 */
CliListingContext context()
{
    CliListingContext value;
    value.product                  = u8"Vine Test CLI";
    value.product_id               = String::fromUtf8(VN_TEST_PRODUCT_ID);
    value.host_kind                = HostKind::Console;
    value.capabilities             = HostCapability::None;
    value.plugin_directory         = std::filesystem::path("/opt/vine/plugins/vine");
    value.product_plugin_directory = std::filesystem::path("/opt/vine/plugins/vine/vntest");
    return value;
}

/**
 * @brief Parses a listing document; fails the current test when it is not one JSON object.
 */
QJsonObject parseObject(const String& json)
{
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(json.as_std_str()));
    EXPECT_TRUE(document.isObject());
    return document.object();
}

} // namespace

TEST(CliListingTest, PluginTextNamesTheStateDomainScopeAndPath)
{
    const PluginEntry entry = pluginEntry();
    const std::string text =
        vn::appfw::cliPluginListText(context(), std::span<const PluginEntry>(&entry, 1), kTextColumns).as_std_str();
    EXPECT_NE(text.find("app_shell"), std::string::npos);
    EXPECT_NE(text.find("1.2.3"), std::string::npos);
    EXPECT_NE(text.find("shared"), std::string::npos);
    EXPECT_NE(text.find("builtin"), std::string::npos);
    EXPECT_NE(text.find("loaded"), std::string::npos);
    EXPECT_NE(text.find("/opt/vine/plugins/vine/app_shell.so"), std::string::npos);
    EXPECT_NE(text.find("vntest"), std::string::npos);
}

TEST(CliListingTest, PluginTextStacksWhatDoesNotFitTheTerminal)
{
    const PluginEntry entry = pluginEntry();
    const std::string text =
        vn::appfw::cliPluginListText(context(), std::span<const PluginEntry>(&entry, 1), 24).as_std_str();

    // 24 columns: the name is the row's identity and keeps its column, the version still fits, and every later fact
    // moves under the row instead of widening it.
    EXPECT_NE(text.find("NAME       VERSION\n"), std::string::npos) << text;
    EXPECT_NE(text.find("app_shell  1.2.3\n"), std::string::npos) << text;
    EXPECT_NE(text.find("  domain: shared\n"), std::string::npos) << text;
    EXPECT_NE(text.find("  scope: builtin\n"), std::string::npos) << text;
    EXPECT_NE(text.find("  state: loaded\n"), std::string::npos) << text;
    EXPECT_NE(text.find("  path: /opt/vine/plugins/vine/app_shell.so\n"), std::string::npos) << text;
}

TEST(CliListingTest, PluginJsonCarriesEveryListingFact)
{
    const PluginEntry entry = pluginEntry();
    const QJsonObject root  = parseObject(vn::appfw::cliPluginListJson(context(), std::span<const PluginEntry>(&entry, 1)));

    EXPECT_EQ(root.value("product").toString(), QStringLiteral("Vine Test CLI"));
    EXPECT_EQ(root.value("product_id").toString(), QString::fromUtf8(VN_TEST_PRODUCT_ID));
    EXPECT_EQ(root.value("schema").toInt(), 1) << "the plugin listing versions its own shape";

    const QJsonArray plugins = root.value("plugins").toArray();
    ASSERT_EQ(plugins.size(), 1);
    const QJsonObject row = plugins.at(0).toObject();
    EXPECT_EQ(row.value("name").toString(), QStringLiteral("app_shell"));
    EXPECT_EQ(row.value("version").toString(), QStringLiteral("1.2.3"));
    EXPECT_EQ(row.value("domain").toString(), QStringLiteral("shared"));
    EXPECT_EQ(row.value("scope").toString(), QStringLiteral("builtin"));
    EXPECT_EQ(row.value("state").toString(), QStringLiteral("loaded"));
    EXPECT_EQ(row.value("path").toString(), QStringLiteral("/opt/vine/plugins/vine/app_shell.so"));
    EXPECT_EQ(row.value("dependencies").toArray().size(), 1);
}

TEST(CliListingTest, BlockedAndShadowedPluginRowsNameTheirReason)
{
    PluginEntry blocked = pluginEntry();
    blocked.info.name   = u8"dependent";
    blocked.state       = PluginState::BlockedByDependency;
    blocked.blocked_by  = u8"app_shell";

    PluginEntry shadowed = pluginEntry();
    shadowed.info.name   = u8"copy";
    shadowed.state       = PluginState::Shadowed;
    shadowed.shadowed_by = u8"/opt/vine/plugins/vine/app_shell.so";

    const PluginEntry entries[]{ blocked, shadowed };
    const std::string text = vn::appfw::cliPluginListText(context(), entries, kTextColumns).as_std_str();

    EXPECT_NE(text.find("blocked by: app_shell"), std::string::npos);
    EXPECT_NE(text.find("shadowed by: /opt/vine/plugins/vine/app_shell.so"), std::string::npos);
}

TEST(CliListingTest, CommandTextShowsTheExecutionFlagsAndTheRefusalReason)
{
    CommandInfo info;
    info.name        = u8"show_commands";
    info.description = u8"Show the command manager window";
    info.owner       = u8"app_shell";
    info.requirements.host_capabilities = HostCapability::Widgets;
    info.requirements.needs_document    = true;

    CliCommandRow row;
    row.info         = info;
    row.flags        = CommandFlags::LongRunning;
    row.availability = CommandAvailability{ CommandAvailabilityReason::MissingHostCapability, String(u8"This command needs a graphical host.") };

    const CliCommandRow rows[]{ row };
    const std::string   text = vn::appfw::cliCommandListText(context(), rows).as_std_str();

    EXPECT_NE(text.find("show_commands"), std::string::npos);
    EXPECT_NE(text.find("flags: long-running;"), std::string::npos)
        << "the flags line states the execution characteristics";
    EXPECT_NE(text.find("requirements:"), std::string::npos);
    EXPECT_NE(text.find("host: widgets"), std::string::npos);
    EXPECT_NE(text.find("availability: no (missing-host-capability"), std::string::npos);
    EXPECT_EQ(text.find("needs-document"), std::string::npos)
        << "a target requirement is stated once, by the requirements line";
}

TEST(CliListingTest, CommandJsonCarriesRequirementsAndAvailability)
{
    CommandInfo info;
    info.name                           = u8"open_model";
    info.group                          = u8"Model";
    info.owner                          = u8"meshstudio";
    info.aliases                        = { String(u8"om") };
    info.requirements.document_types    = { String(u8"model") };
    info.requirements.needs_view        = true;
    info.requirements.host_capabilities = HostCapability::Widgets;

    CommandParameter length;
    length.name        = u8"length";
    length.kind        = CommandParameterKind::Integer;
    length.position    = 0;
    length.required    = true;
    length.description = u8"Box length";

    CommandParameter unit;
    unit.name          = u8"unit";
    unit.kind          = CommandParameterKind::Choice;
    unit.choices       = { String(u8"mm"), String(u8"cm") };
    unit.default_value = vn::appfw::CommandValue(String(u8"mm"));

    CommandParameterSet set;
    set.is_default      = true;
    set.parameters      = { length, unit };
    info.parameter_sets = { set };
    info.outputs        = { CommandOutput{ String(u8"count"), CommandShape::leaf(CommandParameterKind::Integer) } };

    CliCommandRow row;
    row.info         = info;
    row.flags        = CommandFlags::Undoable | CommandFlags::Exclusive;
    row.availability = CommandAvailability{ CommandAvailabilityReason::NeedsDocument, String(u8"This command needs an open document.") };

    const CliCommandRow rows[]{ row };
    const QJsonObject   root = parseObject(vn::appfw::cliCommandListJson(context(), rows));

    const QJsonArray commands = root.value("commands").toArray();
    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(root.value("schema").toInt(), 1);

    const QJsonObject command = commands.at(0).toObject();
    EXPECT_EQ(command.value("name").toString(), QStringLiteral("open_model"));
    EXPECT_EQ(command.value("owner").toString(), QStringLiteral("meshstudio"));

    // The flags array is the EXECUTION characteristics; `needs-view` travels in `requirements`, stated once.
    const QJsonArray flags = command.value("flags").toArray();
    ASSERT_EQ(flags.size(), 2);
    EXPECT_EQ(flags.at(0).toString(), QStringLiteral("undoable"));
    EXPECT_EQ(flags.at(1).toString(), QStringLiteral("exclusive"));

    // The declaration is the machine schema: a consumer reads kinds, positions, defaults and choices here rather
    // than parsing the human usage line.
    const QJsonArray sets = command.value("parameter_sets").toArray();
    ASSERT_EQ(sets.size(), 1);
    const QJsonArray parameters = sets.at(0).toObject().value("parameters").toArray();
    ASSERT_EQ(parameters.size(), 2);
    EXPECT_EQ(parameters.at(0).toObject().value("kind").toString(), QStringLiteral("integer"));
    EXPECT_TRUE(parameters.at(0).toObject().value("required").toBool());
    EXPECT_EQ(parameters.at(1).toObject().value("kind").toString(), QStringLiteral("choice"));
    EXPECT_EQ(parameters.at(1).toObject().value("default").toString(), QStringLiteral("mm"));
    EXPECT_EQ(parameters.at(1).toObject().value("choices").toArray().size(), 2);

    const QJsonArray outputs = command.value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    EXPECT_EQ(outputs.at(0).toObject().value("name").toString(), QStringLiteral("count"));
    EXPECT_EQ(outputs.at(0).toObject().value("kind").toString(), QStringLiteral("integer"));

    const QJsonObject requirements = command.value("requirements").toObject();
    EXPECT_EQ(requirements.value("document_types").toArray().size(), 1);
    EXPECT_TRUE(requirements.value("needs_view").toBool());
    EXPECT_EQ(requirements.value("host_capabilities").toArray().at(0).toString(), QStringLiteral("widgets"));

    const QJsonObject availability = command.value("availability").toObject();
    EXPECT_FALSE(availability.value("available").toBool());
    EXPECT_EQ(availability.value("reason").toString(), QStringLiteral("needs-document"));
}

TEST(CliListingTest, CommandJsonStatesAShapedOutput)
{
    CommandInfo info;
    info.name    = u8"list_plugins";
    info.outputs = { CommandOutput{ String(u8"rows"),
                                    CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String },
                                                                              { u8"state", CommandParameterKind::String } })) } };

    const CliCommandRow rows[]{ CliCommandRow{ info } };
    const QJsonObject   root = parseObject(vn::appfw::cliCommandListJson(context(), rows));

    const QJsonArray outputs = root.value("commands").toArray().at(0).toObject().value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject output = outputs.at(0).toObject();
    EXPECT_EQ(output.value("name").toString(), QStringLiteral("rows"));
    EXPECT_EQ(output.value("kind").toString(), QStringLiteral("list"));

    const QJsonObject element = output.value("element").toObject();
    EXPECT_EQ(element.value("kind").toString(), QStringLiteral("record"));
    const QJsonArray fields = element.value("fields").toArray();
    ASSERT_EQ(fields.size(), 2);
    EXPECT_EQ(fields.at(0).toObject().value("name").toString(), QStringLiteral("name"));
    EXPECT_EQ(fields.at(0).toObject().value("kind").toString(), QStringLiteral("string"));
    EXPECT_EQ(fields.at(1).toObject().value("name").toString(), QStringLiteral("state"));
}

TEST(CliListingTest, EmptyListingsSaySo)
{
    EXPECT_NE(vn::appfw::cliPluginListText(context(), {}, kTextColumns).as_std_str().find("no plugins"), std::string::npos);
    EXPECT_NE(vn::appfw::cliCommandListText(context(), {}).as_std_str().find("no commands"), std::string::npos);
}
