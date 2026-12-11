#include <gtest/gtest.h>

#include <memory>
#include <span>
#include <utility>

#include <QStandardPaths>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/CommandOutputFormatter.hpp>

#include "JsonCommandOutputFormatter.hpp"

namespace
{

using vn::String;
namespace fw = vn::appfw;

/**
 * @brief A formatter a case registers: the answer states the format ran, so a lookup/render path is observable.
 */
class MarkerCommandOutputFormatter final : public fw::ICommandOutputFormatter {
    VN_OBJECT_META_DECL;

  public:
    String name() const override
    {
        return String(u8"marker");
    }

    String description() const override
    {
        return String(u8"a marker document, for tests");
    }

    String format(const fw::CommandResult& result, std::span<const fw::CommandOutput> declared) const override
    {
        static_cast<void>(declared);
        return String(u8"marker:") + result.message();
    }
};

VN_OBJECT_META_IMPL(MarkerCommandOutputFormatter, fw::ICommandOutputFormatter)

/**
 * @brief A format whose name is empty: registration must refuse it, because the name IS the registry key.
 */
class NamelessCommandOutputFormatter final : public fw::ICommandOutputFormatter {
    VN_OBJECT_META_DECL;

  public:
    String name() const override
    {
        return String{};
    }

    String description() const override
    {
        return String(u8"a format with no name");
    }

    String format(const fw::CommandResult&, std::span<const fw::CommandOutput>) const override
    {
        return String{};
    }
};

VN_OBJECT_META_IMPL(NamelessCommandOutputFormatter, fw::ICommandOutputFormatter)

/**
 * @brief Boots a host with no plugins: the manager's own vocabulary is what these cases judge.
 */
class CommandOutputFormatterTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        QStandardPaths::setTestModeEnabled(true);

        static char  arg0[] = "test_appfw";
        static char* argv[] = { arg0, nullptr };

        fw::AppConfig config;
        config.name               = u8"test_appfw_output_formatter";
        config.config_persistence = fw::ConfigPersistence::None;
        config.plugins.load       = false;

        app     = std::make_unique<fw::Application>(config, 1, argv);
        manager = app->commandManager();
        ASSERT_NE(manager, nullptr);
    }

    void TearDown() override
    {
        app.reset();
    }

    std::unique_ptr<fw::Application> app;
    fw::CommandManager*              manager = nullptr;
};

// The built-in document exists in every manager, including a run that loaded no plugin: `--json` cannot depend on a
// plugin being installed.
TEST_F(CommandOutputFormatterTest, TheJsonDocumentIsRegisteredByTheManagerItself)
{
    const fw::CommandOutputFormatterInfo* json = nullptr;
    for (const fw::CommandOutputFormatterInfo& row : manager->commandOutputFormatters()) {
        if (row.name == String(u8"json")) {
            json = &row;
        }
    }
    ASSERT_NE(json, nullptr);
    EXPECT_TRUE(json->owner.empty()) << "the built-in belongs to the framework, not to a plugin";
    EXPECT_FALSE(json->description.empty()) << "list_cmd_formats states what the document carries";

    const fw::ICommandOutputFormatter* formatter = manager->commandOutputFormatter(String(u8"json"));
    ASSERT_NE(formatter, nullptr);
    EXPECT_EQ(formatter->description(), json->description);
}

// The registry answers the same bytes the formatter does: `--format json` adds nothing and loses nothing.
TEST_F(CommandOutputFormatterTest, TheRegisteredDocumentRendersTheResultItIsGiven)
{
    fw::CommandResult result{ fw::CommandStatus::Success };
    result.setOutput(u8"count", fw::CommandValue(7));

    const fw::CommandOutput declared[]{ { String(u8"count"), fw::CommandShape::leaf(fw::CommandParameterKind::Integer) } };

    const fw::ICommandOutputFormatter* formatter = manager->commandOutputFormatter(String(u8"json"));
    ASSERT_NE(formatter, nullptr);
    const String first  = formatter->format(result, declared);
    const String second = formatter->format(result, declared);
    EXPECT_EQ(first, second) << "a format is pure: one result, one document";

    EXPECT_NE(first.as_std_str().find("\"schema\":1"), std::string::npos);
    EXPECT_NE(first.as_std_str().find("\"name\":\"count\""), std::string::npos);
    EXPECT_EQ(fw::JsonCommandOutputFormatter{}.format(result, declared), first)
        << "the registry lends out the one implementation that built the document";
}

// A registration row is data: name, owner and a description cached at registration.
TEST_F(CommandOutputFormatterTest, ARegisteredFormatIsListedWithItsOwnerAndDescription)
{
    ASSERT_TRUE(manager->registerCommandOutputFormatter(std::make_unique<MarkerCommandOutputFormatter>()));

    bool found = false;
    for (const fw::CommandOutputFormatterInfo& row : manager->commandOutputFormatters()) {
        if (row.name != String(u8"marker")) {
            continue;
        }
        found = true;
        EXPECT_TRUE(row.owner.empty()) << "the host registered it, so no plugin owns the row";
        EXPECT_EQ(row.description, String(u8"a marker document, for tests"));
    }
    EXPECT_TRUE(found) << "a registered format is listed";

    const fw::ICommandOutputFormatter* formatter = manager->commandOutputFormatter(String(u8"marker"));
    ASSERT_NE(formatter, nullptr);
    EXPECT_EQ(formatter->format(fw::CommandResult{ fw::CommandStatus::Success, String(u8"ok") }, {}),
              String(u8"marker:ok"));
}

// One format, one name: an empty name, a taken name and a null formatter are refused, and nothing changes.
TEST_F(CommandOutputFormatterTest, RegistrationRefusesAnEmptyTakenOrNullFormat)
{
    EXPECT_FALSE(manager->registerCommandOutputFormatter(std::make_unique<NamelessCommandOutputFormatter>()))
        << "the name IS the registry key";
    ASSERT_TRUE(manager->registerCommandOutputFormatter(std::make_unique<MarkerCommandOutputFormatter>()));
    EXPECT_FALSE(manager->registerCommandOutputFormatter(std::make_unique<MarkerCommandOutputFormatter>()))
        << "the first registration owns the name";
    EXPECT_FALSE(manager->registerCommandOutputFormatter(std::unique_ptr<fw::ICommandOutputFormatter>{}));

    EXPECT_NE(manager->commandOutputFormatter(String(u8"marker")), nullptr) << "the refused duplicate left the row alone";
    EXPECT_NE(manager->commandOutputFormatter(String(u8"json")), nullptr);
}

// Unregister removes a plugin's row and the borrowed pointer with it; an unknown name is an answer, not an error.
TEST_F(CommandOutputFormatterTest, UnregisterRemovesAPluginsRowAndAnUnknownNameIsNotAnError)
{
    ASSERT_TRUE(manager->registerCommandOutputFormatter(std::make_unique<MarkerCommandOutputFormatter>()));

    EXPECT_TRUE(manager->unregisterCommandOutputFormatter(String(u8"marker")));
    EXPECT_EQ(manager->commandOutputFormatter(String(u8"marker")), nullptr);
    EXPECT_FALSE(manager->unregisterCommandOutputFormatter(String(u8"marker")));
}

// The framework's own document cannot be removed: `--json` is promised in every host, plugins included.
TEST_F(CommandOutputFormatterTest, TheBuiltInJsonDocumentCannotBeRemoved)
{
    EXPECT_FALSE(manager->unregisterCommandOutputFormatter(String(u8"json")));
    EXPECT_NE(manager->commandOutputFormatter(String(u8"json")), nullptr);
}

} // namespace
