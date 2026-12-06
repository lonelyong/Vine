#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>

#include <vine/String.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>
#include <robotstudio/kit/SceneEdit.hpp>
#include <robotstudio/kit/Summaries.hpp>

namespace
{

vn::String testPathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

std::filesystem::path tempFile(const char* name)
{
    return std::filesystem::temp_directory_path() / name;
}

} // namespace

TEST(RobotStudioKitTest, TheSupportedExtensionsNameTheTwoDoors)
{
    const auto device = robotstudio::kit::deviceExtensions();
    ASSERT_EQ(2u, device.size());
    EXPECT_TRUE(vn::String(u8"vdevpkg") == device[0]);
    EXPECT_TRUE(vn::String(u8"vdev") == device[1]);

    const auto workcell = robotstudio::kit::workcellExtensions();
    ASSERT_EQ(2u, workcell.size());
    EXPECT_TRUE(vn::String(u8"vwspkg") == workcell[0]);
    EXPECT_TRUE(vn::String(u8"vcell") == workcell[1]);
}

TEST(RobotStudioKitTest, ReadingAMissingFileAnswersAReason)
{
    const auto read = robotstudio::kit::readDeviceFile(std::filesystem::temp_directory_path() / "robotstudio-missing.vdevpkg");
    EXPECT_EQ(nullptr, read.device.get());
    EXPECT_FALSE(read.reason.empty());

    const auto scene = robotstudio::kit::readWorkcellFile(std::filesystem::temp_directory_path() / "robotstudio-missing.vwspkg");
    EXPECT_EQ(nullptr, scene.workcell.get());
    EXPECT_FALSE(scene.reason.empty());
}

TEST(RobotStudioKitTest, AnUnsupportedExtensionIsRefusedRatherThanGuessed)
{
    const auto read = robotstudio::kit::readDeviceFile(std::filesystem::temp_directory_path() / "robotstudio.txt");
    EXPECT_EQ(nullptr, read.device.get());
    EXPECT_TRUE(read.reason.as_std_str().find("unsupported") != std::string::npos) << read.reason.as_std_str();
}

TEST(RobotStudioKitTest, AnEmptyWorkcellRoundTripsThroughAPackage)
{
    const std::filesystem::path path = tempFile("robotstudio-empty.vwspkg");

    vn::robotics::workcell::Workcell cell;
    cell.setName(vn::String(u8"planned_cell"));

    const auto saved = robotstudio::kit::saveWorkcellFile(cell, path);
    ASSERT_TRUE(saved.ok) << saved.reason.as_std_str();
    EXPECT_TRUE(std::filesystem::exists(path));

    const auto read = robotstudio::kit::readWorkcellFile(path);
    ASSERT_NE(nullptr, read.workcell.get()) << read.reason.as_std_str();
    EXPECT_TRUE(vn::String(u8"planned_cell") == read.workcell->name());
    EXPECT_TRUE(read.workcell->objects().empty());

    std::filesystem::remove(path);
}

TEST(RobotStudioKitTest, ALooseWorkcellFileIsNotASaveTarget)
{
    vn::robotics::workcell::Workcell cell;
    const auto                       saved = robotstudio::kit::saveWorkcellFile(cell, std::filesystem::temp_directory_path() / "robotstudio-loose.vcell");
    EXPECT_FALSE(saved.ok);
    EXPECT_FALSE(saved.reason.empty());
}

TEST(RobotStudioKitTest, AddingARigidObjectAndSummarisingTheScene)
{
    vn::robotics::workcell::Workcell cell;
    cell.setName(vn::String(u8"cell"));

    auto object = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"));
    const auto added = robotstudio::kit::addRigidObject(cell, std::move(object));
    EXPECT_TRUE(added.ok);
    EXPECT_TRUE(added.changed);

    const auto summary = robotstudio::kit::sceneSummary(cell);
    EXPECT_EQ(1u, summary.object_count);
    EXPECT_EQ(0u, summary.device_count);
    EXPECT_EQ(1u, summary.rigid_count);
}

TEST(RobotStudioKitTest, ARepeatedNameIsRefusedAndChangesNothing)
{
    vn::robotics::workcell::Workcell cell;

    EXPECT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"))).ok);

    const auto duplicate = robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part")));
    EXPECT_FALSE(duplicate.ok);
    EXPECT_FALSE(duplicate.changed);
    EXPECT_FALSE(duplicate.reason.empty());
    EXPECT_EQ(1u, robotstudio::kit::sceneSummary(cell).object_count);
}

TEST(RobotStudioKitTest, RenamingAnswersWhatChanged)
{
    vn::robotics::workcell::Workcell cell;
    ASSERT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"))).ok);

    auto* object = cell.findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, object);

    const auto same = robotstudio::kit::renameObject(cell, *object, vn::String(u8"part"));
    EXPECT_TRUE(same.ok);
    EXPECT_FALSE(same.changed);

    const auto renamed = robotstudio::kit::renameObject(cell, *object, vn::String(u8"fixture"));
    EXPECT_TRUE(renamed.ok);
    EXPECT_TRUE(renamed.changed);
    EXPECT_NE(nullptr, cell.findObject(vn::String(u8"fixture")));
    EXPECT_EQ(nullptr, cell.findObject(vn::String(u8"part")));
}

TEST(RobotStudioKitTest, RemovingAnUnknownObjectIsANoOpWithAReason)
{
    vn::robotics::workcell::Workcell cell;
    const auto removed = robotstudio::kit::removeObject(cell, vn::String(u8"nothing"));
    EXPECT_TRUE(removed.ok);
    EXPECT_FALSE(removed.changed);
    EXPECT_FALSE(removed.reason.empty());
}
