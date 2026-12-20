#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <vine/io/DirectoryVfs.hpp>
#include <vine/io/ZipArchive.hpp>
#include <vine/models/Primitive.hpp>
#include <vine/robotics/io/DeviceIO.hpp>
#include <vine/robotics/io/WorkcellIO.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Scanner.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

using namespace vn::robotics;
using namespace vn::robotics::kinematics;
using namespace vn::robotics::workcell;
using vn::robotics::io::DeviceIO;
using vn::robotics::io::WorkcellIO;

namespace
{

/**
 * @brief Creates a unique temporary directory that is removed on destruction.
 */
class TempDir {
  public:
    TempDir()
    {
        static std::atomic<unsigned long long> counter{ 0 };
        std::error_code                        ec;
        path_ = std::filesystem::temp_directory_path(ec) / ("vn_workcell_io_" + std::to_string(counter.fetch_add(1)));
        std::filesystem::create_directories(path_, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    const std::filesystem::path& path() const
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

/**
 * @brief Writes UTF-8 text to a file.
 *
 * @param path The file path.
 * @param text The text to write.
 */
void writeText(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    ASSERT_TRUE(out.good());
}

/// Parses a device XML from a folder through the VFS seam (the loose-workcell door uses the same one).
std::unique_ptr<Device> parseLooseDevice(DeviceIO& io, const std::filesystem::path& file)
{
    std::filesystem::path dir = file.parent_path();
    if (dir.empty()) {
        dir = std::filesystem::path(".");
    }
    vn::io::DirectoryVfs vfs(dir);
    auto                   device = io.parseDeviceXml(vfs, file.filename());
    if (device != nullptr) {
        device->setFilePath(file);
    }
    return device;
}

/**
 * @brief A 2-revolute-joint manipulator in the loose .vdev XML format.
 */
const char* const kRobotVdev = R"(<device name="UR" kind="Manipulator" version="1.0">
  <metadata name="UR" length_unit="mm"/>
  <additional_parameters>
    <string name="customer" value="ACME"/>
    <string name="projection_radius" value="120"/>
  </additional_parameters>
  <link name="base_link"/>
  <link name="link1"/>
  <link name="link2"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14" velocity="1.5" acceleration="2"/>
  </joint>
  <joint name="joint2" type="revolute" parent="link1" child="link2">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 1 0" xyz="0 0 0" quat="0 0 0 1" lower="-2" upper="2" velocity="1" acceleration="1"/>
  </joint>
</device>
)";

/**
 * @brief A scanner with one revolute joint, one camera and one measurement volume in the .vdev format.
 */
const char* const kScannerVdev = R"(<device name="CamRig" kind="Scanner" version="1.0">
  <metadata name="CamRig" length_unit="mm"/>
  <link name="base_link"/>
  <link name="link1"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14" velocity="1.5" acceleration="2"/>
  </joint>
  <camera frame="joint1" width="640" height="480" near="10" far="1000">
    <design focal_x="400" focal_y="400" center_x="320" center_y="240"/>
    <calibrated focal_x="410" focal_y="410" center_x="318" center_y="242"/>
  </camera>
  <measurement_parameters origin="joint1">
    <near_plane width="50" height="40" distance="200"/>
    <best_plane width="100" height="80" distance="500"/>
    <far_plane width="200" height="160" distance="900"/>
  </measurement_parameters>
</device>
)";

/**
 * @brief The same scanner in the format this tree wrote before the part tree: resolution and clip planes inside the
 *        intrinsics element, `focus_x`/`focus_y` for the focal lengths and no measurement volume.
 */
const char* const kLegacyScannerVdev = R"(<device name="OldRig" kind="Scanner" version="1.0">
  <metadata name="OldRig" length_unit="mm"/>
  <link name="base_link"/>
  <camera frame="base_link">
    <design width="1280" height="720" center_x="640" center_y="360" focus_x="900" focus_y="900" near="5" far="500"/>
  </camera>
</device>
)";

/**
 * @brief A workcell referencing the loose device files above.
 *
 * The camera is mounted on the robot's end frame (the child link of joint2)
 * and carries a home pose for the robot.
 */
const char* const kCellVcell = R"(<workcell name="demo" version="1.0">
  <obj name="robot1" type="device" file="devices/robot1.vdev" home="0.1 -0.5">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <children>
      <obj name="cam" type="device" file="devices/cam.vdev" parent_frame="joint2">
        <origin xyz="0 0 0" quat="0 0 0 1"/>
      </obj>
    </children>
  </obj>
  <obj name="table" type="rigid_object">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <visual>
      <origin xyz="0 0 0" quat="0 0 0 1"/>
      <geometry><box size="1 0.1 0.8"/></geometry>
    </visual>
  </obj>
</workcell>
)";

/**
 * @brief Builds a 2-revolute-joint motion device (used for a .rsdev entry).
 */
std::unique_ptr<MotionDevice> makeRobot()
{
    auto data           = std::make_unique<MotionDeviceData>();
    data->metadata.name = u8"UR";
    data->kind          = DeviceKind::Manipulator;

    auto        base_link = std::make_unique<Link>(u8"base_link");
    auto        link1     = std::make_unique<Link>(u8"link1");
    auto        link2     = std::make_unique<Link>(u8"link2");
    Link* const base_ptr  = base_link.get();
    Link* const link1_ptr = link1.get();
    Link* const link2_ptr = link2.get();
    data->links.push_back(std::move(base_link));
    data->links.push_back(std::move(link1));
    data->links.push_back(std::move(link2));

    auto joint1 = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint1->setName(u8"joint1");
    joint1->setParentLink(base_ptr);
    joint1->setChildLink(link1_ptr);
    joint1->setDofInfos({ DofInfo{} });
    data->joints.push_back(std::move(joint1));

    auto joint2 = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint2->setName(u8"joint2");
    joint2->setParentLink(link1_ptr);
    joint2->setChildLink(link2_ptr);
    joint2->setDofInfos({ DofInfo{} });
    data->joints.push_back(std::move(joint2));

    auto robot = std::make_unique<MotionDevice>();
    robot->init(std::move(data));
    return robot;
}

/**
 * @brief Reads a virtual text entry from a package.
 *
 * @param vfs The VFS to read from.
 * @param path The virtual path.
 * @return The text, empty when the entry is missing.
 */
std::string readEntry(vn::io::Vfs& vfs, const std::filesystem::path& path)
{
    const auto bytes = vfs.read(path);
    if (!bytes) {
        return {};
    }
    const auto& data = bytes.value();
    return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

/**
 * @brief Counts non-overlapping occurrences of one text in another.
 *
 * @param text The text to search.
 * @param needle The text to count.
 * @return The occurrence count.
 */
std::size_t countText(const std::string& text, const std::string& needle)
{
    std::size_t count = 0;
    for (std::size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + needle.size())) {
        ++count;
    }
    return count;
}

} // namespace

TEST(WorkcellIOTest, LoadXmlFromFolder)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.vcell";
    std::filesystem::create_directories(temp.path() / "devices");
    writeText(file, kCellVcell);
    writeText(temp.path() / "devices" / "robot1.vdev", kRobotVdev);
    writeText(temp.path() / "devices" / "cam.vdev", kScannerVdev);

    WorkcellIO io;
    auto       loaded = io.loadXml(file);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->name(), u8"demo");

    auto* const r = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot1"));
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(r->isValid());
    EXPECT_EQ(r->joints().size(), 2u);
    // The device-level misc parameters travel with the definition, for every device kind.
    ASSERT_EQ(r->additionalParameters().size(), 2u);
    EXPECT_EQ(r->additionalParameters().at(u8"customer"), u8"ACME");
    EXPECT_EQ(r->additionalParameters().at(u8"projection_radius"), u8"120");
    // The home pose from the <obj home> attribute round-trips.
    EXPECT_EQ(r->homeQ().size(), 2u);
    EXPECT_DOUBLE_EQ(r->homeQ()[0], 0.1);
    EXPECT_DOUBLE_EQ(r->homeQ()[1], -0.5);

    auto* const c = dynamic_cast<Scanner*>(loaded->findObject(u8"cam"));
    ASSERT_NE(c, nullptr);
    ASSERT_EQ(c->cameras().size(), 1u);
    EXPECT_EQ(c->cameras()[0]->width, 640);
    EXPECT_DOUBLE_EQ(c->cameras()[0]->design_intrinsics.focal_x, 400.0);
    EXPECT_DOUBLE_EQ(c->cameras()[0]->calibrated_intrinsics.focal_x, 410.0);
    // The measurement volume is the scanner's, and its origin is bound to the frame its name resolves to (here the
    // joint the camera is mounted on, not the object's base frame).
    ASSERT_NE(c->measurementParameters().origin_frame, nullptr);
    EXPECT_EQ(c->measurementParameters().origin_frame->name(), u8"joint1");
    EXPECT_DOUBLE_EQ(c->measurementParameters().best_plane.distance, 500.0);

    auto* const t = loaded->findObject(u8"table");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(t->kind(), SceneObjectKind::RigidObject);

    // Hierarchy preserved: robot top-level, camera nested under it.
    EXPECT_EQ(r->parentObject(), nullptr);
    EXPECT_EQ(c->parentObject(), static_cast<SceneObject*>(r));
    EXPECT_EQ(r->childObjects().size(), 1u);
}

TEST(WorkcellIOTest, AScannerWrittenBeforeThePartTreeStillLoads)
{
    const TempDir temp;
    const auto    file = temp.path() / "old.vdev";
    writeText(file, kLegacyScannerVdev);

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);

    auto* const scanner = dynamic_cast<Scanner*>(loaded.get());
    ASSERT_NE(scanner, nullptr);
    ASSERT_EQ(scanner->cameras().size(), 1u);

    // Resolution and clip planes moved from the intrinsics element to the part, and `focus_x`/`focus_y` are the
    // earlier names of `focal_x`/`focal_y`; the old home and the old name are still read, so an older file keeps its
    // numbers instead of losing them silently.
    const Scanner::Camera* const camera = scanner->cameras()[0];
    EXPECT_EQ(camera->width, 1280);
    EXPECT_EQ(camera->height, 720);
    EXPECT_DOUBLE_EQ(camera->near_plane, 5.0);
    EXPECT_DOUBLE_EQ(camera->far_plane, 500.0);
    EXPECT_DOUBLE_EQ(camera->design_intrinsics.focal_x, 900.0);
    EXPECT_DOUBLE_EQ(camera->design_intrinsics.focal_y, 900.0);
    EXPECT_DOUBLE_EQ(camera->design_intrinsics.center_x, 640.0);

    // The old block carried no calibration, and the field of view still answers from the design intrinsics.
    EXPECT_NEAR(camera->fovH(), 2.0 * std::atan(1280.0 / (2.0 * 900.0)), 1.0e-12);

    // The old block carried no measurement volume: the scanner answers an empty one rather than inventing planes.
    EXPECT_DOUBLE_EQ(scanner->measurementParameters().near_plane.distance, 0.0);
    EXPECT_DOUBLE_EQ(scanner->measurementParameters().best_plane.distance, 0.0);
}

TEST(WorkcellIOTest, ParentFrameToDeviceEnd)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.vcell";
    std::filesystem::create_directories(temp.path() / "devices");
    writeText(file, kCellVcell);
    writeText(temp.path() / "devices" / "robot1.vdev", kRobotVdev);
    writeText(temp.path() / "devices" / "cam.vdev", kScannerVdev);

    WorkcellIO io;
    auto       loaded = io.loadXml(file);

    auto* const r = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot1"));
    ASSERT_NE(r, nullptr);
    auto* const c = dynamic_cast<Scanner*>(loaded->findObject(u8"cam"));
    ASSERT_NE(c, nullptr);

    // The camera's base frame hangs from the robot's end (terminal link) frame.
    const auto parent_frame = c->baseFrame()->parent();
    ASSERT_NE(parent_frame, nullptr);
    EXPECT_EQ(parent_frame, r->getEnd(0));
    EXPECT_NE(parent_frame->name().empty(), true);
}

TEST(WorkcellIOTest, LoadXmlFromFolderWithDevicePkg)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.vcell";
    std::filesystem::create_directories(temp.path() / "devices");

    // A packaged device file sits in the folder; the folder loader dispatches
    // by extension and opens the nested package in memory.
    auto robot = makeRobot();
    robot->setName(u8"robot2");
    DeviceIO device_io;
    device_io.savePkg(*robot, temp.path() / "devices" / "robot2.rsdev");

    const std::string cell_xml = "<workcell name=\"pkg\" version=\"1.0\">"
                                 "  <obj name=\"robot2\" type=\"device\" file=\"devices/robot2.rsdev\">"
                                 "    <origin xyz=\"0 0 0\" quat=\"0 0 0 1\"/>"
                                 "  </obj>"
                                 "</workcell>";
    writeText(file, cell_xml);

    WorkcellIO io;
    auto       loaded = io.loadXml(file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot2"));
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(r->isValid());
    EXPECT_EQ(r->joints().size(), 2u);
    EXPECT_EQ(r->deviceKind(), DeviceKind::Manipulator);
}

TEST(WorkcellIOTest, TopLevelParentFrameIsResolved)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.vcell";
    std::filesystem::create_directories(temp.path() / "devices");
    writeText(temp.path() / "devices" / "robot1.vdev", kRobotVdev);

    // A root-level object has no enclosing <obj>, so its parent_frame names a frame of another object in the cell.
    writeText(file,
              "<workcell name=\"mount\" version=\"1.0\">"
              "  <obj name=\"robot1\" type=\"device\" file=\"devices/robot1.vdev\">"
              "    <origin xyz=\"0 0 0\" quat=\"0 0 0 1\"/>"
              "  </obj>"
              "  <obj name=\"table\" type=\"rigid_object\" parent_frame=\"joint2\">"
              "    <origin xyz=\"1 2 3\" quat=\"0 0 0 1\"/>"
              "  </obj>"
              "</workcell>");

    WorkcellIO io;
    auto       loaded = io.loadXml(file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot1"));
    auto* const t = loaded->findObject(u8"table");
    ASSERT_NE(r, nullptr);
    ASSERT_NE(t, nullptr);

    // The attribute is honored instead of silently attaching the object to the world frame.
    ASSERT_EQ(r->joints().size(), 2u);
    EXPECT_EQ(t->baseFrame()->parent(), r->joints()[1]);
    EXPECT_EQ(t->baseFrame()->parent()->name(), u8"joint2");
    EXPECT_EQ(t->parentObject(), static_cast<SceneObject*>(r));
    EXPECT_DOUBLE_EQ(t->baseFrame()->fixedTransform().translation.x, 1.0);

    // The mount survives a package round trip (written nested under the device, resolved again on load).
    vn::io::ZipArchive package;
    io.savePkg(*loaded, package);
    auto round_tripped = io.loadPkg(package);
    ASSERT_NE(round_tripped, nullptr);
    auto* const mounted = round_tripped->findObject(u8"table");
    ASSERT_NE(mounted, nullptr);
    auto* const reloaded_robot = dynamic_cast<MotionDevice*>(round_tripped->findObject(u8"robot1"));
    ASSERT_NE(reloaded_robot, nullptr);
    ASSERT_NE(mounted->baseFrame()->parent(), nullptr);
    EXPECT_EQ(mounted->baseFrame()->parent()->name(), u8"joint2");
    EXPECT_EQ(mounted->parentObject(), static_cast<SceneObject*>(reloaded_robot));
}

TEST(WorkcellIOTest, UnknownParentFrameThrows)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.vcell";
    std::filesystem::create_directories(temp.path() / "devices");
    writeText(temp.path() / "devices" / "robot1.vdev", kRobotVdev);

    // N4: a name that cannot be resolved is a load failure, never a silent re-mount on the world frame.
    writeText(file,
              "<workcell name=\"mount\" version=\"1.0\">"
              "  <obj name=\"robot1\" type=\"device\" file=\"devices/robot1.vdev\"/>"
              "  <obj name=\"table\" type=\"rigid_object\" parent_frame=\"no_such_frame\"/>"
              "</workcell>");

    WorkcellIO io;
    EXPECT_THROW(io.loadXml(file), std::runtime_error);
}

TEST(WorkcellIOTest, TwoInstancesShareOneDeviceDefinitionPackage)
{
    auto cell = std::make_unique<Workcell>();
    cell->setName(u8"demo");

    auto first = makeRobot();
    first->setName(u8"robot1");
    first->setHomeQ(Q{ 0.5, -0.5 });
    cell->addObject(std::move(first));

    // The same definition built twice: the package bytes are the definition's identity, so the second instance reuses
    // the entry instead of writing another one.
    auto second = makeRobot();
    second->setName(u8"robot2");
    second->setHomeQ(Q{ -0.25, 0.75 });
    cell->addObject(std::move(second));

    vn::io::ZipArchive package;
    WorkcellIO          io;
    io.savePkg(*cell, package);

    ASSERT_TRUE(package.isFile(std::filesystem::path(u8"devices/robot1.rsdev")));
    EXPECT_FALSE(package.exists(std::filesystem::path(u8"devices/robot2.rsdev")));
    const std::string xml = readEntry(package, std::filesystem::path(u8"workcell.xml"));
    EXPECT_EQ(countText(xml, "file=\"devices/robot1.rsdev\""), 2u);

    // Both instances keep their own instance state (the home pose is an <obj> attribute, not part of the definition).
    auto loaded = io.loadPkg(package);
    ASSERT_NE(loaded, nullptr);
    auto* const r1 = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot1"));
    auto* const r2 = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot2"));
    ASSERT_NE(r1, nullptr);
    ASSERT_NE(r2, nullptr);
    EXPECT_EQ(r1->homeQ(), (Q{ 0.5, -0.5 }));
    EXPECT_EQ(r2->homeQ(), (Q{ -0.25, 0.75 }));
}

TEST(WorkcellIOTest, TwoDifferentDefinitionsWriteTwoPackages)
{
    const TempDir temp;
    const auto    device_file = temp.path() / "devices" / "ur.vdev";
    std::filesystem::create_directories(device_file.parent_path());
    writeText(device_file, kRobotVdev);

    auto cell = std::make_unique<Workcell>();
    auto built = makeRobot();
    built->setName(u8"robot1");
    cell->addObject(std::move(built));

    // A second, genuinely different definition under another instance name gets its own package.
    DeviceIO device_io;
    auto     other_definition = parseLooseDevice(device_io, device_file);
    other_definition->setName(u8"robot2");
    cell->addObject(std::move(other_definition));

    vn::io::ZipArchive package;
    WorkcellIO          io;
    io.savePkg(*cell, package);
    ASSERT_TRUE(package.isFile(std::filesystem::path(u8"devices/robot1.rsdev")));
    ASSERT_TRUE(package.isFile(std::filesystem::path(u8"devices/robot2.rsdev")));
}

TEST(WorkcellIOTest, AnUnnamedObjectIsRefusedInsteadOfLost)
{
    Workcell cell;

    // The workcell model accepts an unnamed object; the workcell format names every <obj>, and its parser refuses an
    // empty name. Writing the object would therefore produce a package that cannot be loaded back.
    auto* const added = cell.addObject(std::make_unique<RigidObject>(vn::String()));
    ASSERT_NE(added, nullptr);

    vn::io::ZipArchive package;
    WorkcellIO          io;
    EXPECT_THROW(io.savePkg(cell, package), std::runtime_error);
}

TEST(WorkcellIOTest, AnUnnamedMountFrameIsRefusedInsteadOfLost)
{
    Workcell cell;

    // A robot whose only joint has no name: the frame is a legal mount point, but the format references a mount frame by
    // name. Writing an empty parent_frame would reload the child on the robot's base frame - a silently different pose.
    auto data            = std::make_unique<MotionDeviceData>();
    data->metadata.name  = u8"unnamed";
    auto        base_link = std::make_unique<Link>(u8"base_link");
    auto        link1     = std::make_unique<Link>(u8"link1");
    Link* const base_ptr  = base_link.get();
    Link* const link1_ptr = link1.get();
    data->links.push_back(std::move(base_link));
    data->links.push_back(std::move(link1));
    auto joint = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint->setParentLink(base_ptr);
    joint->setChildLink(link1_ptr);
    joint->setDofInfos({ DofInfo{} });
    data->joints.push_back(std::move(joint));

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(std::move(data));
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));
    ASSERT_NE(robot_ptr, nullptr);
    ASSERT_NE(cell.addObject(std::make_unique<RigidObject>(u8"table"), robot_ptr->getEnd(0)), nullptr);

    vn::io::ZipArchive package;
    WorkcellIO          io;
    EXPECT_THROW(io.savePkg(cell, package), std::runtime_error);
}
