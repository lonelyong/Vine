#include <gtest/gtest.h>

#include <string>
#include <vector>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/PluginManager.hpp>

#include "cli/CliOutput.hpp"

#include "CommandResultText.hpp"
#include "JsonCommandOutputFormatter.hpp"

namespace
{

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
using vn::appfw::CommandRequirements;
using vn::appfw::CommandResult;
using vn::appfw::CommandShape;
using vn::appfw::CommandStatus;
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

TEST(CliOutputTest, PluginTextNamesTheStateDomainScopeAndPath)
{
    const PluginEntry           entry = pluginEntry();
    const std::string           text  = vn::appfw::cliPluginListText(context(), std::span<const PluginEntry>(&entry, 1)).as_std_str();
    EXPECT_NE(text.find("app_shell"), std::string::npos);
    EXPECT_NE(text.find("1.2.3"), std::string::npos);
    EXPECT_NE(text.find("shared"), std::string::npos);
    EXPECT_NE(text.find("builtin"), std::string::npos);
    EXPECT_NE(text.find("loaded"), std::string::npos);
    EXPECT_NE(text.find("/opt/vine/plugins/vine/app_shell.so"), std::string::npos);
    EXPECT_NE(text.find("vntest"), std::string::npos);
}

TEST(CliOutputTest, PluginJsonCarriesEveryListingFact)
{
    const PluginEntry entry = pluginEntry();
    const QJsonObject root  = parseObject(vn::appfw::cliPluginListJson(context(), std::span<const PluginEntry>(&entry, 1)));

    EXPECT_EQ(root.value("product").toString(), QStringLiteral("Vine Test CLI"));
    EXPECT_EQ(root.value("product_id").toString(), QString::fromUtf8(VN_TEST_PRODUCT_ID));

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

TEST(CliOutputTest, BlockedAndShadowedPluginRowsNameTheirReason)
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
    const std::string text = vn::appfw::cliPluginListText(context(), entries).as_std_str();

    EXPECT_NE(text.find("blocked by: app_shell"), std::string::npos);
    EXPECT_NE(text.find("shadowed by: /opt/vine/plugins/vine/app_shell.so"), std::string::npos);
}

TEST(CliOutputTest, CommandTextShowsRequirementsAndTheRefusalReason)
{
    CommandInfo info;
    info.name        = u8"show_commands";
    info.description = u8"Show the command manager window";
    info.owner       = u8"app_shell";
    info.requirements.host_capabilities = HostCapability::Widgets;
    info.requirements.needs_document    = true;

    CliCommandRow row;
    row.info         = info;
    row.flags        = CommandFlags::NeedsDocument;
    row.availability = CommandAvailability{ CommandAvailabilityReason::MissingHostCapability, String(u8"This command needs a graphical host.") };

    const CliCommandRow rows[]{ row };
    const std::string   text = vn::appfw::cliCommandListText(context(), rows).as_std_str();

    EXPECT_NE(text.find("show_commands"), std::string::npos);
    EXPECT_NE(text.find("requirements:"), std::string::npos);
    EXPECT_NE(text.find("host: widgets"), std::string::npos);
    EXPECT_NE(text.find("availability: no (missing-host-capability"), std::string::npos);
}

TEST(CliOutputTest, CommandJsonCarriesRequirementsAndAvailability)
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
    set.is_default  = true;
    set.parameters  = { length, unit };
    info.parameter_sets = { set };
    info.outputs         = { CommandOutput{ String(u8"count"), CommandShape::leaf(CommandParameterKind::Integer) } };

    CliCommandRow row;
    row.info         = info;
    row.flags        = CommandFlags::NeedsView;
    row.availability = CommandAvailability{ CommandAvailabilityReason::NeedsDocument, String(u8"This command needs an open document.") };

    const CliCommandRow rows[]{ row };
    const QJsonObject   root = parseObject(vn::appfw::cliCommandListJson(context(), rows));

    const QJsonArray commands = root.value("commands").toArray();
    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(root.value("schema").toInt(), 1);

    const QJsonObject command = commands.at(0).toObject();
    EXPECT_EQ(command.value("name").toString(), QStringLiteral("open_model"));
    EXPECT_EQ(command.value("owner").toString(), QStringLiteral("meshstudio"));
    EXPECT_EQ(command.value("flags").toArray().size(), 1);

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

TEST(CliOutputTest, ResultJsonUsesTheDeclaredKindsAndOrder)
{
    CommandResult result{ CommandStatus::Success };
    result.setOutput(u8"count", vn::appfw::CommandValue(7));
    result.setOutput(u8"at", vn::appfw::CommandValue(vn::math::Point3d(1.0, 2.0, 3.0)));

    // `note` is declared but not produced: an output is never required. The order follows the DECLARATION, and the
    // kind decides the JSON type, never the value's storage.
    const CommandOutput declared[]{ { String(u8"count"), CommandShape::leaf(CommandParameterKind::Integer) },
                                    { String(u8"at"), CommandShape::leaf(CommandParameterKind::Point3d) },
                                    { String(u8"note"), CommandShape::leaf(CommandParameterKind::String) } };

    const QJsonObject root = parseObject(vn::appfw::JsonCommandOutputFormatter{}.format(result, declared));
    EXPECT_EQ(root.value("schema").toInt(), 1);
    EXPECT_EQ(root.value("status").toString(), QStringLiteral("success"));

    const QJsonArray outputs = root.value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 2);
    EXPECT_EQ(outputs.at(0).toObject().value("name").toString(), QStringLiteral("count"));
    EXPECT_EQ(outputs.at(0).toObject().value("kind").toString(), QStringLiteral("integer"));
    EXPECT_EQ(outputs.at(0).toObject().value("value").toInt(), 7);

    const QJsonObject point = outputs.at(1).toObject().value("value").toObject();
    EXPECT_DOUBLE_EQ(point.value("x").toDouble(), 1.0);
    EXPECT_DOUBLE_EQ(point.value("z").toDouble(), 3.0);
}

TEST(CliOutputTest, ResultJsonRendersAListOfRecordsByTheirDeclaration)
{
    CommandResult result{ CommandStatus::Success };
    result.setOutput(u8"rows",
                     vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                         vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{ vn::appfw::CommandValue(u8"app_shell"),
                                                                                     vn::appfw::CommandValue(3) }),
                         vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{ vn::appfw::CommandValue(u8"demo"),
                                                                                     vn::appfw::CommandValue(1) }),
                     }));

    const CommandOutput declared[]{
        { String(u8"rows"), CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String },
                                                                      { u8"count", CommandParameterKind::Integer } })) }
    };

    // The DECLARATION decides the rendering: a list is an array, a record an object keyed by its field names, so the
    // value needs no tag of its own.
    const QJsonObject root    = parseObject(vn::appfw::JsonCommandOutputFormatter{}.format(result, declared));
    const QJsonArray  outputs = root.value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject rows_output = outputs.at(0).toObject();
    EXPECT_EQ(rows_output.value("name").toString(), QStringLiteral("rows"));
    EXPECT_EQ(rows_output.value("kind").toString(), QStringLiteral("list"));

    const QJsonArray rows = rows_output.value("value").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("name").toString(), QStringLiteral("app_shell"));
    EXPECT_EQ(rows.at(0).toObject().value("count").toInt(), 3);
    EXPECT_EQ(rows.at(1).toObject().value("count").toInt(), 1);
}

TEST(CliOutputTest, ResultTextRendersADeclaredRecordAsItsFields)
{
    CommandResult result;
    result.setOutput(u8"document", vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                      vn::appfw::CommandValue(1), vn::appfw::CommandValue(u8"Test document"),
                                      vn::appfw::CommandValue(1) }));

    const CommandOutput declared[]{
        { String(u8"document"), CommandShape::record({ { u8"number", CommandParameterKind::Integer },
                                                       { u8"title", CommandParameterKind::String },
                                                       { u8"current", CommandParameterKind::Integer } }) }
    };

    // A record is the fields of ONE item: the declaration names them, so the host need not invent a header for a
    // single row - it prints the fields it was given.
    EXPECT_EQ(vn::appfw::commandResultText(result, declared).as_std_str(),
              "document:\n  number: 1\n  title: Test document\n  current: 1\n");
}

TEST(CliOutputTest, ResultTextRendersAListOfRecordsAsATable)
{
    CommandResult result;
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                   vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                       vn::appfw::CommandValue(u8"app_shell"), vn::appfw::CommandValue(u8"loaded") }),
                                   vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                       vn::appfw::CommandValue(u8"demo"), vn::appfw::CommandValue(u8"discovered") }),
                               }));

    const CommandOutput declared[]{
        { String(u8"rows"), CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String },
                                                                      { u8"state", CommandParameterKind::String } })) }
    };

    // The headers are the DECLARED field names, and the columns are as wide as their content: one table for every
    // list of records, whatever the subject. The output's name is not a heading - the table titles itself.
    EXPECT_EQ(vn::appfw::commandResultText(result, declared).as_std_str(),
              "NAME       STATE\napp_shell  loaded\ndemo       discovered\n");
}

TEST(CliOutputTest, ResultTextAlignsByDisplayWidthNotByBytes)
{
    CommandResult result;
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                   vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                       vn::appfw::CommandValue(u8"app"), vn::appfw::CommandValue(u8"loaded") }),
                                   vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                       vn::appfw::CommandValue(u8"演示"), vn::appfw::CommandValue(u8"loaded") }),
                               }));

    const CommandOutput declared[]{
        { String(u8"rows"), CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String },
                                                                      { u8"state", CommandParameterKind::String } })) }
    };

    // "演示" is two display columns per character, so the STATE column starts at the same place on both rows; a byte
    // count would push the Chinese row one column right.
    EXPECT_EQ(vn::appfw::commandResultText(result, declared).as_std_str(),
              "NAME  STATE\napp   loaded\n演示  loaded\n");
}

TEST(CliOutputTest, ResultTextMovesALongCellUnderItsOwnRow)
{
    const String description(u8"A paragraph that would make the table as wide as the whole console window.");

    CommandResult result;
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                   vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{
                                       vn::appfw::CommandValue(u8"app_shell"), vn::appfw::CommandValue(description) }),
                               }));

    const CommandOutput declared[]{
        { String(u8"rows"), CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String },
                                                                      { u8"description", CommandParameterKind::String } })) }
    };

    // A value too wide for a column leaves it and is printed under its row: the short facts stay in a table, and the
    // paragraph stays readable.
    EXPECT_EQ(vn::appfw::commandResultText(result, declared).as_std_str(),
              std::string("NAME\napp_shell\n  description: ") + description.as_std_str() + "\n");
}

TEST(CliOutputTest, ResultTextRendersAnEmptyListAsNothing)
{
    CommandResult result;
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{}));

    const CommandOutput declared[]{
        { String(u8"rows"), CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String } })) }
    };

    // "None" is a WORD the command says in `message`; a header with no rows would be a table of nothing.
    EXPECT_TRUE(vn::appfw::commandResultText(result, declared).empty());
}

TEST(CliOutputTest, CommandJsonStatesAShapedOutput)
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

TEST(CliOutputTest, EmptyListingsSaySo)
{
    EXPECT_NE(vn::appfw::cliPluginListText(context(), {}).as_std_str().find("no plugins"), std::string::npos);
    EXPECT_NE(vn::appfw::cliCommandListText(context(), {}).as_std_str().find("no commands"), std::string::npos);
}

TEST(CliOutputTest, ResultTextPrintsTheMessageAndDeclaredOutputs)
{
    vn::appfw::CommandResult result;
    // Produced in one order, declared in another: the DECLARATION is canonical, so the text and the JSON document can
    // never disagree about which output comes first.
    result.setOutput(u8"at", vn::appfw::CommandValue(vn::math::Point3d(1.0, 2.0, 3.0)));
    result.setOutput(u8"label", vn::appfw::CommandValue(u8"seven"));
    result.setOutput(u8"count", vn::appfw::CommandValue(7));

    const CommandOutput declared[]{ { String(u8"count"), CommandShape::leaf(CommandParameterKind::Integer) },
                                    { String(u8"label"), CommandShape::leaf(CommandParameterKind::String) },
                                    { String(u8"at"), CommandShape::leaf(CommandParameterKind::Point3d) } };

    EXPECT_EQ(vn::appfw::cliResultText(result, declared).as_std_str(), "count: 7\nlabel: seven\nat: 1,2,3\n")
        << "declared outputs follow the message, in declaration order, in canonical spelling";
}

TEST(CliOutputTest, ResultTextFallsBackToTheStatusAndKeepsPartialOutputs)
{
    // A cancelled run that got partway is exactly the TestNestedChildCommand shape: the values it did produce are the
    // result's, so the human rendering must not drop them.
    vn::appfw::CommandResult result{ vn::appfw::CommandStatus::Cancelled };
    result.setOutput(u8"steps_completed", vn::appfw::CommandValue(3));

    const CommandOutput declared[]{ { String(u8"steps_completed"), CommandShape::leaf(CommandParameterKind::Integer) } };

    EXPECT_EQ(vn::appfw::cliResultText(result, declared).as_std_str(), "the command was cancelled\nsteps_completed: 3\n");
}

TEST(CliOutputTest, ASuccessfulResultWithNothingToSayRendersNothing)
{
    EXPECT_TRUE(vn::appfw::cliResultText(vn::appfw::CommandResult{}, {}).empty())
        << "a silent success must stay silent, exactly as before declared outputs existed";

    // The shared renderer knows no status sentence at all: that frame belongs to the host, which is why the panel can
    // answer a failure in the user's language while a script reads the CLI's English.
    EXPECT_TRUE(vn::appfw::commandResultText(vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed), {}).empty());
}
