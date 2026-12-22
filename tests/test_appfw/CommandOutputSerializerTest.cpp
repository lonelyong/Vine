#include <gtest/gtest.h>

#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include <QStandardPaths>

#include <vine/Object.hpp>
#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/CommandDocumentVocabulary.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ICommandOutputSerializer.hpp>

#include "JsonCommandOutputSerializer.hpp"

namespace
{

using vn::String;
namespace fw = vn::appfw;

static_assert(!std::is_base_of_v<vn::Object, fw::ICommandOutputSerializer>,
              "ICommandOutputSerializer is an interface (VN_DECLARE_INTERFACE), not a vn::Object");

/**
 * @brief A serializer a case registers: the answer states the format ran, so a lookup/render path is observable.
 */
class MarkerCommandOutputSerializer final : public fw::ICommandOutputSerializer {
  public:
    String name() const override
    {
        return String(u8"marker");
    }

    String description() const override
    {
        return String(u8"a marker document, for tests");
    }

    String serialize(const fw::CommandResult& result, std::span<const fw::CommandOutput> declared) const override
    {
        static_cast<void>(declared);
        return String(u8"marker:") + result.message();
    }
};

/**
 * @brief A format whose name is empty: registration must refuse it, because the name IS the registry key.
 */
class NamelessCommandOutputSerializer final : public fw::ICommandOutputSerializer {
  public:
    String name() const override
    {
        return String{};
    }

    String description() const override
    {
        return String(u8"a format with no name");
    }

    String serialize(const fw::CommandResult&, std::span<const fw::CommandOutput>) const override
    {
        return String{};
    }
};

/**
 * @brief Boots a host with no plugins: the manager's own vocabulary is what these cases judge.
 */
class CommandOutputSerializerTest : public ::testing::Test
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
TEST_F(CommandOutputSerializerTest, TheJsonDocumentIsRegisteredByTheManagerItself)
{
    // The registry answers a value, so the container has to outlive the loop that finds the row: a pointer into the
    // temporary would read freed memory (an uninitialised description was how that trap showed itself).
    const std::vector<fw::CommandOutputSerializerInfo> rows = manager->commandOutputSerializers();
    const fw::CommandOutputSerializerInfo*             json = nullptr;
    for (const fw::CommandOutputSerializerInfo& row : rows) {
        if (row.name == String(u8"json")) {
            json = &row;
        }
    }
    ASSERT_NE(json, nullptr);
    EXPECT_TRUE(json->owner.empty()) << "the built-in belongs to the framework, not to a plugin";
    EXPECT_FALSE(json->description.empty()) << "list_cmd_formats states what the document carries";

    const fw::ICommandOutputSerializer* serializer = manager->commandOutputSerializer(String(u8"json"));
    ASSERT_NE(serializer, nullptr);
    EXPECT_EQ(serializer->description(), json->description);
}

// The format writer is an interface in the runtime type system: its descriptor is the Interface kind, so an
// obj_cast<ICommandOutputSerializer> answer never depends on a class-parent chain.
TEST_F(CommandOutputSerializerTest, TheFormatInterfaceRegistersOneInterfaceDescriptor)
{
    const vn::Type* type = fw::ICommandOutputSerializer::desc();
    ASSERT_NE(type, nullptr);
    EXPECT_TRUE(type->isInterface());
    EXPECT_EQ(type->parent(), nullptr);
}

// The registry answers the same bytes the serializer writes: `--format json` adds nothing and loses nothing.
TEST_F(CommandOutputSerializerTest, TheRegisteredDocumentRendersTheResultItIsGiven)
{
    fw::CommandResult result{ fw::CommandStatus::Success };
    result.setOutput(u8"count", fw::CommandValue(7));

    const fw::CommandOutput declared[]{ { String(u8"count"), fw::CommandShape::leaf(fw::CommandParameterKind::Integer) } };

    const fw::ICommandOutputSerializer* serializer = manager->commandOutputSerializer(String(u8"json"));
    ASSERT_NE(serializer, nullptr);
    const String first  = serializer->serialize(result, declared);
    const String second = serializer->serialize(result, declared);
    EXPECT_EQ(first, second) << "a serializer is pure: one result, one document";

    EXPECT_NE(first.as_std_str().find("\"schema\":1"), std::string::npos);
    EXPECT_NE(first.as_std_str().find("\"name\":\"count\""), std::string::npos);
    EXPECT_EQ(fw::JsonCommandOutputSerializer{}.serialize(result, declared), first)
        << "the registry lends out the one implementation that built the document";
}

// A registration row is data: name, owner and a description cached at registration.
TEST_F(CommandOutputSerializerTest, ARegisteredFormatIsListedWithItsOwnerAndDescription)
{
    ASSERT_TRUE(manager->registerCommandOutputSerializer(std::make_unique<MarkerCommandOutputSerializer>()));

    bool found = false;
    for (const fw::CommandOutputSerializerInfo& row : manager->commandOutputSerializers()) {
        if (row.name != String(u8"marker")) {
            continue;
        }
        found = true;
        EXPECT_TRUE(row.owner.empty()) << "the host registered it, so no plugin owns the row";
        EXPECT_EQ(row.description, String(u8"a marker document, for tests"));
    }
    EXPECT_TRUE(found) << "a registered format is listed";

    const fw::ICommandOutputSerializer* serializer = manager->commandOutputSerializer(String(u8"marker"));
    ASSERT_NE(serializer, nullptr);
    EXPECT_EQ(serializer->serialize(fw::CommandResult{ fw::CommandStatus::Success, String(u8"ok") }, {}),
              String(u8"marker:ok"));
}

// One format, one name: an empty name, a taken name and a null serializer are refused, and nothing changes.
TEST_F(CommandOutputSerializerTest, RegistrationRefusesAnEmptyTakenOrNullFormat)
{
    EXPECT_FALSE(manager->registerCommandOutputSerializer(std::make_unique<NamelessCommandOutputSerializer>()))
        << "the name IS the registry key";
    ASSERT_TRUE(manager->registerCommandOutputSerializer(std::make_unique<MarkerCommandOutputSerializer>()));
    EXPECT_FALSE(manager->registerCommandOutputSerializer(std::make_unique<MarkerCommandOutputSerializer>()))
        << "the first registration owns the name";
    EXPECT_FALSE(manager->registerCommandOutputSerializer(std::unique_ptr<fw::ICommandOutputSerializer>{}));

    EXPECT_NE(manager->commandOutputSerializer(String(u8"marker")), nullptr) << "the refused duplicate left the row alone";
    EXPECT_NE(manager->commandOutputSerializer(String(u8"json")), nullptr);
}

// Unregister removes a plugin's row and the borrowed pointer with it; an unknown name is an answer, not an error.
TEST_F(CommandOutputSerializerTest, UnregisterRemovesAPluginsRowAndAnUnknownNameIsNotAnError)
{
    ASSERT_TRUE(manager->registerCommandOutputSerializer(std::make_unique<MarkerCommandOutputSerializer>()));

    EXPECT_TRUE(manager->unregisterCommandOutputSerializer(String(u8"marker")));
    EXPECT_EQ(manager->commandOutputSerializer(String(u8"marker")), nullptr);
    EXPECT_FALSE(manager->unregisterCommandOutputSerializer(String(u8"marker")));
}

// The framework's own document cannot be removed: `--json` is promised in every host, plugins included.
TEST_F(CommandOutputSerializerTest, TheBuiltInJsonDocumentCannotBeRemoved)
{
    EXPECT_FALSE(manager->unregisterCommandOutputSerializer(String(u8"json")));
    EXPECT_NE(manager->commandOutputSerializer(String(u8"json")), nullptr);
}

// The vocabulary is public because a format is: these are the names a consumer branches on, so a rename is a schema
// version (`kCommandDocumentSchema`), not an edit a parser can absorb.
TEST(CommandDocumentVocabularyTest, TheNamesAreTheContractedWords)
{
    EXPECT_EQ(fw::commandStatusName(fw::CommandStatus::Success), String(u8"success"));
    EXPECT_EQ(fw::commandStatusName(fw::CommandStatus::NotApplicable), String(u8"not_applicable"));
    EXPECT_EQ(fw::commandStatusName(fw::CommandStatus::InvalidArguments), String(u8"invalid_arguments"));

    EXPECT_EQ(fw::commandParameterKindName(fw::CommandParameterKind::Point3d), String(u8"point3d"));
    EXPECT_EQ(fw::commandParameterKindName(fw::CommandParameterKind::Choice), String(u8"choice"));
    EXPECT_EQ(fw::commandParameterKindName(fw::CommandParameterKind::Source), String(u8"source"));
}

// A shape's outer node is its own word; a leaf keeps its kind's word, so a scalar output's document did not change.
TEST(CommandDocumentVocabularyTest, AShapeNamesItsOuterNodeAndALeafKeepsItsKind)
{
    fw::CommandShape leaf;
    leaf.kind      = fw::CommandShape::Kind::Leaf;
    leaf.leaf_kind = fw::CommandParameterKind::Double;
    EXPECT_EQ(fw::commandShapeKindName(leaf), String(u8"double"));

    fw::CommandShape list;
    list.kind = fw::CommandShape::Kind::List;
    list.children.push_back(leaf);
    EXPECT_EQ(fw::commandShapeKindName(list), String(u8"list"));

    fw::CommandShape record;
    record.kind = fw::CommandShape::Kind::Record;
    record.children.push_back(leaf);
    EXPECT_EQ(fw::commandShapeKindName(record), String(u8"record"));
}

// The DECLARATION listing's own fields are named here too, so a second host reads one vocabulary: a row's flags are its
// execution characteristics, and the target requirement beside them is stated once by CommandRequirements.
TEST(CommandDocumentVocabularyTest, TheListingFieldsAreNamedHereAndARequirementIsNotAFlag)
{
    EXPECT_EQ(fw::commandAvailabilityReasonName(fw::CommandAvailabilityReason::None), String{})
        << "available is 'available: true'; a refusing word beside it would be a second answer";
    EXPECT_EQ(fw::commandAvailabilityReasonName(fw::CommandAvailabilityReason::MissingHostCapability),
              String(u8"missing-host-capability"));

    const std::vector<String> flags = fw::commandFlagNames(fw::CommandFlags::TopLevelOnly | fw::CommandFlags::Undoable);
    ASSERT_EQ(flags.size(), 2) << "a target requirement is not an execution characteristic";
    EXPECT_EQ(flags[0], String(u8"undoable"));
    EXPECT_EQ(flags[1], String(u8"top-level-only"));

    EXPECT_EQ(fw::hostKindName(fw::HostKind::Console), String(u8"console"));
    const std::vector<String> capabilities = fw::hostCapabilityNames(fw::HostCapability::Widgets | fw::HostCapability::Render);
    ASSERT_EQ(capabilities.size(), 2);
    EXPECT_EQ(capabilities[0], String(u8"widgets"));
    EXPECT_EQ(capabilities[1], String(u8"render"));
    EXPECT_TRUE(fw::hostCapabilityNames(fw::HostCapability::None).empty())
        << "a document consumer counts the entries; no word means nothing";
}

} // namespace
