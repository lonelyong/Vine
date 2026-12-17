#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Math.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/Cone.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Ellipsoid.hpp>
#include <vine/models/PhongMaterial.hpp>
#include <vine/models/PointCloud.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/KinematicsBase.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Coordinate.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Scanner.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>
#include <robotstudio/kit/Load.hpp>
#include <robotstudio/kit/ScannerEdit.hpp>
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

/// A new manipulator from the kit's catalogue: the definition shape every edit case starts from.
std::unique_ptr<vn::robotics::workcell::Device> newRobot(const vn::String& name)
{
    const robotstudio::kit::DeviceKindInfo* manipulator =
      robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    return manipulator != nullptr ? manipulator->create(name) : nullptr;
}

/// A new scanner from the kit's catalogue: one base link and no optical part, the rig every scanner case starts from.
std::unique_ptr<vn::robotics::workcell::Device> newScanner(const vn::String& name)
{
    const robotstudio::kit::DeviceKindInfo* scanner =
      robotstudio::kit::findDeviceKind(vn::String(u8"scanner"));
    return scanner != nullptr ? scanner->create(name) : nullptr;
}

/// Appends one camera/projector mount (a link on a FIXED joint) to a scanner and installs the result.
void appendMount(vn::robotics::workcell::Device& scanner, const vn::String& name)
{
    robotstudio::kit::DefinitionEditResult edit =
      robotstudio::kit::addLink(scanner, { .name = name, .parent = vn::String(robotstudio::kit::kBaseLinkName) });
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    scanner.init(std::move(edit.definition));
}

/**
 * @brief Builds one primitive through the kit's table.
 *
 * @param type The model class (`Box::desc()`, ...).
 * @param x    Width or radius.
 * @param y    Height; ignored by a sphere.
 * @param z    Depth; ignored by a cylinder or a sphere.
 * @return The build; a rejected dimension leaves no shape.
 */
robotstudio::kit::ShapeBuildResult primitiveShape(const vn::Type* type, double x, double y = 0.0, double z = 0.0)
{
    robotstudio::kit::GeometrySource source;
    source.type    = type;
    source.size_mm = { x, y, z };
    return robotstudio::kit::buildShape(source);
}

/**
 * @brief A device with one used colour material (`red`) and one unused entry (`spare`).
 *
 * The visual references the entry both by name and by pointer, the shape a loaded definition has, so the rebinding rule
 * is exercised the way a package exercises it.
 */
std::unique_ptr<vn::robotics::workcell::MotionDevice> deviceWithMaterials()
{
    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();

    auto red = vn::make_intrusive<vn::models::ColorMaterial>(vn::Colorf(1.0f, 0.0f, 0.0f, 1.0f));
    red->setName(vn::String(u8"red"));
    data->materials.push_back(vn::robotics::workcell::DeviceMaterial{ vn::String(u8"red"), red });

    auto spare = vn::make_intrusive<vn::models::ColorMaterial>(vn::Colorf(0.5f, 0.5f, 0.5f, 1.0f));
    spare->setName(vn::String(u8"spare"));
    data->materials.push_back(vn::robotics::workcell::DeviceMaterial{ vn::String(u8"spare"), spare });

    auto base = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"base"));
    vn::robotics::workcell::Visual visual;
    visual.setMaterial(red);
    visual.setMaterialName(vn::String(u8"red"));
    base->visuals().push_back(visual);
    data->links.push_back(std::move(base));

    auto device = std::make_unique<vn::robotics::workcell::MotionDevice>(vn::String(u8"material_device"));
    device->init(std::move(data));
    return device;
}

/// A three-link chain (`base` -> `arm` -> `wrist`), each link carried by one fixed joint.
std::unique_ptr<vn::robotics::workcell::MotionDevice> deviceWithChain()
{
    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();

    auto base  = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"base"));
    auto arm   = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"arm"));
    auto wrist = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"wrist"));

    auto arm_joint = std::make_unique<vn::robotics::workcell::Joint>(vn::robotics::kinematics::FrameType::Fixed);
    arm_joint->setName(vn::String(u8"joint_arm"));
    arm_joint->setParentLink(base.get());
    arm_joint->setChildLink(arm.get());

    auto wrist_joint = std::make_unique<vn::robotics::workcell::Joint>(vn::robotics::kinematics::FrameType::Fixed);
    wrist_joint->setName(vn::String(u8"joint_wrist"));
    wrist_joint->setParentLink(arm.get());
    wrist_joint->setChildLink(wrist.get());

    data->links.push_back(std::move(base));
    data->links.push_back(std::move(arm));
    data->links.push_back(std::move(wrist));
    data->joints.push_back(std::move(arm_joint));
    data->joints.push_back(std::move(wrist_joint));

    auto device = std::make_unique<vn::robotics::workcell::MotionDevice>(vn::String(u8"chain"));
    device->init(std::move(data));
    return device;
}

/// The joint that carries one link of a definition.
const vn::robotics::workcell::Joint* carrierOf(const vn::robotics::workcell::DeviceData& data, const vn::String& link_name)
{
    for (const auto& joint : data.joints) {
        if (joint != nullptr && joint->childLink() != nullptr && joint->childLink()->name() == link_name) {
            return joint.get();
        }
    }
    return nullptr;
}

/**
 * @brief Builds one revolute dof from the MDH frame `Rot_x(alpha)·Trans_x(a)·Trans_z(d)`.
 *
 * @details
 * - The origin is the joint's fixed transform at zero, so a chain built from a DH table is exactly the structure
 *   `SerialKinematics` reads and the analytic solver validates (`2.45`).
 *
 * @param alpha Twist about X, in radians.
 * @param a     Link length along X.
 * @param d     Offset along Z.
 * @return The degree of freedom.
 */
vn::robotics::kinematics::DofInfo mdhDof(double alpha, double a, double d)
{
    vn::robotics::kinematics::DofInfo dof;
    dof.type                    = vn::robotics::kinematics::DofType::RevoluteJoint;
    const double sin_alpha      = std::sin(alpha);
    const double cos_alpha      = std::cos(alpha);
    // The joint axis is z in the dof's own input frame (the motion is origin * Rot_z(q)), which is what
    // mdhToTransform() and Joint::transform() apply.
    dof.axis                    = vn::math::Vec3d(0.0, 0.0, 1.0);
    dof.origin                  = vn::math::Isometry3d(
      vn::math::Point3d(a, -d * sin_alpha, d * cos_alpha),
      vn::math::Quatd(std::sin(alpha * 0.5), 0.0, 0.0, std::cos(alpha * 0.5)));
    dof.lower = -3.0;
    dof.upper = 3.0;
    return dof;
}

/// A six-revolute chain whose structure the analytic (Pieper) solver accepts: the DH table the core suite's case uses.
std::unique_ptr<vn::robotics::workcell::MotionDevice> deviceWithSixAxes()
{
    struct Axis {
        double alpha;
        double a;
        double d;
    };
    const Axis axes[6] = {
        { 0.0, 0.0, 0.0 },
        { -vn::math::PI_HALF, 0.15, 0.0 },
        { 0.0, 1.0, 0.0 },
        { -vn::math::PI_HALF, 0.0, 0.5 },
        { vn::math::PI_HALF, 0.0, 0.0 },
        { vn::math::PI_HALF, 0.0, 0.2 },
    };
    const char8_t* const names[7] = { u8"base", u8"l1", u8"l2", u8"l3", u8"l4", u8"l5", u8"l6" };

    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();
    for (const char8_t* name : names) {
        data->links.push_back(std::make_unique<vn::robotics::workcell::Link>(vn::String(name)));
    }
    for (int index = 0; index < 6; ++index) {
        auto joint =
          std::make_unique<vn::robotics::workcell::Joint>(vn::robotics::kinematics::FrameType::RevoluteJoint);
        joint->setName(vn::String(u8"j") + vn::String::number(index + 1));
        joint->setParentLink(data->links[static_cast<std::size_t>(index)].get());
        joint->setChildLink(data->links[static_cast<std::size_t>(index) + 1].get());
        joint->setDofInfos({ mdhDof(axes[index].alpha, axes[index].a, axes[index].d) });
        data->joints.push_back(std::move(joint));
    }

    auto device = std::make_unique<vn::robotics::workcell::MotionDevice>(vn::String(u8"six"));
    device->init(std::move(data));
    return device;
}

} // namespace

TEST(RobotStudioKitTest, TheSupportedExtensionsNameTheTwoDoors)
{
    const auto device = robotstudio::kit::deviceExtensions();
    ASSERT_EQ(1u, device.size());
    EXPECT_TRUE(vn::String(u8"rsdev") == device[0]) << "the product's device package is the only device door";

    const auto workcell = robotstudio::kit::workcellExtensions();
    ASSERT_EQ(1u, workcell.size());
    EXPECT_TRUE(vn::String(u8"rscell") == workcell[0]) << "the product's workcell package is the only scene door";
}

TEST(RobotStudioKitTest, TheSaveFormatsAreThePackageAndNotTheReadOnlyLooseForm)
{
    // A save produces the product package only, and both the writer and the save-as picker read this one list.
    const auto device = robotstudio::kit::deviceSaveExtensions();
    ASSERT_EQ(1u, device.size());
    EXPECT_TRUE(vn::String(u8"rsdev") == device[0]);

    const auto workcell = robotstudio::kit::workcellSaveExtensions();
    ASSERT_EQ(1u, workcell.size());
    EXPECT_TRUE(vn::String(u8"rscell") == workcell[0]);
}

TEST(RobotStudioKitTest, ReadingAMissingFileAnswersAReason)
{
    const auto read = robotstudio::kit::readDeviceFile(std::filesystem::temp_directory_path() / "robotstudio-missing.rsdev");
    EXPECT_EQ(nullptr, read.device.get());
    EXPECT_FALSE(read.reason.empty());

    const auto scene = robotstudio::kit::readWorkcellFile(std::filesystem::temp_directory_path() / "robotstudio-missing.rscell");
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
    const std::filesystem::path path = tempFile("robotstudio-empty.rscell");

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

TEST(RobotStudioKitTest, ACoordinateIsASceneObjectWithOnlyItsNameAndPose)
{
    vn::robotics::workcell::Workcell cell;

    ASSERT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"))).ok);
    auto* const table = cell.findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, table);

    const auto added = robotstudio::kit::addCoordinate(cell, vn::String(u8"pedestal"), table->baseFrame());
    EXPECT_TRUE(added.ok);
    EXPECT_TRUE(added.changed);

    auto* const coordinate = dynamic_cast<vn::robotics::workcell::Coordinate*>(cell.findObject(vn::String(u8"pedestal")));
    ASSERT_NE(nullptr, coordinate) << "a coordinate is a scene object of its own kind";
    EXPECT_EQ(vn::robotics::workcell::SceneObjectKind::Coordinate, coordinate->kind());
    EXPECT_EQ(table, coordinate->parentObject()) << "the mount is the frame tree's, not a stored pointer";

    // It carries no body, so it is counted beside the rigid objects rather than as one.
    const auto summary = robotstudio::kit::sceneSummary(cell);
    EXPECT_EQ(2u, summary.object_count);
    EXPECT_EQ(1u, summary.rigid_count);
    EXPECT_EQ(1u, summary.coordinate_count);
}

TEST(RobotStudioKitTest, ACoordinateRefusesAnEmptyNameATakenNameAndAForeignMount)
{
    vn::robotics::workcell::Workcell cell;
    ASSERT_TRUE(robotstudio::kit::addCoordinate(cell, vn::String(u8"P1")).ok);

    // An empty name is refused here: the name is the whole identity, and the workcell would have accepted it.
    const auto unnamed = robotstudio::kit::addCoordinate(cell, {});
    EXPECT_FALSE(unnamed.ok);
    EXPECT_FALSE(unnamed.reason.empty());

    const auto taken = robotstudio::kit::addCoordinate(cell, vn::String(u8"P1"));
    EXPECT_FALSE(taken.ok);
    EXPECT_FALSE(taken.changed);
    EXPECT_FALSE(taken.reason.empty());

    // A frame of ANOTHER workcell is not a mount point this workcell can see.
    vn::robotics::workcell::Workcell other;
    ASSERT_TRUE(robotstudio::kit::addCoordinate(other, vn::String(u8"foreign")).ok);
    const auto foreign = robotstudio::kit::addCoordinate(cell, vn::String(u8"P2"), other.findObject(vn::String(u8"foreign"))->baseFrame());
    EXPECT_FALSE(foreign.ok);
    EXPECT_FALSE(foreign.reason.empty());

    const auto summary = robotstudio::kit::sceneSummary(cell);
    EXPECT_EQ(1u, summary.object_count) << "each refusal added nothing";
    EXPECT_EQ(1u, summary.coordinate_count);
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

TEST(RobotStudioKitTest, ANewDeviceStartsWithOneBaseLink)
{
    const auto device = newRobot(vn::String(u8"fresh"));
    ASSERT_NE(nullptr, device.get());
    EXPECT_TRUE(device->isValid());
    EXPECT_TRUE(vn::String(u8"fresh") == device->name());
    EXPECT_TRUE(vn::String(u8"fresh") == device->metadata().name);
    EXPECT_EQ(vn::robotics::workcell::DeviceKind::Manipulator, device->deviceKind());

    ASSERT_EQ(1u, device->links().size());
    EXPECT_TRUE(vn::String(u8"base") == device->links().front()->name());
    EXPECT_TRUE(device->joints().empty());
    EXPECT_EQ(0u, device->getNumEnds()) << "a definition without joints has no chain, and so no end frame";
}

TEST(RobotStudioKitTest, EveryBuildableKindIsOneCatalogueRow)
{
    const std::span<const robotstudio::kit::DeviceKindInfo> kinds = robotstudio::kit::deviceKinds();
    ASSERT_EQ(4u, kinds.size()) << "the reference builder's three buildable motion kinds and the scanner";

    for (std::size_t index = 0; index < kinds.size(); ++index) {
        const robotstudio::kit::DeviceKindInfo& row = kinds[index];
        EXPECT_FALSE(row.id.empty());
        EXPECT_NE(nullptr, row.create);
        EXPECT_EQ(&row, robotstudio::kit::findDeviceKind(row.id)) << "the row is what its id names";

        for (std::size_t other = index + 1; other < kinds.size(); ++other) {
            EXPECT_FALSE(row.id == kinds[other].id) << "two rows answer one id";
            EXPECT_NE(row.kind, kinds[other].kind) << "two rows answer one kind";
        }

        const auto device = row.create(vn::String(u8"fresh"));
        ASSERT_NE(nullptr, device.get()) << row.id.as_std_str();
        EXPECT_EQ(row.kind, device->deviceKind()) << "the row's kind is what the definition stores";
        ASSERT_EQ(1u, device->links().size());
        EXPECT_EQ(vn::String(robotstudio::kit::kBaseLinkName), device->links().front()->name());
        EXPECT_TRUE(device->joints().empty());
    }

    // A kind the product has no factory for is absent rather than refused later: a choice that cannot be built is
    // never offered (2.23).
    EXPECT_EQ(nullptr, robotstudio::kit::findDeviceKind(vn::String(u8"tool")));
    EXPECT_EQ(nullptr, robotstudio::kit::findDeviceKind(vn::String(u8"manipulator ")));
}

TEST(RobotStudioKitTest, ALinkIsAppendedWithTheJointThatCarriesIt)
{
    auto device = newRobot(vn::String(u8"robot"));

    robotstudio::kit::LinkSpec spec{ .name  = vn::String(u8"shoulder"),
                                     .parent = vn::String(u8"base"),
                                     .joint  = robotstudio::kit::LinkJoint::Revolute,
                                     .axis   = vn::math::Vec3d(0.0, 1.0, 0.0),
                                     .offset = vn::math::Vec3d(0.0, 0.0, 100.0),
                                     .lower  = -1.0,
                                     .upper  = 1.0 };
    auto edit = robotstudio::kit::addLink(*device, spec);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.reason.empty());
    EXPECT_EQ(1u, device->links().size()) << "the edit produces a new definition; the live one is untouched";

    device->init(std::move(edit.definition));
    ASSERT_EQ(2u, device->links().size());
    ASSERT_EQ(1u, device->joints().size());
    EXPECT_TRUE(vn::String(u8"shoulder") == device->links().back()->name());

    const auto* joint = device->joints().front();
    ASSERT_NE(nullptr, joint);
    EXPECT_TRUE(vn::String(u8"joint_shoulder") == joint->name());
    EXPECT_EQ(vn::robotics::kinematics::FrameType::RevoluteJoint, joint->frameType());
    ASSERT_EQ(1u, joint->dofInfos().size());
    EXPECT_DOUBLE_EQ(1.0, joint->dofInfos()[0].axis.y);
    EXPECT_DOUBLE_EQ(-1.0, joint->dofInfos()[0].lower);
    EXPECT_DOUBLE_EQ(1.0, joint->dofInfos()[0].upper);
    EXPECT_EQ(device->links().front(), joint->parentLink());
    EXPECT_EQ(device->links().back(), joint->childLink());

    vn::robotics::kinematics::State state;
    state.setup(device->baseFrame());
    const auto pose = vn::robotics::kinematics::Frame::frameInFrame(joint, device->baseFrame(), state);
    EXPECT_NEAR(0.0, pose.translation.x, 1.0e-12);
    EXPECT_NEAR(0.0, pose.translation.y, 1.0e-12);
    EXPECT_NEAR(100.0, pose.translation.z, 1.0e-12) << "the offset places the joint in the parent link's base frame";

    const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(device.get());
    ASSERT_NE(nullptr, motion);
    ASSERT_EQ(1u, motion->lowerBounds().size());
    EXPECT_DOUBLE_EQ(-1.0, motion->lowerBounds()[0]);
    EXPECT_DOUBLE_EQ(1.0, motion->upperBounds()[0]);
}

TEST(RobotStudioKitTest, ARefusedLinkEditAnswersAndChangesNothing)
{
    auto device = newRobot(vn::String(u8"robot"));
    auto first  = robotstudio::kit::addLink(*device, { .name = vn::String(u8"a"), .parent = vn::String(u8"base") });
    ASSERT_NE(nullptr, first.definition.get()) << first.reason.as_std_str();
    device->init(std::move(first.definition));

    const auto duplicate = robotstudio::kit::addLink(*device, { .name = vn::String(u8"a"), .parent = vn::String(u8"base") });
    EXPECT_EQ(nullptr, duplicate.definition.get());
    EXPECT_FALSE(duplicate.reason.empty());

    const auto unknown = robotstudio::kit::addLink(*device, { .name = vn::String(u8"b"), .parent = vn::String(u8"nope") });
    EXPECT_EQ(nullptr, unknown.definition.get());

    const auto same_joint = robotstudio::kit::addLink(
      *device, { .name = vn::String(u8"b"), .parent = vn::String(u8"base"), .joint_name = vn::String(u8"joint_a") });
    EXPECT_EQ(nullptr, same_joint.definition.get());

    const auto unnamed = robotstudio::kit::addLink(*device, { .name = {}, .parent = vn::String(u8"base") });
    EXPECT_EQ(nullptr, unnamed.definition.get());

    const auto second_base = robotstudio::kit::addLink(*device, { .name = vn::String(u8"b") });
    EXPECT_EQ(nullptr, second_base.definition.get()) << "a definition with links has exactly one base link";

    const auto axisless = robotstudio::kit::addLink(
      *device, { .name  = vn::String(u8"b"),
                 .parent = vn::String(u8"base"),
                 .joint  = robotstudio::kit::LinkJoint::Prismatic,
                 .axis   = {} });
    EXPECT_EQ(nullptr, axisless.definition.get());

    EXPECT_EQ(2u, device->links().size()) << "no refusal touched the live definition";
    EXPECT_EQ(1u, device->joints().size());
}

TEST(RobotStudioKitTest, RenamingALinkKeepsItsJointAndRefusesATakenName)
{
    auto device = newRobot(vn::String(u8"robot"));
    auto first  = robotstudio::kit::addLink(*device, { .name = vn::String(u8"a"), .parent = vn::String(u8"base") });
    ASSERT_NE(nullptr, first.definition.get()) << first.reason.as_std_str();
    device->init(std::move(first.definition));

    auto edit = robotstudio::kit::renameLink(*device, vn::String(u8"a"), vn::String(u8"upper"));
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));

    ASSERT_EQ(2u, device->links().size());
    EXPECT_TRUE(vn::String(u8"upper") == device->links().back()->name());
    ASSERT_EQ(1u, device->joints().size());
    EXPECT_TRUE(vn::String(u8"joint_a") == device->joints().front()->name())
      << "a frame keeps the name it was created with; it does not follow the link's rename";

    const auto same = robotstudio::kit::renameLink(*device, vn::String(u8"upper"), vn::String(u8"upper"));
    EXPECT_NE(nullptr, same.definition.get());
    EXPECT_FALSE(same.changed) << "stating the current name is not an edit";

    const auto taken = robotstudio::kit::renameLink(*device, vn::String(u8"upper"), vn::String(u8"base"));
    EXPECT_EQ(nullptr, taken.definition.get());
    EXPECT_FALSE(taken.reason.empty());

    const auto unknown = robotstudio::kit::renameLink(*device, vn::String(u8"nope"), vn::String(u8"x"));
    EXPECT_EQ(nullptr, unknown.definition.get());
}

TEST(RobotStudioKitTest, RemovingALinkTakesItsJointAndRefusesTheBaseAndAParent)
{
    auto device = newRobot(vn::String(u8"robot"));
    auto a      = robotstudio::kit::addLink(*device, { .name = vn::String(u8"a"), .parent = vn::String(u8"base") });
    ASSERT_NE(nullptr, a.definition.get()) << a.reason.as_std_str();
    device->init(std::move(a.definition));
    auto b = robotstudio::kit::addLink(*device, { .name = vn::String(u8"b"), .parent = vn::String(u8"a") });
    ASSERT_NE(nullptr, b.definition.get()) << b.reason.as_std_str();
    device->init(std::move(b.definition));

    const auto parent = robotstudio::kit::removeLink(*device, vn::String(u8"a"));
    EXPECT_EQ(nullptr, parent.definition.get()) << "a link with children is refused until they are removed";
    EXPECT_FALSE(parent.reason.empty());

    const auto base = robotstudio::kit::removeLink(*device, vn::String(u8"base"));
    EXPECT_EQ(nullptr, base.definition.get());
    EXPECT_FALSE(base.reason.empty());

    auto leaf = robotstudio::kit::removeLink(*device, vn::String(u8"b"));
    ASSERT_NE(nullptr, leaf.definition.get()) << leaf.reason.as_std_str();
    EXPECT_TRUE(leaf.changed);
    device->init(std::move(leaf.definition));

    ASSERT_EQ(2u, device->links().size());
    ASSERT_EQ(1u, device->joints().size()) << "the joint that carried the removed link left with it";
    EXPECT_TRUE(vn::String(u8"a") == device->links().back()->name());
    EXPECT_TRUE(vn::String(u8"joint_a") == device->joints().front()->name());
}

TEST(RobotStudioKitTest, ALinkCollisionBodyIsCreatedFromOnePrimitiveAndRemovedByIndex)
{
    auto device = newRobot(vn::String(u8"robot"));

    const robotstudio::kit::ShapeBuildResult box = primitiveShape(vn::models::Box::desc(), 120.0, 60.0, 30.0);
    ASSERT_TRUE(box) << box.reason.as_std_str();

    robotstudio::kit::GeometryPlacement placement;
    placement.offset_mm    = vn::math::Vec3d(5.0, 0.0, -2.0);
    placement.rotation_deg = vn::math::Vec3d(0.0, 90.0, 0.0);

    auto box_edit = robotstudio::kit::addLinkCollision(*device, vn::String(u8"base"), box.shape, placement);
    ASSERT_NE(nullptr, box_edit.definition.get()) << box_edit.reason.as_std_str();
    EXPECT_TRUE(box_edit.changed);
    ASSERT_FALSE(device->links().empty());
    EXPECT_EQ(0u, device->links().front()->collisions().size())
      << "the edit produces a new definition; the live one is untouched";

    device->init(std::move(box_edit.definition));
    ASSERT_EQ(1u, device->links().front()->collisions().size());
    const vn::robotics::workcell::Collision& collision = device->links().front()->collisions().front();
    ASSERT_NE(nullptr, collision.shape().get());
    EXPECT_EQ(vn::models::ShapeType::Box, collision.shape()->shapeType());

    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*collision.shape());
    ASSERT_TRUE(size.has_value()) << "the read half states the geometry the create wrote";
    EXPECT_NEAR(120.0, size->x, 1.0e-6);
    EXPECT_NEAR(60.0, size->y, 1.0e-6);
    EXPECT_NEAR(30.0, size->z, 1.0e-6);

    const robotstudio::kit::GeometryPlacement read = robotstudio::kit::geometryPlacement(collision.tf());
    EXPECT_NEAR(5.0, read.offset_mm.x, 1.0e-6);
    EXPECT_NEAR(-2.0, read.offset_mm.z, 1.0e-6);
    EXPECT_NEAR(90.0, read.rotation_deg.y, 1.0e-6) << "the placement is the joint form's extrinsic-XYZ convention";

    // THE SAME SHAPE AND PLACEMENT IN THE OTHER SLOT: visual creation is the collision rule with a different list.
    auto visual_edit = robotstudio::kit::addLinkVisual(*device, vn::String(u8"base"), box.shape, placement);
    ASSERT_NE(nullptr, visual_edit.definition.get()) << visual_edit.reason.as_std_str();
    device->init(std::move(visual_edit.definition));
    ASSERT_EQ(1u, device->links().front()->visuals().size());
    EXPECT_EQ(vn::models::ShapeType::Box, device->links().front()->visuals().front().shape()->shapeType());
    auto removed_visual = robotstudio::kit::removeLinkVisual(*device, vn::String(u8"base"), 0);
    ASSERT_NE(nullptr, removed_visual.definition.get()) << removed_visual.reason.as_std_str();
    device->init(std::move(removed_visual.definition));
    EXPECT_TRUE(device->links().front()->visuals().empty());

    const robotstudio::kit::ShapeBuildResult cylinder = primitiveShape(vn::models::Cylinder::desc(), 30.0, 200.0);
    ASSERT_TRUE(cylinder) << cylinder.reason.as_std_str();
    auto cylinder_edit = robotstudio::kit::addLinkCollision(*device, vn::String(u8"base"), cylinder.shape, {});
    ASSERT_NE(nullptr, cylinder_edit.definition.get()) << cylinder_edit.reason.as_std_str();
    device->init(std::move(cylinder_edit.definition));

    const robotstudio::kit::ShapeBuildResult sphere = primitiveShape(vn::models::Sphere::desc(), 25.0);
    ASSERT_TRUE(sphere) << sphere.reason.as_std_str();
    auto sphere_edit = robotstudio::kit::addLinkCollision(*device, vn::String(u8"base"), sphere.shape, {});
    ASSERT_NE(nullptr, sphere_edit.definition.get()) << sphere_edit.reason.as_std_str();
    device->init(std::move(sphere_edit.definition));
    ASSERT_EQ(3u, device->links().front()->collisions().size());
    EXPECT_EQ(vn::models::ShapeType::Cylinder, device->links().front()->collisions()[1].shape()->shapeType());
    EXPECT_EQ(vn::models::ShapeType::Sphere, device->links().front()->collisions()[2].shape()->shapeType());

    // A refusal answers its sentence and leaves the live definition as it was.
    const auto unknown =
      robotstudio::kit::addLinkCollision(*device, vn::String(u8"nope"), box.shape, {});
    EXPECT_EQ(nullptr, unknown.definition.get());
    EXPECT_FALSE(unknown.reason.empty());

    // A dimension the row reads must be positive; the build is the one place that refuses it.
    const robotstudio::kit::ShapeBuildResult flat = primitiveShape(vn::models::Box::desc(), 10.0, 0.0, 10.0);
    EXPECT_FALSE(flat) << "a dimension the shape reads must be positive";
    EXPECT_FALSE(flat.reason.empty());

    const auto out_of_range = robotstudio::kit::removeLinkCollision(*device, vn::String(u8"base"), 7);
    EXPECT_EQ(nullptr, out_of_range.definition.get());
    EXPECT_FALSE(out_of_range.reason.empty());
    EXPECT_EQ(3u, device->links().front()->collisions().size());

    // Removal addresses the panel's row: the middle body leaves, the others stay in order.
    auto removed = robotstudio::kit::removeLinkCollision(*device, vn::String(u8"base"), 1);
    ASSERT_NE(nullptr, removed.definition.get()) << removed.reason.as_std_str();
    EXPECT_TRUE(removed.changed);
    device->init(std::move(removed.definition));
    const auto& bodies = device->links().front()->collisions();
    ASSERT_EQ(2u, bodies.size());
    EXPECT_EQ(vn::models::ShapeType::Box, bodies[0].shape()->shapeType());
    EXPECT_EQ(vn::models::ShapeType::Sphere, bodies[1].shape()->shapeType());
}

TEST(RobotStudioKitTest, ASceneRigidObjectTakesCollisionBodiesAndADeviceIsRefused)
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    auto part = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"));
    vn::robotics::workcell::Visual visual;
    visual.setShape(vn::make_intrusive<vn::models::Box>(1.0f, 1.0f, 1.0f));
    part->visuals().push_back(visual);
    ASSERT_TRUE(robotstudio::kit::addRigidObject(*cell, std::move(part)).ok);

    const robotstudio::kit::ShapeBuildResult cylinder = primitiveShape(vn::models::Cylinder::desc(), 20.0, 100.0);
    ASSERT_TRUE(cylinder) << cylinder.reason.as_std_str();

    const auto added =
      robotstudio::kit::addObjectCollision(*cell, vn::String(u8"part"), cylinder.shape, {});
    ASSERT_TRUE(added.ok) << added.reason.as_std_str();
    EXPECT_TRUE(added.changed);

    auto* object = dynamic_cast<vn::robotics::workcell::RigidObject*>(cell->findObject(vn::String(u8"part")));
    ASSERT_NE(nullptr, object);
    ASSERT_EQ(1u, object->collisions().size());
    EXPECT_EQ(vn::models::ShapeType::Cylinder, object->collisions().front().shape()->shapeType());

    // The visual slot is the same rule: one shape and placement, appended to the other list.
    const robotstudio::kit::ShapeBuildResult box = primitiveShape(vn::models::Box::desc(), 50.0, 50.0, 50.0);
    ASSERT_TRUE(box) << box.reason.as_std_str();
    const auto visual_added = robotstudio::kit::addObjectVisual(*cell, vn::String(u8"part"), box.shape, {});
    ASSERT_TRUE(visual_added.ok) << visual_added.reason.as_std_str();
    ASSERT_EQ(2u, object->visuals().size());
    const auto visual_removed = robotstudio::kit::removeObjectVisual(*cell, vn::String(u8"part"), 1);
    EXPECT_TRUE(visual_removed.ok);
    EXPECT_EQ(1u, object->visuals().size());

    // A device is a scene object, but its links' bodies are its definition's: the scene verb refuses it.
    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, kind);
    std::unique_ptr<vn::robotics::workcell::Device> device = kind->create(vn::String(u8"robot"));
    ASSERT_NE(nullptr, device.get());
    ASSERT_NE(nullptr, cell->addObject(std::move(device)));

    const auto refused = robotstudio::kit::addObjectCollision(*cell, vn::String(u8"robot"), box.shape, {});
    EXPECT_FALSE(refused.ok);
    EXPECT_FALSE(refused.reason.empty());

    const auto unknown =
      robotstudio::kit::addObjectCollision(*cell, vn::String(u8"nope"), box.shape, {});
    EXPECT_FALSE(unknown.ok);

    // Removal addresses the index a surface lists.
    const auto removed = robotstudio::kit::removeObjectCollision(*cell, vn::String(u8"part"), 0);
    EXPECT_TRUE(removed.ok);
    EXPECT_TRUE(removed.changed);
    EXPECT_TRUE(object->collisions().empty());

    const auto out_of_range = robotstudio::kit::removeObjectCollision(*cell, vn::String(u8"part"), 3);
    EXPECT_FALSE(out_of_range.ok);
}

TEST(RobotStudioKitTest, AReplacedBodyKeepsItsRowAndAVisualKeepsItsMaterial)
{
    // A DEVICE whose base link carries two collision bodies and one visual bound to the library's `red`: a replacement
    // has a neighbour to keep in place and a material to keep bound.
    auto device = deviceWithMaterials();
    const robotstudio::kit::ShapeBuildResult box    = primitiveShape(vn::models::Box::desc(), 100.0, 60.0, 40.0);
    const robotstudio::kit::ShapeBuildResult sphere = primitiveShape(vn::models::Sphere::desc(), 25.0);
    ASSERT_TRUE(box) << box.reason.as_std_str();
    ASSERT_TRUE(sphere) << sphere.reason.as_std_str();

    auto added = robotstudio::kit::addLinkCollision(*device, vn::String(u8"base"), box.shape, {});
    ASSERT_NE(nullptr, added.definition.get()) << added.reason.as_std_str();
    device->init(std::move(added.definition));
    added = robotstudio::kit::addLinkCollision(*device, vn::String(u8"base"), sphere.shape, {});
    ASSERT_NE(nullptr, added.definition.get()) << added.reason.as_std_str();
    device->init(std::move(added.definition));
    ASSERT_EQ(2u, device->links().front()->collisions().size());

    ASSERT_EQ(1u, device->links().front()->visuals().size());
    const auto material = device->links().front()->visuals().front().material();
    ASSERT_NE(nullptr, material.get());

    robotstudio::kit::GeometryPlacement placement;
    placement.offset_mm    = vn::math::Vec3d(10.0, 0.0, 0.0);
    placement.rotation_deg = vn::math::Vec3d(0.0, 0.0, 45.0);

    const robotstudio::kit::ShapeBuildResult taller = primitiveShape(vn::models::Box::desc(), 200.0, 30.0, 10.0);
    ASSERT_TRUE(taller) << taller.reason.as_std_str();

    auto replaced = robotstudio::kit::setLinkCollision(*device, vn::String(u8"base"), 0, taller.shape, placement);
    ASSERT_NE(nullptr, replaced.definition.get()) << replaced.reason.as_std_str();
    EXPECT_TRUE(replaced.changed);
    EXPECT_EQ(2u, device->links().front()->collisions().size())
      << "the edit produces a new definition; the live one keeps both bodies";
    device->init(std::move(replaced.definition));

    const auto& bodies = device->links().front()->collisions();
    ASSERT_EQ(2u, bodies.size()) << "a replacement edits one row, it does not append";
    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*bodies[0].shape());
    ASSERT_TRUE(size.has_value());
    EXPECT_NEAR(200.0, size->x, 1.0e-6);
    EXPECT_NEAR(30.0, size->y, 1.0e-6);
    EXPECT_NEAR(10.0, size->z, 1.0e-6);
    const robotstudio::kit::GeometryPlacement read = robotstudio::kit::geometryPlacement(bodies[0].tf());
    EXPECT_NEAR(10.0, read.offset_mm.x, 1.0e-6);
    EXPECT_NEAR(45.0, read.rotation_deg.z, 1.0e-6);
    EXPECT_EQ(vn::models::ShapeType::Sphere, bodies[1].shape()->shapeType())
      << "the row after the replaced one keeps its place";

    // The same geometry again states what the body already holds: the caller must not install it.
    auto again = robotstudio::kit::setLinkCollision(*device, vn::String(u8"base"), 0, taller.shape, placement);
    ASSERT_NE(nullptr, again.definition.get()) << again.reason.as_std_str();
    EXPECT_FALSE(again.changed) << "a replacement that states what the body holds answers unchanged";

    // A row the body does not have, and a link the definition does not have, are refused and change nothing.
    const auto out_of_range =
      robotstudio::kit::setLinkCollision(*device, vn::String(u8"base"), 7, taller.shape, placement);
    EXPECT_EQ(nullptr, out_of_range.definition.get());
    EXPECT_FALSE(out_of_range.reason.empty());
    const auto unknown = robotstudio::kit::setLinkCollision(*device, vn::String(u8"nope"), 0, taller.shape, placement);
    EXPECT_EQ(nullptr, unknown.definition.get());

    // THE VISUAL SLOT: the shape is replaced and the library entry it draws with survives.
    auto visual_replaced = robotstudio::kit::setLinkVisual(*device, vn::String(u8"base"), 0, taller.shape, placement);
    ASSERT_NE(nullptr, visual_replaced.definition.get()) << visual_replaced.reason.as_std_str();
    EXPECT_TRUE(visual_replaced.changed);
    device->init(std::move(visual_replaced.definition));

    const auto& visuals = device->links().front()->visuals();
    ASSERT_EQ(1u, visuals.size());
    EXPECT_EQ(vn::models::ShapeType::Box, visuals.front().shape()->shapeType());
    EXPECT_EQ(material.get(), visuals.front().material().get()) << "a replacement never unbinds the material";
    EXPECT_TRUE(visuals.front().materialName() == vn::String(u8"red"));
}

TEST(RobotStudioKitTest, ASceneObjectBodyIsReplacedInPlace)
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    auto part = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"));
    vn::robotics::workcell::Visual visual;
    visual.setShape(vn::make_intrusive<vn::models::Box>(1.0f, 1.0f, 1.0f));
    part->visuals().push_back(visual);
    ASSERT_TRUE(robotstudio::kit::addRigidObject(*cell, std::move(part)).ok);

    const robotstudio::kit::ShapeBuildResult cylinder = primitiveShape(vn::models::Cylinder::desc(), 20.0, 100.0);
    const robotstudio::kit::ShapeBuildResult box      = primitiveShape(vn::models::Box::desc(), 50.0, 40.0, 30.0);
    const robotstudio::kit::ShapeBuildResult sphere   = primitiveShape(vn::models::Sphere::desc(), 12.0);
    ASSERT_TRUE(cylinder) << cylinder.reason.as_std_str();
    ASSERT_TRUE(box) << box.reason.as_std_str();
    ASSERT_TRUE(sphere) << sphere.reason.as_std_str();

    ASSERT_TRUE(robotstudio::kit::addObjectCollision(*cell, vn::String(u8"part"), cylinder.shape, {}).ok);
    ASSERT_TRUE(robotstudio::kit::addObjectCollision(*cell, vn::String(u8"part"), box.shape, {}).ok);

    auto* object = dynamic_cast<vn::robotics::workcell::RigidObject*>(cell->findObject(vn::String(u8"part")));
    ASSERT_NE(nullptr, object);
    ASSERT_EQ(2u, object->collisions().size());

    const auto replaced = robotstudio::kit::setObjectCollision(*cell, vn::String(u8"part"), 0, sphere.shape, {});
    ASSERT_TRUE(replaced.ok) << replaced.reason.as_std_str();
    EXPECT_TRUE(replaced.changed);
    ASSERT_EQ(2u, object->collisions().size());
    EXPECT_EQ(vn::models::ShapeType::Sphere, object->collisions()[0].shape()->shapeType());
    EXPECT_EQ(vn::models::ShapeType::Box, object->collisions()[1].shape()->shapeType())
      << "the other row keeps its place";

    // A device is refused: its link bodies belong to its definition, never to the scene (`2.33`).
    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, kind);
    ASSERT_NE(nullptr, cell->addObject(kind->create(vn::String(u8"robot"))));
    EXPECT_FALSE(robotstudio::kit::setObjectCollision(*cell, vn::String(u8"robot"), 0, sphere.shape, {}).ok);

    const auto out_of_range = robotstudio::kit::setObjectCollision(*cell, vn::String(u8"part"), 5, sphere.shape, {});
    EXPECT_FALSE(out_of_range.ok);
}

TEST(RobotStudioKitTest, ADeviceJoinsASceneAndATakenNameIsRefused)
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    const auto added = robotstudio::kit::addDevice(*cell, newRobot(vn::String(u8"robot")));
    EXPECT_TRUE(added.ok) << added.reason.as_std_str();
    EXPECT_TRUE(added.changed);

    auto* object = cell->findObject(vn::String(u8"robot"));
    ASSERT_NE(nullptr, object) << "a device joins the scene as an object";
    EXPECT_NE(nullptr, dynamic_cast<vn::robotics::workcell::Device*>(object))
      << "the workcell owns the device instance and its frame tree poses it";
    EXPECT_EQ(1u, cell->objects().size());

    // A second device of the same name is refused, and the scene keeps what it had.
    const auto refused = robotstudio::kit::addDevice(*cell, newRobot(vn::String(u8"robot")));
    EXPECT_FALSE(refused.ok);
    EXPECT_FALSE(refused.reason.empty());
    EXPECT_EQ(1u, cell->objects().size());

    // A mount frame places it through the same mount rule a rigid object uses.
    auto holder = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"));
    vn::robotics::workcell::Visual holder_visual;
    holder_visual.setShape(vn::make_intrusive<vn::models::Box>(1.0f, 1.0f, 1.0f));
    holder->visuals().push_back(holder_visual);
    ASSERT_TRUE(robotstudio::kit::addRigidObject(*cell, std::move(holder)).ok);
    auto* table = cell->findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, table);

    const auto mounted = robotstudio::kit::addDevice(*cell, newRobot(vn::String(u8"mounted")), table->baseFrame());
    ASSERT_TRUE(mounted.ok) << mounted.reason.as_std_str();
    EXPECT_EQ(table, cell->findObject(vn::String(u8"mounted"))->parentObject());

    // Nothing to add is refused rather than reported as a change.
    EXPECT_FALSE(robotstudio::kit::addDevice(*cell, nullptr).ok);
}

TEST(RobotStudioKitTest, EveryGeometryKindIsOneRowAndTheModelClassIsItsIdentity)
{
    const std::span<const robotstudio::kit::GeometryTypeInfo> rows = robotstudio::kit::geometryTypes();
    ASSERT_EQ(6u, rows.size());

    for (const robotstudio::kit::GeometryTypeInfo& row : rows) {
        EXPECT_NE(nullptr, row.type) << "a row is keyed by the model's own descriptor";
        EXPECT_FALSE(row.token.empty()) << "a row a surface may offer has one token";
        EXPECT_NE(nullptr, row.create);
        EXPECT_EQ(&row, robotstudio::kit::geometryTypeOf(row.type))
          << "the descriptor and the row are one fact, stated in one home";
        EXPECT_EQ(&row, robotstudio::kit::geometryTypeFromToken(row.token));
    }

    EXPECT_TRUE(rows[0].token == vn::String(u8"box"));
    EXPECT_TRUE(rows[1].token == vn::String(u8"cylinder"));
    EXPECT_TRUE(rows[2].token == vn::String(u8"sphere"));
    EXPECT_TRUE(rows[3].token == vn::String(u8"cone"));
    EXPECT_TRUE(rows[4].token == vn::String(u8"ellipsoid"));
    EXPECT_TRUE(rows[5].token == vn::String(u8"mesh"));
    EXPECT_FALSE(rows[5].file_extensions.empty()) << "a file row states the picker's extensions";
    EXPECT_EQ(0u, rows[5].dimensions) << "a file row reads no size";

    // Every primitive row states the dimensions it creates from and reads back.
    const auto cone = primitiveShape(vn::models::Cone::desc(), 0.25, 0.5);
    ASSERT_NE(nullptr, cone.shape.get()) << cone.reason.as_std_str();
    const std::optional<vn::math::Vec3d> cone_size = robotstudio::kit::geometrySize(*cone.shape);
    ASSERT_TRUE(cone_size.has_value());
    EXPECT_DOUBLE_EQ(0.25, cone_size->x);
    EXPECT_DOUBLE_EQ(0.5, cone_size->y);

    const auto ellipsoid = primitiveShape(vn::models::Ellipsoid::desc(), 0.1, 0.2, 0.3);
    ASSERT_NE(nullptr, ellipsoid.shape.get()) << ellipsoid.reason.as_std_str();
    const std::optional<vn::math::Vec3d> ellipsoid_size = robotstudio::kit::geometrySize(*ellipsoid.shape);
    ASSERT_TRUE(ellipsoid_size.has_value());
    // A primitive stores floats, so the read-back is compared at that precision.
    EXPECT_NEAR(0.1, ellipsoid_size->x, 1.0e-6);
    EXPECT_NEAR(0.2, ellipsoid_size->y, 1.0e-6);
    EXPECT_NEAR(0.3, ellipsoid_size->z, 1.0e-6);

    // A stored TriangleMesh belongs to the Mesh row; a row with no dimensions states no size.
    auto mesh = vn::make_intrusive<vn::models::TriangleMesh>();
    EXPECT_EQ(&rows[5], robotstudio::kit::geometryTypeOfShape(*mesh));
    EXPECT_FALSE(robotstudio::kit::geometrySize(*mesh).has_value());

    // The table is the CREATE vocabulary, not the model family: a class it cannot make has no row.
    EXPECT_EQ(nullptr, robotstudio::kit::geometryTypeOf(vn::models::PointCloud::desc()));
    EXPECT_EQ(nullptr, robotstudio::kit::geometryTypeFromToken(vn::String(u8"point_cloud")));
}

TEST(RobotStudioKitTest, AMetadataEditStoresEveryFieldAndDetectsANoOp)
{
    auto device = newRobot(vn::String(u8"robot"));

    vn::robotics::workcell::DeviceMetadata metadata = device->metadata();
    metadata.id                 = vn::String(u8"0f8fad5b-d9cb-469f-a165-70867728950e");
    metadata.name               = vn::String(u8"R-2000");
    metadata.description        = vn::String(u8"a test definition");
    metadata.sn                 = vn::String(u8"SN-1");
    metadata.manufacturer       = vn::String(u8"Vine");
    metadata.author             = vn::String(u8"dev@vine.example");
    metadata.model              = vn::String(u8"R-2000/6");
    metadata.version            = vn::String(u8"3");
    metadata.create_time        = vn::String(u8"2026-12-10T09:00:00Z");
    metadata.modified_time      = vn::String(u8"2026-12-10T10:00:00Z");
    metadata.ik_solver_type     = vn::robotics::kinematics::IKSolverType::None;

    robotstudio::kit::DefinitionEditResult edit = robotstudio::kit::setMetadata(*device, metadata);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));

    const vn::robotics::workcell::DeviceMetadata& stored = device->metadata();
    EXPECT_TRUE(stored.id == metadata.id);
    EXPECT_TRUE(stored.name == metadata.name);
    EXPECT_TRUE(stored.description == metadata.description);
    EXPECT_TRUE(stored.sn == metadata.sn);
    EXPECT_TRUE(stored.manufacturer == metadata.manufacturer);
    EXPECT_TRUE(stored.author == metadata.author);
    EXPECT_TRUE(stored.model == metadata.model);
    EXPECT_TRUE(stored.version == metadata.version);
    EXPECT_TRUE(stored.create_time == metadata.create_time);
    EXPECT_TRUE(stored.modified_time == metadata.modified_time) << "a timestamp the caller states is content too";
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::None, stored.ik_solver_type);

    const robotstudio::kit::DefinitionEditResult again = robotstudio::kit::setMetadata(*device, metadata);
    ASSERT_NE(nullptr, again.definition.get()) << again.reason.as_std_str();
    EXPECT_FALSE(again.changed) << "re-stating the metadata is not an edit";
}

TEST(RobotStudioKitTest, ARecordedIkSolverIsAppliedWhenADefinitionIsInstalled)
{
    auto device = deviceWithSixAxes();
    ASSERT_NE(nullptr, device->kinematics());
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Iterative, device->kinematics()->ikSolverType())
      << "a fresh definition states the default";

    vn::robotics::workcell::DeviceMetadata metadata = device->metadata();
    metadata.ik_solver_type                         = vn::robotics::kinematics::IKSolverType::Pieper;
    robotstudio::kit::DefinitionEditResult edit           = robotstudio::kit::setMetadata(*device, metadata);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    device->init(std::move(edit.definition));

    ASSERT_NE(nullptr, device->kinematics());
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Pieper, device->kinematics()->ikSolverType())
      << "the installed definition answers the solver it records, not the default";
    ASSERT_NE(nullptr, device->kinematics()->ikSolver());
    EXPECT_TRUE(device->kinematics()->ikSolver()->isValid());

    // A chain the analytic solver cannot solve is not left without IK: the recorded type is a preference, and the
    // iterative solver is the model's answer (the same rule the loader has always applied).
    auto fixed = deviceWithChain();
    metadata.ik_solver_type = vn::robotics::kinematics::IKSolverType::Pieper;
    robotstudio::kit::DefinitionEditResult fallback = robotstudio::kit::setMetadata(*fixed, metadata);
    ASSERT_NE(nullptr, fallback.definition.get()) << fallback.reason.as_std_str();
    fixed->init(std::move(fallback.definition));
    ASSERT_NE(nullptr, fixed->kinematics());
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Iterative, fixed->kinematics()->ikSolverType());
}

TEST(RobotStudioKitTest, AdditionalParametersAreWrittenAsOneMapAndAnEmptyKeyIsRefused)
{
    auto device = newRobot(vn::String(u8"robot"));

    vn::robotics::workcell::DeviceData::AdditionalParameters parameters{
        { vn::String(u8"vendor"), vn::String(u8"acme") },
        { vn::String(u8"calibration_date"), vn::String(u8"2026-12-10") },
    };
    robotstudio::kit::DefinitionEditResult edit = robotstudio::kit::setAdditionalParameters(*device, parameters);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));
    ASSERT_EQ(2u, device->additionalParameters().size());
    EXPECT_TRUE(device->additionalParameters().at(vn::String(u8"vendor")) == vn::String(u8"acme"));

    const robotstudio::kit::DefinitionEditResult again = robotstudio::kit::setAdditionalParameters(*device, parameters);
    ASSERT_NE(nullptr, again.definition.get()) << again.reason.as_std_str();
    EXPECT_FALSE(again.changed) << "re-stating the map is not an edit";

    // The file writes each entry as `<string name="..."/>`, so an unnamed one cannot be represented.
    vn::robotics::workcell::DeviceData::AdditionalParameters unnamed{ { vn::String{}, vn::String(u8"value") } };
    const robotstudio::kit::DefinitionEditResult refusal = robotstudio::kit::setAdditionalParameters(*device, unnamed);
    EXPECT_EQ(nullptr, refusal.definition.get());
    EXPECT_FALSE(refusal.reason.empty());
    EXPECT_EQ(2u, device->additionalParameters().size()) << "a refused edit changes nothing";
}

TEST(RobotStudioKitTest, AJointEditRewritesPoseAxisAndLimitsAndDetectsANoOp)
{
    auto device = newRobot(vn::String(u8"robot"));
    auto first  = robotstudio::kit::addLink(
      *device, { .name  = vn::String(u8"a"),
                  .parent = vn::String(u8"base"),
                  .joint  = robotstudio::kit::LinkJoint::Revolute,
                  .axis   = vn::math::Vec3d(0.0, 1.0, 0.0),
                  .offset = vn::math::Vec3d(0.0, 0.0, 100.0),
                  .lower  = -1.0,
                  .upper  = 1.0 });
    ASSERT_NE(nullptr, first.definition.get()) << first.reason.as_std_str();
    device->init(std::move(first.definition));

    const auto* joint = device->joints().front();
    ASSERT_NE(nullptr, joint);
    const robotstudio::kit::JointSpec before = robotstudio::kit::jointSpec(*joint);
    EXPECT_DOUBLE_EQ(0.0, before.axis.x);
    EXPECT_DOUBLE_EQ(1.0, before.axis.y);
    EXPECT_DOUBLE_EQ(-1.0, before.lower);
    EXPECT_DOUBLE_EQ(1.0, before.upper);
    EXPECT_DOUBLE_EQ(100.0, before.offset.z);
    EXPECT_NEAR(0.0, before.rotation.x, 1.0e-12);

    robotstudio::kit::JointSpec spec = before;
    spec.axis                        = { 0.0, 0.0, 1.0 };
    spec.lower                       = -2.0;
    spec.upper                       = 2.0;
    spec.velocity_limit              = 1.25;
    spec.acceleration_limit          = 2.5;
    spec.offset                      = { 1.0, 2.0, 3.0 };
    spec.rotation                    = { 10.0, 20.0, 30.0 };

    auto edit = robotstudio::kit::setJoint(*device, vn::String(u8"joint_a"), spec);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));

    const auto* edited  = device->joints().front();
    const auto  written = robotstudio::kit::jointSpec(*edited);
    EXPECT_NEAR(1.0, written.axis.z, 1.0e-12);
    EXPECT_DOUBLE_EQ(-2.0, written.lower);
    EXPECT_DOUBLE_EQ(2.0, written.upper);
    EXPECT_DOUBLE_EQ(1.25, written.velocity_limit);
    EXPECT_DOUBLE_EQ(2.5, written.acceleration_limit);
    EXPECT_NEAR(1.0, written.offset.x, 1.0e-9);
    EXPECT_NEAR(2.0, written.offset.y, 1.0e-9);
    EXPECT_NEAR(3.0, written.offset.z, 1.0e-9);
    EXPECT_NEAR(10.0, written.rotation.x, 1.0e-9);
    EXPECT_NEAR(20.0, written.rotation.y, 1.0e-9);
    EXPECT_NEAR(30.0, written.rotation.z, 1.0e-9);
    EXPECT_EQ(vn::robotics::kinematics::FrameType::RevoluteJoint, edited->frameType())
      << "the joint's type is not part of the edit";

    const auto same = robotstudio::kit::setJoint(*device, vn::String(u8"joint_a"), written);
    EXPECT_NE(nullptr, same.definition.get());
    EXPECT_FALSE(same.changed) << "re-writing the values a joint already has is not an edit";

    robotstudio::kit::JointSpec axisless = written;
    axisless.axis                        = {};
    const auto refused = robotstudio::kit::setJoint(*device, vn::String(u8"joint_a"), axisless);
    EXPECT_EQ(nullptr, refused.definition.get());
    EXPECT_FALSE(refused.reason.empty());
}

TEST(RobotStudioKitTest, AnInvertedLimitPairIsTheSameIntervalStatedBackwards)
{
    auto device = newRobot(vn::String(u8"robot"));
    auto first  = robotstudio::kit::addLink(
      *device, { .name  = vn::String(u8"a"),
                  .parent = vn::String(u8"base"),
                  .joint  = robotstudio::kit::LinkJoint::Revolute,
                  .axis   = vn::math::Vec3d(0.0, 1.0, 0.0),
                  .lower  = -1.0,
                  .upper  = 1.0 });
    ASSERT_NE(nullptr, first.definition.get()) << first.reason.as_std_str();
    device->init(std::move(first.definition));

    robotstudio::kit::JointSpec spec = robotstudio::kit::jointSpec(*device->joints().front());
    spec.lower                       = 0.5;
    spec.upper                       = -0.5;

    auto edit = robotstudio::kit::setJoint(*device, vn::String(u8"joint_a"), spec);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));

    const vn::robotics::kinematics::DofInfo& dof = device->joints().front()->dofInfos().front();
    EXPECT_DOUBLE_EQ(-0.5, dof.lower);
    EXPECT_DOUBLE_EQ(0.5, dof.upper);
    EXPECT_TRUE(dof.isBounded()) << "a stated interval must never become the (0, 0) 'unbounded' sentinel";
}

TEST(RobotStudioKitTest, AJointWithTwoDegreesOfFreedomCannotBeStatedByOneSpec)
{
    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();
    auto base = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"base"));
    auto tip  = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"tip"));
    auto* base_raw = base.get();
    auto* tip_raw  = tip.get();

    auto joint = std::make_unique<vn::robotics::workcell::Joint>(vn::robotics::kinematics::FrameType::PlanarJoint);
    joint->setName(vn::String(u8"planar"));
    joint->setParentLink(base_raw);
    joint->setChildLink(tip_raw);
    vn::robotics::kinematics::DofInfo dof;
    dof.axis = vn::math::Vec3d(1.0, 0.0, 0.0);
    joint->setDofInfos({ dof, dof });

    data->links.push_back(std::move(base));
    data->links.push_back(std::move(tip));
    data->joints.push_back(std::move(joint));

    vn::robotics::workcell::MotionDevice device(vn::String(u8"planar_device"));
    device.init(std::move(data));

    const auto edit = robotstudio::kit::setJoint(device, vn::String(u8"planar"), robotstudio::kit::jointSpec(*device.joints().front()));
    EXPECT_EQ(nullptr, edit.definition.get());
    EXPECT_FALSE(edit.reason.empty());
}

TEST(RobotStudioKitTest, MountingReadsTheWorldFrameAndDetectsANoOpAndACycle)
{
    vn::robotics::workcell::Workcell cell;
    ASSERT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"))).ok);
    auto* table = cell.findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, table);
    ASSERT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part")),
                                                  table->baseFrame())
                  .ok);
    auto* part = cell.findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, part);

    // The parent is already the table's frame: nothing changed, and the caller must not dirty a document for it.
    const auto same = robotstudio::kit::mountObject(cell, *part, table->baseFrame());
    EXPECT_TRUE(same.ok);
    EXPECT_FALSE(same.changed);

    // A null frame means the world, exactly as `addObject` reads it; a null passed through to the workcell would be
    // refused because `changeObjectParent` requires a frame of this workcell.
    const auto to_world = robotstudio::kit::mountObject(cell, *part, nullptr);
    EXPECT_TRUE(to_world.ok);
    EXPECT_TRUE(to_world.changed);
    EXPECT_EQ(nullptr, part->parentObject());

    const auto again = robotstudio::kit::mountObject(cell, *part, nullptr);
    EXPECT_TRUE(again.ok);
    EXPECT_FALSE(again.changed);

    // A cycle is refused: once the table hangs on the part, the part cannot hang on the table.
    ASSERT_TRUE(robotstudio::kit::mountObject(cell, *table, part->baseFrame()).ok);
    const auto cycle = robotstudio::kit::mountObject(cell, *part, table->baseFrame());
    EXPECT_FALSE(cycle.ok);
    EXPECT_FALSE(cycle.changed);
    EXPECT_FALSE(cycle.reason.empty());
}

TEST(RobotStudioKitTest, ASceneObjectIsPlacedInAReferenceFrame)
{
    vn::robotics::workcell::Workcell cell;
    ASSERT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"))).ok);
    vn::robotics::workcell::SceneObject* table = cell.findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, table);
    ASSERT_TRUE(robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part")),
                                                  table->baseFrame())
                  .ok);
    vn::robotics::workcell::SceneObject* part = cell.findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, part);

    vn::robotics::kinematics::State state;
    state.setup(cell.worldFrame());

    // The part hangs on the table at the table's origin; moved in the WORLD frame, the table takes its subtree with it.
    robotstudio::kit::ObjectPose table_pose;
    table_pose.reference    = cell.worldFrame();
    table_pose.offset_mm    = { 100.0, 0.0, 0.0 };
    table_pose.rotation_deg = { 0.0, 0.0, 90.0 };
    const auto moved_table  = robotstudio::kit::setObjectPose(cell, vn::String(u8"table"), table_pose, state);
    EXPECT_TRUE(moved_table.ok) << moved_table.reason.as_std_str();
    EXPECT_TRUE(moved_table.changed);

    const robotstudio::kit::ObjectPose part_world = robotstudio::kit::objectPose(*part, cell.worldFrame(), state);
    EXPECT_NEAR(100.0, part_world.offset_mm.x, 1.0e-9);
    EXPECT_NEAR(0.0, part_world.offset_mm.y, 1.0e-9);
    EXPECT_NEAR(90.0, part_world.rotation_deg.z, 1.0e-9);
    EXPECT_NEAR(0.0, robotstudio::kit::objectPose(*part, table->baseFrame(), state).offset_mm.x, 1.0e-9)
      << "in the table's own frame the part still sits at its origin";

    // A pose stated in the table's frame is the parent-relative transform the package stores.
    robotstudio::kit::ObjectPose part_in_table;
    part_in_table.reference = table->baseFrame();
    part_in_table.offset_mm = { 10.0, 20.0, 30.0 };
    const auto placed       = robotstudio::kit::setObjectPose(cell, vn::String(u8"part"), part_in_table, state);
    EXPECT_TRUE(placed.ok) << placed.reason.as_std_str();
    EXPECT_TRUE(placed.changed);
    EXPECT_NEAR(10.0, part->baseFrame()->fixedTransform().translation.x, 1.0e-9);
    EXPECT_EQ(table, part->parentObject()) << "a placement moves the object, it does not re-mount it";

    // The same numbers again are a no-op: a surface that re-applies its field must not dirty the document.
    const auto again = robotstudio::kit::setObjectPose(cell, vn::String(u8"part"), part_in_table, state);
    EXPECT_TRUE(again.ok);
    EXPECT_FALSE(again.changed);

    // An unknown name and a frame of ANOTHER workcell are refused with a sentence.
    const auto unknown = robotstudio::kit::setObjectPose(cell, vn::String(u8"nothing"), table_pose, state);
    EXPECT_FALSE(unknown.ok);
    EXPECT_FALSE(unknown.reason.empty());

    vn::robotics::workcell::Workcell other;
    ASSERT_TRUE(robotstudio::kit::addRigidObject(other, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"foreign"))).ok);
    robotstudio::kit::ObjectPose foreign_pose;
    foreign_pose.reference = other.findObject(vn::String(u8"foreign"))->baseFrame();
    const auto foreign     = robotstudio::kit::setObjectPose(cell, vn::String(u8"part"), foreign_pose, state);
    EXPECT_FALSE(foreign.ok);
    EXPECT_FALSE(foreign.reason.empty());
}

TEST(RobotStudioKitTest, APoseStatedInAMovingFrameIsReadAtTheCurrentState)
{
    auto device = newRobot(vn::String(u8"robot"));
    ASSERT_NE(nullptr, device.get());
    // The catalogue starts a motion kind with a base link and no joint; one revolute joint gives the definition a
    // frame that moves with the scene's state.
    auto grown = robotstudio::kit::addLink(*device, { .name = vn::String(u8"arm"),
                                                     .parent = vn::String(u8"base"),
                                                     .joint_name = vn::String(u8"joint_arm"),
                                                     .joint = robotstudio::kit::LinkJoint::Revolute,
                                                     .axis = { 0.0, 1.0, 0.0 },
                                                     .offset = { 0.0, 0.0, 100.0 },
                                                     .lower = -1.0,
                                                     .upper = 1.0 });
    ASSERT_NE(nullptr, grown.definition.get()) << grown.reason.as_std_str();
    device->init(std::move(grown.definition));

    vn::robotics::workcell::Workcell cell;
    ASSERT_TRUE(robotstudio::kit::addDevice(cell, std::move(device)).ok);
    auto* const motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(cell.findObject(vn::String(u8"robot")));
    ASSERT_NE(nullptr, motion);
    ASSERT_FALSE(motion->joints().empty());
    const vn::raw_ptr<vn::robotics::workcell::Joint> joint = motion->joints().front();

    ASSERT_TRUE(
      robotstudio::kit::addRigidObject(cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"))).ok);
    vn::robotics::workcell::SceneObject* const part = cell.findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, part);

    vn::robotics::kinematics::State state;
    state.setup(cell.worldFrame());

    // The part sits on the world's X axis, away from the joint that hangs 100 mm up the robot.
    robotstudio::kit::ObjectPose on_world;
    on_world.reference = cell.worldFrame();
    on_world.offset_mm = { 100.0, 0.0, 0.0 };
    ASSERT_TRUE(robotstudio::kit::setObjectPose(cell, vn::String(u8"part"), on_world, state).ok);

    const robotstudio::kit::ObjectPose before = robotstudio::kit::objectPose(*part, joint, state);

    // Turning the joint turns the frame the pose is stated in, so the same object states other numbers at the new state.
    vn::robotics::kinematics::Q q = motion->getQ(state);
    ASSERT_EQ(1u, q.size());
    q[0] = 0.5;
    const auto moved = robotstudio::kit::applyQ(*motion, q, state);
    ASSERT_TRUE(moved.ok) << moved.reason.as_std_str();
    ASSERT_TRUE(moved.changed);

    const robotstudio::kit::ObjectPose after = robotstudio::kit::objectPose(*part, joint, state);
    EXPECT_GT((before.offset_mm - after.offset_mm).length(), 1.0)
      << "the joint turned, so the pose read in its frame is not the one read before";
    EXPECT_NEAR(before.offset_mm.length(), after.offset_mm.length(), 1.0e-9)
      << "a rotation about the frame's own origin keeps the distance to it";
}

TEST(RobotStudioKitTest, ReadingAMeshFileNamesTheObjectOrAnswersWhyNot)
{
    const std::filesystem::path path = tempFile("robotstudio-read-object.stl");
    {
        std::ofstream file(path);
        file << "solid t\n"
                "facet normal 0 0 1\n"
                "  outer loop\n"
                "    vertex 0 0 0\n"
                "    vertex 1 0 0\n"
                "    vertex 0 1 0\n"
                "  endloop\n"
                "endfacet\n"
                "endsolid t\n";
    }

    auto named = robotstudio::kit::readRigidObject(path, vn::String(u8"bracket"));
    ASSERT_NE(nullptr, named.object.get()) << named.reason.as_std_str();
    EXPECT_TRUE(vn::String(u8"bracket") == named.object->name());
    EXPECT_TRUE(named.object->workcell() == nullptr) << "a read does not install; the caller's edit does";

    auto stemmed = robotstudio::kit::readRigidObject(path, {});
    ASSERT_NE(nullptr, stemmed.object.get()) << stemmed.reason.as_std_str();
    EXPECT_TRUE(vn::String(u8"robotstudio-read-object") == stemmed.object->name());

    const auto missing = robotstudio::kit::readRigidObject(std::filesystem::temp_directory_path() / "robotstudio-missing-mesh.stl",
                                                           vn::String(u8"part"));
    EXPECT_EQ(nullptr, missing.object.get());
    EXPECT_FALSE(missing.reason.empty());

    std::filesystem::remove(path);
}

TEST(RobotStudioKitTest, AUsedMaterialIsNotRemovedAndAnUnusedOneIs)
{
    auto device = deviceWithMaterials();
    ASSERT_NE(nullptr, device.get());
    ASSERT_EQ(2u, device->materials().size());
    EXPECT_EQ(1u, robotstudio::kit::materialUseCount(*device, vn::String(u8"red")));
    EXPECT_EQ(0u, robotstudio::kit::materialUseCount(*device, vn::String(u8"spare")));
    EXPECT_EQ(0u, robotstudio::kit::materialUseCount(*device, vn::String(u8"nothing")));

    const auto used = robotstudio::kit::removeMaterial(*device, vn::String(u8"red"));
    EXPECT_EQ(nullptr, used.definition.get());
    EXPECT_FALSE(used.reason.empty());
    EXPECT_NE(std::string::npos, used.reason.as_std_str().find("base")) << "the sentence names the using link";

    const auto unknown = robotstudio::kit::removeMaterial(*device, vn::String(u8"nothing"));
    EXPECT_EQ(nullptr, unknown.definition.get());
    EXPECT_FALSE(unknown.reason.empty());

    const auto removed = robotstudio::kit::removeMaterial(*device, vn::String(u8"spare"));
    ASSERT_NE(nullptr, removed.definition.get()) << removed.reason.as_std_str();
    EXPECT_TRUE(removed.changed);
    EXPECT_EQ(1u, removed.definition->materials.size());
    EXPECT_EQ(2u, device->materials().size()) << "the live definition is untouched";
}

TEST(RobotStudioKitTest, AMaterialIsAddedWithItsNameColourAndUniqueName)
{
    auto device = deviceWithMaterials();
    ASSERT_NE(nullptr, device.get());

    robotstudio::kit::MaterialSpec spec;
    spec.name  = vn::String(u8"blue");
    spec.color = vn::Colorf(0.0f, 0.0f, 1.0f, 1.0f);
    const auto added = robotstudio::kit::addMaterial(*device, spec);
    ASSERT_NE(nullptr, added.definition.get()) << added.reason.as_std_str();
    EXPECT_TRUE(added.changed);
    ASSERT_EQ(3u, added.definition->materials.size());
    const auto* const color = dynamic_cast<const vn::models::ColorMaterial*>(added.definition->materials.back().material.get());
    ASSERT_NE(nullptr, color);
    EXPECT_EQ(0.0f, color->color().r);
    EXPECT_EQ(0.0f, color->color().g);
    EXPECT_EQ(1.0f, color->color().b);
    EXPECT_TRUE(vn::String(u8"blue") == color->name());
    EXPECT_EQ(2u, device->materials().size()) << "the live definition is untouched";

    // Each call edits the LIVE definition, so the duplicate check is against the library the device already has.
    robotstudio::kit::MaterialSpec taken = spec;
    taken.name                           = vn::String(u8"red");
    const auto duplicate                 = robotstudio::kit::addMaterial(*device, taken);
    EXPECT_EQ(nullptr, duplicate.definition.get());
    EXPECT_FALSE(duplicate.reason.empty());

    robotstudio::kit::MaterialSpec unnamed;
    unnamed.color = vn::Colorf(0.0f, 0.0f, 0.0f, 1.0f);
    EXPECT_EQ(nullptr, robotstudio::kit::addMaterial(*device, unnamed).definition.get());

    robotstudio::kit::MaterialSpec out_of_range;
    out_of_range.name  = vn::String(u8"hdr");
    out_of_range.color = vn::Colorf(1.5f, 0.0f, 0.0f, 1.0f);
    EXPECT_EQ(nullptr, robotstudio::kit::addMaterial(*device, out_of_range).definition.get());
}

TEST(RobotStudioKitTest, RecolouringReplacesTheSharedMaterialAndRebindsItsVisuals)
{
    auto device = deviceWithMaterials();
    ASSERT_NE(nullptr, device.get());

    const vn::Colorf blue(0.0f, 0.0f, 1.0f, 1.0f);
    const auto     recoloured = robotstudio::kit::setMaterialColor(*device, vn::String(u8"red"), blue);
    ASSERT_NE(nullptr, recoloured.definition.get()) << recoloured.reason.as_std_str();
    EXPECT_TRUE(recoloured.changed);

    ASSERT_FALSE(recoloured.definition->materials.empty());
    const auto* const entry = dynamic_cast<const vn::models::ColorMaterial*>(recoloured.definition->materials.front().material.get());
    ASSERT_NE(nullptr, entry);
    EXPECT_EQ(blue.r, entry->color().r);
    EXPECT_EQ(blue.b, entry->color().b);

    // The visual follows the replacement: it draws with the new object and keeps the name that identifies the entry.
    ASSERT_FALSE(recoloured.definition->links.empty());
    const auto& visual = recoloured.definition->links.front()->visuals().front();
    EXPECT_EQ(entry, visual.material().get());
    EXPECT_TRUE(vn::String(u8"red") == visual.materialName());

    // The live definition's material was shared with its visual, so a colour written through the shared object would
    // have changed both; it did not.
    const auto* const live = dynamic_cast<const vn::models::ColorMaterial*>(device->materials().front().material.get());
    ASSERT_NE(nullptr, live);
    EXPECT_EQ(1.0f, live->color().r) << "the live material must not be mutated by an edit";

    const auto same = robotstudio::kit::setMaterialColor(*device, vn::String(u8"red"), vn::Colorf(1.0f, 0.0f, 0.0f, 1.0f));
    ASSERT_NE(nullptr, same.definition.get());
    EXPECT_FALSE(same.changed);

    // The panel's fields are 8-bit, so re-stating the quantized value of a float colour is not an edit either; otherwise
    // opening a row and pressing Apply would dirty the document for a colour the user did not change.
    const vn::Colorf quantized = vn::Colorf(0.5f, 0.5f, 0.5f, 1.0f).toColor().toLinear();
    const auto     same_bytes  = robotstudio::kit::setMaterialColor(*device, vn::String(u8"spare"), quantized);
    ASSERT_NE(nullptr, same_bytes.definition.get()) << same_bytes.reason.as_std_str();
    EXPECT_FALSE(same_bytes.changed);

    EXPECT_EQ(nullptr, robotstudio::kit::setMaterialColor(*device, vn::String(u8"nothing"), blue).definition.get());
    EXPECT_EQ(nullptr, robotstudio::kit::setMaterialColor(*device, vn::String(u8"red"), vn::Colorf(-1.0f, 0.0f, 0.0f, 1.0f)).definition.get());
}

TEST(RobotStudioKitTest, RecolouringAMaterialThatIsNotAColourMaterialIsRefused)
{
    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();
    auto phong = vn::make_intrusive<vn::models::PhongMaterial>();
    phong->setName(vn::String(u8"shiny"));
    data->materials.push_back(vn::robotics::workcell::DeviceMaterial{ vn::String(u8"shiny"), phong });
    data->links.push_back(std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"base")));

    vn::robotics::workcell::MotionDevice device(vn::String(u8"phong_device"));
    device.init(std::move(data));

    const auto edit = robotstudio::kit::setMaterialColor(device, vn::String(u8"shiny"), vn::Colorf(0.0f, 1.0f, 0.0f, 1.0f));
    EXPECT_EQ(nullptr, edit.definition.get());
    EXPECT_FALSE(edit.reason.empty());
}

TEST(RobotStudioKitTest, AVisualMaterialAssignmentRebindsOnlyThatVisual)
{
    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();

    auto red = vn::make_intrusive<vn::models::ColorMaterial>(vn::Colorf(1.0f, 0.0f, 0.0f, 1.0f));
    red->setName(vn::String(u8"red"));
    data->materials.push_back(vn::robotics::workcell::DeviceMaterial{ vn::String(u8"red"), red });
    auto spare = vn::make_intrusive<vn::models::ColorMaterial>(vn::Colorf(0.5f, 0.5f, 0.5f, 1.0f));
    spare->setName(vn::String(u8"spare"));
    data->materials.push_back(vn::robotics::workcell::DeviceMaterial{ vn::String(u8"spare"), spare });

    auto base = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"base"));
    vn::robotics::workcell::Visual first;
    first.setMaterial(red);
    first.setMaterialName(vn::String(u8"red"));
    vn::robotics::workcell::Visual second;
    second.setMaterial(spare);
    second.setMaterialName(vn::String(u8"spare"));
    base->visuals().push_back(first);
    base->visuals().push_back(second);
    data->links.push_back(std::move(base));

    vn::robotics::workcell::MotionDevice device(vn::String(u8"two_visuals"));
    device.init(std::move(data));

    const auto edited = robotstudio::kit::assignVisualMaterial(device, vn::String(u8"base"), 0, vn::String(u8"spare"));
    ASSERT_NE(nullptr, edited.definition.get()) << edited.reason.as_std_str();
    EXPECT_TRUE(edited.changed);

    ASSERT_FALSE(edited.definition->links.empty());
    const auto& visuals = edited.definition->links.front()->visuals();
    ASSERT_EQ(2u, visuals.size());
    EXPECT_TRUE(vn::String(u8"spare") == visuals[0].materialName());
    EXPECT_EQ(spare.get(), visuals[0].material().get()) << "the visual resolves the entry it names";
    EXPECT_TRUE(vn::String(u8"spare") == visuals[1].materialName()) << "the other visual is not touched";
    EXPECT_EQ(spare.get(), visuals[1].material().get());

    ASSERT_FALSE(device.links().empty());
    const auto& live = device.links().front()->visuals().front();
    EXPECT_TRUE(vn::String(u8"red") == live.materialName()) << "the live definition is untouched";
    EXPECT_EQ(red.get(), live.material().get());
}

TEST(RobotStudioKitTest, AVisualMaterialAssignmentIsANoOpOrARefusal)
{
    auto device = deviceWithMaterials();
    ASSERT_NE(nullptr, device.get());

    // The fixture's single visual already names and resolves `red`, so re-stating it is not an edit.
    const auto same = robotstudio::kit::assignVisualMaterial(*device, vn::String(u8"base"), 0, vn::String(u8"red"));
    ASSERT_NE(nullptr, same.definition.get()) << same.reason.as_std_str();
    EXPECT_FALSE(same.changed);

    EXPECT_EQ(nullptr, robotstudio::kit::assignVisualMaterial(*device, vn::String(u8"base"), 1, vn::String(u8"red")).definition.get())
      << "the link has one visual";
    EXPECT_EQ(nullptr, robotstudio::kit::assignVisualMaterial(*device, vn::String(u8"arm"), 0, vn::String(u8"red")).definition.get())
      << "no link by that name";
    EXPECT_EQ(nullptr, robotstudio::kit::assignVisualMaterial(*device, vn::String(u8"base"), 0, vn::String(u8"nothing")).definition.get())
      << "no material by that name";
    EXPECT_EQ(nullptr, robotstudio::kit::assignVisualMaterial(*device, vn::String(u8"base"), 0, vn::String()).definition.get())
      << "an empty name names nothing";
}

TEST(RobotStudioKitTest, AReparentedLinkHangsFromItsNewParentAndKeepsItsCarrierJoint)
{
    auto device = deviceWithChain();
    ASSERT_NE(nullptr, device.get());

    const auto moved = robotstudio::kit::setLinkParent(*device, vn::String(u8"wrist"), vn::String(u8"base"));
    ASSERT_NE(nullptr, moved.definition.get()) << moved.reason.as_std_str();
    EXPECT_TRUE(moved.changed);

    // The same joint now hangs from `base`: the link moved, its carrier and the link's own facts did not change.
    const vn::robotics::workcell::Joint* const carrier = carrierOf(*moved.definition, vn::String(u8"wrist"));
    ASSERT_NE(nullptr, carrier);
    EXPECT_TRUE(vn::String(u8"joint_wrist") == carrier->name());
    ASSERT_NE(nullptr, carrier->parentLink());
    EXPECT_TRUE(vn::String(u8"base") == carrier->parentLink()->name());

    // The live definition still hangs the wrist from the arm.
    const vn::robotics::workcell::Joint* const live = carrierOf(*device->data(), vn::String(u8"wrist"));
    ASSERT_NE(nullptr, live);
    ASSERT_NE(nullptr, live->parentLink());
    EXPECT_TRUE(vn::String(u8"arm") == live->parentLink()->name());
}

TEST(RobotStudioKitTest, ReparentingRefusesTheBaseLinkACycleAndANonOp)
{
    auto device = deviceWithChain();
    ASSERT_NE(nullptr, device.get());

    const auto same = robotstudio::kit::setLinkParent(*device, vn::String(u8"wrist"), vn::String(u8"arm"));
    ASSERT_NE(nullptr, same.definition.get()) << same.reason.as_std_str();
    EXPECT_FALSE(same.changed) << "the joint already hangs from that parent";

    const auto base = robotstudio::kit::setLinkParent(*device, vn::String(u8"base"), vn::String(u8"arm"));
    EXPECT_EQ(nullptr, base.definition.get()) << "the base link has no carrying joint";

    const auto cycle = robotstudio::kit::setLinkParent(*device, vn::String(u8"arm"), vn::String(u8"wrist"));
    EXPECT_EQ(nullptr, cycle.definition.get()) << "a descendant cannot become the parent";
    EXPECT_NE(std::string::npos, cycle.reason.as_std_str().find("cycle")) << "the sentence names the reason";

    EXPECT_EQ(nullptr, robotstudio::kit::setLinkParent(*device, vn::String(u8"arm"), vn::String(u8"arm")).definition.get())
      << "a link cannot hang from itself";
    EXPECT_EQ(nullptr, robotstudio::kit::setLinkParent(*device, vn::String(u8"nothing"), vn::String(u8"base")).definition.get());
    EXPECT_EQ(nullptr, robotstudio::kit::setLinkParent(*device, vn::String(u8"arm"), vn::String(u8"nothing")).definition.get());
    EXPECT_EQ(nullptr, robotstudio::kit::setLinkParent(*device, vn::String(u8"arm"), vn::String()).definition.get())
      << "an empty parent names nothing";
}

TEST(RobotStudioKitTest, AVisualThatNamesAMaterialWithoutResolvingItIsRepaired)
{
    // A definition built by hand may carry only the name a package round-trips; binding it to the entry is a real edit,
    // because the renderer draws from the object and the next save would still name the same entry.
    auto data = std::make_unique<vn::robotics::workcell::DeviceData>();
    auto grey = vn::make_intrusive<vn::models::ColorMaterial>(vn::Colorf(0.5f, 0.5f, 0.5f, 1.0f));
    grey->setName(vn::String(u8"grey"));
    data->materials.push_back(vn::robotics::workcell::DeviceMaterial{ vn::String(u8"grey"), grey });

    auto base = std::make_unique<vn::robotics::workcell::Link>(vn::String(u8"base"));
    vn::robotics::workcell::Visual unnamed_object;
    unnamed_object.setMaterialName(vn::String(u8"grey"));
    base->visuals().push_back(unnamed_object);
    data->links.push_back(std::move(base));

    vn::robotics::workcell::MotionDevice device(vn::String(u8"name_only"));
    device.init(std::move(data));

    const auto repaired = robotstudio::kit::assignVisualMaterial(device, vn::String(u8"base"), 0, vn::String(u8"grey"));
    ASSERT_NE(nullptr, repaired.definition.get()) << repaired.reason.as_std_str();
    EXPECT_TRUE(repaired.changed) << "a name without its object is not the settled binding";
    const auto& visual = repaired.definition->links.front()->visuals().front();
    EXPECT_TRUE(vn::String(u8"grey") == visual.materialName());
    EXPECT_EQ(grey.get(), visual.material().get());
}

namespace
{

/// Appends one link under @p parent and answers the definition to install; empty when the kit refused.
std::unique_ptr<vn::robotics::workcell::DeviceData>
appendUnder(vn::robotics::workcell::MotionDevice& device, const vn::String& name, const vn::String& parent)
{
    auto edit = robotstudio::kit::addLink(device, { .name = name, .parent = parent });
    EXPECT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    return std::move(edit.definition);
}

} // namespace

TEST(RobotStudioKitTest, TheChainNamesEachLinkWithTheJointThatCarriesIt)
{
    const auto device = deviceWithChain();
    ASSERT_EQ(3u, device->links().size());

    const std::vector<robotstudio::kit::ChainLink> chain = robotstudio::kit::deviceChain(*device);
    ASSERT_EQ(3u, chain.size());

    EXPECT_EQ(0u, chain[0].link_index) << "the base link comes first";
    EXPECT_FALSE(chain[0].parent_index.has_value()) << "nothing hangs above the base link";
    EXPECT_EQ(nullptr, chain[0].joint);

    for (std::size_t entry = 1; entry < chain.size(); ++entry) {
        ASSERT_TRUE(chain[entry].parent_index.has_value());
        EXPECT_EQ(entry - 1, *chain[entry].parent_index) << "a serial chain hangs link by link";
        ASSERT_NE(nullptr, chain[entry].joint);
        EXPECT_EQ(device->links()[chain[entry].link_index], chain[entry].joint->childLink());
        EXPECT_EQ(device->links()[*chain[entry].parent_index], chain[entry].joint->parentLink());
    }

    // The single-link form of the same relation, which the commands and the link information panel ask.
    const std::uint32_t carried = chain[1].link_index;
    EXPECT_EQ(chain[1].joint, robotstudio::kit::carrierJoint(*device, *device->links()[carried]));
    EXPECT_EQ(nullptr, robotstudio::kit::carrierJoint(*device, *device->links().front()))
      << "a link no joint carries IS the base link";
}

TEST(RobotStudioKitTest, AChainShowsEachLinkSubtreeBeforeItsNextSibling)
{
    auto device = deviceWithChain();
    auto branch = appendUnder(*device, vn::String(u8"b"), vn::String(u8"base"));
    ASSERT_NE(nullptr, branch.get());
    device->init(std::move(branch));
    auto leaf = appendUnder(*device, vn::String(u8"b1"), vn::String(u8"b"));
    ASSERT_NE(nullptr, leaf.get());
    device->init(std::move(leaf));

    const std::vector<robotstudio::kit::ChainLink> chain = robotstudio::kit::deviceChain(*device);
    ASSERT_EQ(5u, chain.size()) << "every link appears once";

    std::vector<vn::String> names;
    for (const robotstudio::kit::ChainLink& node : chain) {
        names.push_back(device->links()[node.link_index]->name());
    }
    const std::vector<vn::String> expected{ vn::String(u8"base"), vn::String(u8"arm"), vn::String(u8"wrist"),
                                            vn::String(u8"b"), vn::String(u8"b1") };
    ASSERT_EQ(expected.size(), names.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
        EXPECT_TRUE(expected[index] == names[index]) << "a tree renders a link's subtree before its next sibling";
    }
}


TEST(RobotStudioKitTest, AScannerStartsFromTheCatalogueWithAnEmptyRig)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    EXPECT_EQ(vn::robotics::workcell::DeviceKind::Scanner, device->deviceKind());
    EXPECT_TRUE(robotstudio::kit::isScanner(*device)) << "the factory installs a ScannerData, not a plain definition";

    ASSERT_EQ(1u, device->links().size());
    EXPECT_TRUE(vn::String(robotstudio::kit::kBaseLinkName) == device->links().front()->name());
    EXPECT_TRUE(device->joints().empty()) << "a new rig starts with the base link only";

    const auto* scanner = dynamic_cast<const vn::robotics::workcell::Scanner*>(device.get());
    ASSERT_NE(nullptr, scanner);
    EXPECT_TRUE(scanner->cameras().empty());
    EXPECT_TRUE(scanner->projectors().empty());
    EXPECT_TRUE(scanner->measurementParameters().origin_frame_name.empty());
}

TEST(RobotStudioKitTest, AScannerLinkTakesOneOpticalRoleAndTheBaseTakesNone)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    appendMount(*device, vn::String(u8"camera_mount"));

    EXPECT_EQ(robotstudio::kit::LinkRole::None,
              robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount")));
    EXPECT_EQ(robotstudio::kit::LinkRole::None, robotstudio::kit::linkRole(*device, vn::String(u8"base")))
      << "the base link names no frame a part could carry";

    auto camera =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Camera);
    ASSERT_NE(nullptr, camera.definition.get()) << camera.reason.as_std_str();
    EXPECT_TRUE(camera.changed);
    device->init(std::move(camera.definition));

    EXPECT_EQ(robotstudio::kit::LinkRole::Camera,
              robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount")));
    const auto* scanner = dynamic_cast<const vn::robotics::workcell::Scanner*>(device.get());
    ASSERT_NE(nullptr, scanner);
    ASSERT_EQ(1u, scanner->cameras().size());
    EXPECT_TRUE(scanner->cameras().front()->frame_name == vn::String(u8"joint_camera_mount"))
      << "a part names the carrier joint's frame";
    ASSERT_FALSE(scanner->joints().empty());
    EXPECT_EQ(scanner->joints().front(), scanner->cameras().front()->frame)
      << "the install binds the part to the frame its name resolves to";

    // One part per frame: switching roles clears the camera and installs the projector.
    auto projector =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Projector);
    ASSERT_NE(nullptr, projector.definition.get()) << projector.reason.as_std_str();
    device->init(std::move(projector.definition));
    EXPECT_EQ(robotstudio::kit::LinkRole::Projector,
              robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount")));
    EXPECT_TRUE(scanner->cameras().empty());
    ASSERT_EQ(1u, scanner->projectors().size());

    // Clearing is the same edit with `None`.
    auto cleared =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::None);
    ASSERT_NE(nullptr, cleared.definition.get()) << cleared.reason.as_std_str();
    EXPECT_TRUE(cleared.changed);
    device->init(std::move(cleared.definition));
    EXPECT_EQ(robotstudio::kit::LinkRole::None,
              robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount")));
    EXPECT_TRUE(scanner->projectors().empty());

    // Asking for the role the link already has is not an edit.
    const auto again =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::None);
    EXPECT_NE(nullptr, again.definition.get());
    EXPECT_FALSE(again.changed);

    // The base link, an unknown link and a definition that is not a scanner are refused.
    EXPECT_EQ(nullptr, robotstudio::kit::setLinkRole(*device, vn::String(u8"base"), robotstudio::kit::LinkRole::Camera)
                         .definition.get());
    EXPECT_EQ(nullptr,
              robotstudio::kit::setLinkRole(*device, vn::String(u8"nope"), robotstudio::kit::LinkRole::Camera)
                .definition.get());
    auto robot = newRobot(vn::String(u8"robot"));
    ASSERT_NE(nullptr, robot.get());
    EXPECT_EQ(nullptr,
              robotstudio::kit::setLinkRole(*robot, vn::String(u8"base"), robotstudio::kit::LinkRole::Camera)
                .definition.get());
}

TEST(RobotStudioKitTest, APinholeSpecIsOneValueAndANoOpStaysUnchanged)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    appendMount(*device, vn::String(u8"camera_mount"));

    EXPECT_FALSE(robotstudio::kit::pinholeSpec(*device, vn::String(u8"camera_mount")).has_value())
      << "an ordinary link carries no camera and no projector";

    auto role =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Camera);
    ASSERT_NE(nullptr, role.definition.get()) << role.reason.as_std_str();
    device->init(std::move(role.definition));

    robotstudio::kit::PinholeSpec spec{
        .width             = 1280,
        .height            = 1024,
        .near_plane        = 300.0,
        .far_plane         = 2500.0,
        .design_intrinsics = vn::robotics::workcell::Scanner::PinholeIntrinsics{ .focal_x  = 1100.0,
                                                                                 .focal_y  = 1090.0,
                                                                                 .center_x = 640.0,
                                                                                 .center_y = 512.0 },
    };
    auto edit = robotstudio::kit::setPinhole(*device, vn::String(u8"camera_mount"), spec);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));

    const std::optional<robotstudio::kit::PinholeSpec> stored =
      robotstudio::kit::pinholeSpec(*device, vn::String(u8"camera_mount"));
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(spec.width, stored->width);
    EXPECT_EQ(spec.height, stored->height);
    EXPECT_DOUBLE_EQ(spec.near_plane, stored->near_plane);
    EXPECT_DOUBLE_EQ(spec.far_plane, stored->far_plane);
    EXPECT_DOUBLE_EQ(spec.design_intrinsics.focal_x, stored->design_intrinsics.focal_x);
    EXPECT_DOUBLE_EQ(spec.design_intrinsics.center_y, stored->design_intrinsics.center_y);

    const auto* scanner = dynamic_cast<const vn::robotics::workcell::Scanner*>(device.get());
    ASSERT_NE(nullptr, scanner);
    ASSERT_EQ(1u, scanner->cameras().size());
    EXPECT_DOUBLE_EQ(spec.design_intrinsics.focal_x, scanner->cameras().front()->calibrated_intrinsics.focal_x)
      << "the calibration follows the design, because the editor states design values only";

    const auto again = robotstudio::kit::setPinhole(*device, vn::String(u8"camera_mount"), spec);
    EXPECT_NE(nullptr, again.definition.get());
    EXPECT_FALSE(again.changed);

    auto negative = spec;
    negative.width = -1;
    EXPECT_EQ(nullptr, robotstudio::kit::setPinhole(*device, vn::String(u8"camera_mount"), negative).definition.get());
    EXPECT_EQ(nullptr, robotstudio::kit::setPinhole(*device, vn::String(u8"base"), spec).definition.get())
      << "the base link carries no part to state";

    auto robot = newRobot(vn::String(u8"robot"));
    ASSERT_NE(nullptr, robot.get());
    EXPECT_EQ(nullptr, robotstudio::kit::setPinhole(*robot, vn::String(u8"base"), spec).definition.get());
}

TEST(RobotStudioKitTest, ARoleSwitchKeepsTheNumbersTheFrameAlreadyStated)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    appendMount(*device, vn::String(u8"camera_mount"));

    auto role =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Camera);
    ASSERT_NE(nullptr, role.definition.get()) << role.reason.as_std_str();
    device->init(std::move(role.definition));

    const robotstudio::kit::PinholeSpec spec{
        .width             = 2048,
        .height            = 1536,
        .near_plane        = 250.0,
        .far_plane         = 3000.0,
        .design_intrinsics = vn::robotics::workcell::Scanner::PinholeIntrinsics{ .focal_x  = 1600.0,
                                                                                 .focal_y  = 1590.0,
                                                                                 .center_x = 1024.0,
                                                                                 .center_y = 768.0 },
    };
    auto edited = robotstudio::kit::setPinhole(*device, vn::String(u8"camera_mount"), spec);
    ASSERT_NE(nullptr, edited.definition.get()) << edited.reason.as_std_str();
    device->init(std::move(edited.definition));

    // A switch corrects the KIND, so the part of the other kind inherits exactly what the frame stated: a camera and a
    // projector are both pinhole parts, and there is no undo to bring eight typed numbers back (2.46).
    auto switched =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Projector);
    ASSERT_NE(nullptr, switched.definition.get()) << switched.reason.as_std_str();
    EXPECT_TRUE(switched.changed);
    device->init(std::move(switched.definition));

    const std::optional<robotstudio::kit::PinholeSpec> carried =
      robotstudio::kit::pinholeSpec(*device, vn::String(u8"camera_mount"));
    ASSERT_TRUE(carried.has_value());
    EXPECT_EQ(spec.width, carried->width);
    EXPECT_EQ(spec.height, carried->height);
    EXPECT_DOUBLE_EQ(spec.near_plane, carried->near_plane);
    EXPECT_DOUBLE_EQ(spec.far_plane, carried->far_plane);
    EXPECT_DOUBLE_EQ(spec.design_intrinsics.focal_x, carried->design_intrinsics.focal_x);
    EXPECT_DOUBLE_EQ(spec.design_intrinsics.center_y, carried->design_intrinsics.center_y);

    // Clearing removes the part, and the numbers live on the part, so the next role starts from the model's zeros.
    auto cleared =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::None);
    ASSERT_NE(nullptr, cleared.definition.get()) << cleared.reason.as_std_str();
    device->init(std::move(cleared.definition));
    auto fresh =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Camera);
    ASSERT_NE(nullptr, fresh.definition.get()) << fresh.reason.as_std_str();
    device->init(std::move(fresh.definition));
    const std::optional<robotstudio::kit::PinholeSpec> empty =
      robotstudio::kit::pinholeSpec(*device, vn::String(u8"camera_mount"));
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(0, empty->width) << "a cleared role has no part to keep the numbers on";
}

TEST(RobotStudioKitTest, OneReadStatesARoleAndTheNumbersItSeesWith)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    appendMount(*device, vn::String(u8"camera_mount"));

    EXPECT_EQ(robotstudio::kit::LinkRole::None,
              robotstudio::kit::linkOptics(*device, vn::String(u8"camera_mount")).role)
      << "an ordinary link has no optics";
    EXPECT_FALSE(robotstudio::kit::linkOptics(*device, vn::String(u8"camera_mount")).pinhole.has_value());

    auto role =
      robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Camera);
    ASSERT_NE(nullptr, role.definition.get()) << role.reason.as_std_str();
    device->init(std::move(role.definition));

    const robotstudio::kit::PinholeSpec spec{
        .width             = 640,
        .height            = 480,
        .near_plane        = 200.0,
        .far_plane         = 2000.0,
        .design_intrinsics = vn::robotics::workcell::Scanner::PinholeIntrinsics{ .focal_x  = 900.0,
                                                                                 .focal_y  = 890.0,
                                                                                 .center_x = 320.0,
                                                                                 .center_y = 240.0 },
    };
    auto edited = robotstudio::kit::setPinhole(*device, vn::String(u8"camera_mount"), spec);
    ASSERT_NE(nullptr, edited.definition.get()) << edited.reason.as_std_str();
    device->init(std::move(edited.definition));

    // The combined read and the two single-fact reads are ONE computation, so they cannot disagree (2.46).
    const robotstudio::kit::LinkOptics optics = robotstudio::kit::linkOptics(*device, vn::String(u8"camera_mount"));
    EXPECT_EQ(robotstudio::kit::LinkRole::Camera, optics.role);
    ASSERT_TRUE(optics.pinhole.has_value());
    EXPECT_EQ(optics.role, robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount")));
    const std::optional<robotstudio::kit::PinholeSpec> numbers =
      robotstudio::kit::pinholeSpec(*device, vn::String(u8"camera_mount"));
    ASSERT_TRUE(numbers.has_value());
    EXPECT_EQ(optics.pinhole->width, numbers->width);
    EXPECT_DOUBLE_EQ(optics.pinhole->design_intrinsics.focal_x, numbers->design_intrinsics.focal_x);

    // The base link, an unknown link and a definition that is not a scanner state no optics at all.
    const robotstudio::kit::LinkOptics base = robotstudio::kit::linkOptics(*device, vn::String(u8"base"));
    EXPECT_EQ(robotstudio::kit::LinkRole::None, base.role);
    EXPECT_FALSE(base.pinhole.has_value());
    EXPECT_FALSE(robotstudio::kit::linkOptics(*device, vn::String(u8"nope")).pinhole.has_value());
    auto robot = newRobot(vn::String(u8"robot"));
    ASSERT_NE(nullptr, robot.get());
    EXPECT_EQ(robotstudio::kit::LinkRole::None, robotstudio::kit::linkOptics(*robot, vn::String(u8"base")).role);
}

TEST(RobotStudioKitTest, AScannerMeasurementVolumeIsOneValueWithANamedOriginFrame)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    appendMount(*device, vn::String(u8"camera_mount"));

    auto parameters = robotstudio::kit::measurementParameters(*device);
    EXPECT_TRUE(parameters.origin_frame_name.empty());
    EXPECT_DOUBLE_EQ(0.0, parameters.best_plane.distance) << "a new scanner has measured nothing yet";

    parameters.origin_frame_name = vn::String(u8"joint_camera_mount");
    parameters.near_plane        = { .width = 100.0, .height = 80.0, .distance = 300.0 };
    parameters.best_plane        = { .width = 200.0, .height = 160.0, .distance = 800.0 };
    parameters.far_plane         = { .width = 400.0, .height = 320.0, .distance = 2500.0 };

    auto edit = robotstudio::kit::setMeasurementParameters(*device, parameters);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    EXPECT_TRUE(edit.changed);
    device->init(std::move(edit.definition));

    const auto& stored = robotstudio::kit::measurementParameters(*device);
    EXPECT_TRUE(stored.origin_frame_name == vn::String(u8"joint_camera_mount"));
    EXPECT_DOUBLE_EQ(200.0, stored.best_plane.width);
    EXPECT_DOUBLE_EQ(800.0, stored.best_plane.distance);
    EXPECT_DOUBLE_EQ(2500.0, stored.far_plane.distance);

    const auto* scanner = dynamic_cast<const vn::robotics::workcell::Scanner*>(device.get());
    ASSERT_NE(nullptr, scanner);
    ASSERT_FALSE(scanner->joints().empty());
    EXPECT_EQ(scanner->joints().front(), stored.origin_frame) << "the install binds the volume to the frame it names";

    EXPECT_FALSE(robotstudio::kit::setMeasurementParameters(*device, parameters).changed)
      << "re-stating every number is not an edit";

    auto unknown = parameters;
    unknown.origin_frame_name = vn::String(u8"nope");
    EXPECT_EQ(nullptr, robotstudio::kit::setMeasurementParameters(*device, unknown).definition.get());

    // An ordinary definition answers zeros rather than inventing a volume for a device that measures nothing.
    auto robot = newRobot(vn::String(u8"robot"));
    ASSERT_NE(nullptr, robot.get());
    EXPECT_DOUBLE_EQ(0.0, robotstudio::kit::measurementParameters(*robot).best_plane.distance);
    EXPECT_EQ(nullptr, robotstudio::kit::setMeasurementParameters(*robot, parameters).definition.get());
}

TEST(RobotStudioKitTest, AScannerPackageRoundTripsItsRig)
{
    auto device = newScanner(vn::String(u8"eye"));
    ASSERT_NE(nullptr, device.get());
    appendMount(*device, vn::String(u8"camera_mount"));

    auto role = robotstudio::kit::setLinkRole(*device, vn::String(u8"camera_mount"), robotstudio::kit::LinkRole::Camera);
    ASSERT_NE(nullptr, role.definition.get()) << role.reason.as_std_str();
    device->init(std::move(role.definition));

    const robotstudio::kit::PinholeSpec spec{
        .width             = 1280,
        .height            = 1024,
        .near_plane        = 300.0,
        .far_plane         = 2500.0,
        .design_intrinsics = vn::robotics::workcell::Scanner::PinholeIntrinsics{ .focal_x  = 1100.0,
                                                                                 .focal_y  = 1090.0,
                                                                                 .center_x = 640.0,
                                                                                 .center_y = 512.0 },
    };
    auto pinhole = robotstudio::kit::setPinhole(*device, vn::String(u8"camera_mount"), spec);
    ASSERT_NE(nullptr, pinhole.definition.get()) << pinhole.reason.as_std_str();
    device->init(std::move(pinhole.definition));

    auto parameters                    = robotstudio::kit::measurementParameters(*device);
    parameters.origin_frame_name       = vn::String(u8"joint_camera_mount");
    parameters.near_plane              = { .width = 100.0, .height = 80.0, .distance = 300.0 };
    parameters.best_plane              = { .width = 200.0, .height = 160.0, .distance = 800.0 };
    parameters.far_plane               = { .width = 400.0, .height = 320.0, .distance = 2500.0 };
    auto volume = robotstudio::kit::setMeasurementParameters(*device, parameters);
    ASSERT_NE(nullptr, volume.definition.get()) << volume.reason.as_std_str();
    device->init(std::move(volume.definition));

    // What a save writes is what a read states: the parts name their frames, so the role survives the file too.
    const std::filesystem::path package = tempFile("robotstudio-scanner-rig.rsdev");
    const robotstudio::kit::SaveResult saved = robotstudio::kit::saveDeviceFile(*device, package);
    ASSERT_TRUE(saved.ok) << saved.reason.as_std_str();

    const robotstudio::kit::DeviceReadResult read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();
    EXPECT_EQ(vn::robotics::workcell::DeviceKind::Scanner, read.device->deviceKind());
    EXPECT_TRUE(robotstudio::kit::isScanner(*read.device));

    EXPECT_EQ(robotstudio::kit::LinkRole::Camera,
              robotstudio::kit::linkRole(*read.device, vn::String(u8"camera_mount")));
    const std::optional<robotstudio::kit::PinholeSpec> restored =
      robotstudio::kit::pinholeSpec(*read.device, vn::String(u8"camera_mount"));
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(spec.width, restored->width);
    EXPECT_DOUBLE_EQ(spec.design_intrinsics.focal_x, restored->design_intrinsics.focal_x);
    EXPECT_DOUBLE_EQ(spec.far_plane, restored->far_plane);

    const auto& restored_volume = robotstudio::kit::measurementParameters(*read.device);
    EXPECT_TRUE(restored_volume.origin_frame_name == vn::String(u8"joint_camera_mount"));
    EXPECT_DOUBLE_EQ(200.0, restored_volume.best_plane.width);
    EXPECT_DOUBLE_EQ(2500.0, restored_volume.far_plane.distance);

    const auto* scanner = dynamic_cast<const vn::robotics::workcell::Scanner*>(read.device.get());
    ASSERT_NE(nullptr, scanner);
    ASSERT_EQ(1u, scanner->cameras().size());
    EXPECT_NE(nullptr, scanner->cameras().front()->frame) << "the read binds the part to the frame its name states";
    EXPECT_NE(nullptr, restored_volume.origin_frame);
}
