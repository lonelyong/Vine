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

#include "cli/CliResult.hpp"

#include "CommandResultText.hpp"
#include "JsonCommandOutputSerializer.hpp"
#include "TextTable.hpp"

namespace
{

/// The width these cases pin: the renderer's documented fallback (the host states its own in a real run).
constexpr std::size_t kTextColumns = vn::appfw::detail::kDefaultTextColumns;

using vn::String;
using vn::appfw::CommandOutput;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandResult;
using vn::appfw::CommandShape;
using vn::appfw::CommandStatus;

/**
 * @brief Parses a result document; fails the current test when it is not one JSON object.
 */
QJsonObject parseObject(const String& json)
{
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(json.as_std_str()));
    EXPECT_TRUE(document.isObject());
    return document.object();
}

} // namespace

TEST(CliResultTest, BuiltInResultFormatDelegatesToTheJsonSerializer)
{
    EXPECT_TRUE(vn::appfw::cliResultFormatKnown(String(u8"json")));
    EXPECT_FALSE(vn::appfw::cliResultFormatKnown(String(u8"yaml")));
    EXPECT_EQ(vn::appfw::cliResultFormatNames(), String(u8"json"))
        << "the option table and serializer read one format vocabulary";

    CommandResult result{ CommandStatus::Success };
    result.setOutput(u8"value", vn::appfw::CommandValue(String(u8"ok")));
    const CommandOutput declared[]{ { String(u8"value"), CommandShape::leaf(CommandParameterKind::String) } };

    EXPECT_EQ(vn::appfw::cliSerializeResult(String(u8"json"), result, declared),
              vn::appfw::JsonCommandOutputSerializer{}.serialize(result, declared));
    EXPECT_TRUE(vn::appfw::cliSerializeResult(String(u8"yaml"), result, declared).empty());
}

TEST(CliResultTest, ResultJsonUsesTheDeclaredKindsAndOrder)
{
    CommandResult result{ CommandStatus::Success };
    result.setOutput(u8"count", vn::appfw::CommandValue(7));
    result.setOutput(u8"at", vn::appfw::CommandValue(vn::math::Point3d(1.0, 2.0, 3.0)));

    // `note` is declared but not produced: an output is never required. The order follows the DECLARATION, and the
    // kind decides the JSON type, never the value's storage.
    const CommandOutput declared[]{ { String(u8"count"), CommandShape::leaf(CommandParameterKind::Integer) },
                                    { String(u8"at"), CommandShape::leaf(CommandParameterKind::Point3d) },
                                    { String(u8"note"), CommandShape::leaf(CommandParameterKind::String) } };

    const QJsonObject root = parseObject(vn::appfw::JsonCommandOutputSerializer{}.serialize(result, declared));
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

TEST(CliResultTest, ResultJsonRendersAListOfRecordsByTheirDeclaration)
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
    const QJsonObject root    = parseObject(vn::appfw::JsonCommandOutputSerializer{}.serialize(result, declared));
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

TEST(CliResultTest, ResultTextRendersADeclaredRecordAsItsFields)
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
    EXPECT_EQ(vn::appfw::commandResultText(result, declared, kTextColumns).as_std_str(),
              "document:\n  number: 1\n  title: Test document\n  current: 1\n");
}

TEST(CliResultTest, ResultTextRendersAListOfRecordsAsATable)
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
    EXPECT_EQ(vn::appfw::commandResultText(result, declared, kTextColumns).as_std_str(),
              "NAME       STATE\napp_shell  loaded\ndemo       discovered\n");
}

TEST(CliResultTest, ResultTextAlignsByDisplayWidthNotByBytes)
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
    EXPECT_EQ(vn::appfw::commandResultText(result, declared, kTextColumns).as_std_str(),
              "NAME  STATE\napp   loaded\n演示  loaded\n");
}

TEST(CliResultTest, ResultTextMovesALongCellUnderItsOwnRow)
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
    EXPECT_EQ(vn::appfw::commandResultText(result, declared, kTextColumns).as_std_str(),
              std::string("NAME\napp_shell\n  description: ") + description.as_std_str() + "\n");
}

TEST(CliResultTest, ResultTextRendersAnEmptyListAsNothing)
{
    CommandResult result;
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{}));

    const CommandOutput declared[]{
        { String(u8"rows"), CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String } })) }
    };

    // "None" is a WORD the command says in `message`; a header with no rows would be a table of nothing.
    EXPECT_TRUE(vn::appfw::commandResultText(result, declared, kTextColumns).empty());
}

TEST(CliResultTest, ResultTextPrintsTheMessageAndDeclaredOutputs)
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

    EXPECT_EQ(vn::appfw::cliResultText(result, declared, kTextColumns).as_std_str(), "count: 7\nlabel: seven\nat: 1,2,3\n")
        << "declared outputs follow the message, in declaration order, in canonical spelling";
}

TEST(CliResultTest, ResultTextFallsBackToTheStatusAndKeepsPartialOutputs)
{
    // A cancelled run that got partway is exactly the TestNestedChildCommand shape: the values it did produce are the
    // result's, so the human rendering must not drop them.
    vn::appfw::CommandResult result{ vn::appfw::CommandStatus::Cancelled };
    result.setOutput(u8"steps_completed", vn::appfw::CommandValue(3));

    const CommandOutput declared[]{ { String(u8"steps_completed"), CommandShape::leaf(CommandParameterKind::Integer) } };

    EXPECT_EQ(vn::appfw::cliResultText(result, declared, kTextColumns).as_std_str(),
              "the command was cancelled\nsteps_completed: 3\n");
}

TEST(CliResultTest, ASuccessfulResultWithNothingToSayRendersNothing)
{
    EXPECT_TRUE(vn::appfw::cliResultText(vn::appfw::CommandResult{}, {}, kTextColumns).empty())
        << "a silent success must stay silent, exactly as before declared outputs existed";

    // The shared renderer knows no status sentence at all: that frame belongs to the host, which is why the panel can
    // answer a failure in the user's language while a script reads the CLI's English.
    EXPECT_TRUE(
        vn::appfw::commandResultText(vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed), {}, kTextColumns)
            .empty());
}
