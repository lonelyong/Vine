#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include <vine/Object.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/IRigidBody.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Scanner.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

using namespace vn::math;
using namespace vn::robotics;
using namespace vn::robotics::kinematics;
using namespace vn::robotics::workcell;

namespace
{

static_assert(std::is_base_of_v<vn::Object, Frame>,
              "Frame is a vn::Object: the kinematic frame tree belongs to the workcell object hierarchy");
static_assert(std::is_base_of_v<vn::Object, FramedObject>,
              "FramedObject is a vn::Object: Link and SceneObject share its Object base and metatype chain");
static_assert(std::is_base_of_v<vn::Object, Link>, "Link is a vn::Object through FramedObject");
static_assert(std::is_base_of_v<vn::Object, SceneObject>,
              "SceneObject is a vn::Object: the Device / MotionDevice / Scanner / RigidObject kinds are queried by "
              "dynamic_cast");

/**
 * @brief Compares two isometries within a small tolerance.
 */
void expectNear(const Isometry3d& a, const Isometry3d& b)
{
    EXPECT_LT((a.translation - b.translation).length(), 1e-9);
    EXPECT_EQ(a.rotation, b.rotation);
}

/**
 * @brief Builds a 3-link / 2-revolute-joint device definition.
 *
 * Chain: base_link -j1- link1 -j2- link2.
 */
std::unique_ptr<DeviceData> makeRobotData()
{
    auto data            = std::make_unique<DeviceData>();
    data->metadata.name  = u8"UR";
    data->metadata.model = u8"UR10";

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
    DofInfo dof1;
    dof1.lower          = -3.14;
    dof1.upper          = 3.14;
    dof1.velocity_limit = 1.5;
    joint1->setDofInfos({ dof1 });

    auto joint2 = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint2->setName(u8"joint2");
    joint2->setParentLink(link1_ptr);
    joint2->setChildLink(link2_ptr);
    DofInfo dof2;
    dof2.lower          = -2.0;
    dof2.upper          = 2.0;
    dof2.velocity_limit = 1.0;
    joint2->setDofInfos({ dof2 });

    data->joints.push_back(std::move(joint1));
    data->joints.push_back(std::move(joint2));

    return data;
}

} // namespace

TEST(WorkcellTest, AddAndFindObjects)
{
    Workcell cell;
    cell.setName(u8"Cell");

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));
    ASSERT_NE(robot_ptr, nullptr);

    EXPECT_TRUE(robot_ptr->isValid());
    EXPECT_EQ(robot_ptr->kind(), SceneObjectKind::Device);
    EXPECT_EQ(robot_ptr->deviceKind(), DeviceKind::Other);
    EXPECT_EQ(robot_ptr->modelName(), u8"UR10");
    EXPECT_EQ(robot_ptr->name(), u8"robot");
    EXPECT_EQ(robot_ptr->links().size(), 3u);
    EXPECT_EQ(robot_ptr->joints().size(), 2u);
    EXPECT_EQ(robot_ptr->getNumEnds(), 1u);
    EXPECT_EQ(robot_ptr->baseLink()->name(), u8"base_link");
    ASSERT_NE(robot_ptr->data(), nullptr);
    EXPECT_EQ(robot_ptr->data()->metadata.name, u8"UR");

    auto               table     = std::make_unique<RigidObject>(u8"table");
    RigidObject* const table_ptr = static_cast<RigidObject*>(cell.addObject(std::move(table)));
    ASSERT_NE(table_ptr, nullptr);
    EXPECT_EQ(table_ptr->kind(), SceneObjectKind::RigidObject);
    EXPECT_EQ(table_ptr->name(), u8"table");

    EXPECT_EQ(cell.findObject(u8"robot"), static_cast<SceneObject*>(robot_ptr));
    EXPECT_EQ(cell.findObject(u8"table"), static_cast<SceneObject*>(table_ptr));
    EXPECT_EQ(cell.findObject(u8"nope"), nullptr);
    EXPECT_EQ(cell.objects().size(), 2u);

    // A duplicate object name is rejected and ownership is not taken.
    auto dup = std::make_unique<RigidObject>(u8"robot");
    EXPECT_EQ(cell.addObject(std::move(dup)), nullptr);
    EXPECT_EQ(cell.objects().size(), 2u);
}

TEST(WorkcellTest, LinkAndRigidObjectAreBothRigidBodiesInTheMetatype)
{
    Link link(u8"base_link");
    EXPECT_TRUE(link.isKindOf<IRigidBody>());
    EXPECT_TRUE(link.isKindOf<vn::INameable>());
    EXPECT_EQ(vn::obj_cast<IRigidBody>(&link), static_cast<IRigidBody*>(&link));

    RigidObject object(u8"table");
    EXPECT_TRUE(object.isKindOf<IRigidBody>());
    EXPECT_TRUE(object.isKindOf<vn::INameable>());
    EXPECT_EQ(vn::obj_cast<IRigidBody>(&object), static_cast<IRigidBody*>(&object));

    vn::Object* const base = &link;
    EXPECT_TRUE(base->isKindOf<IRigidBody>());
    EXPECT_EQ(vn::obj_cast<IRigidBody>(base), static_cast<IRigidBody*>(&link));
}

TEST(WorkcellTest, FrameTreeAndHierarchy)
{
    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));

    // A scanner mounted on the robot's end frame becomes its child.
    auto           scanner     = std::make_unique<Scanner>(u8"scanner");
    Scanner* const scanner_ptr = static_cast<Scanner*>(cell.addObject(std::move(scanner), robot_ptr->getEnd(0)));
    ASSERT_NE(scanner_ptr, nullptr);

    // The robot is a top-level object mounted on the world frame.
    EXPECT_EQ(robot_ptr->parentObject(), nullptr);

    // The scanner hangs from the robot's end frame.
    EXPECT_EQ(scanner_ptr->parentObject(), static_cast<SceneObject*>(robot_ptr));
    EXPECT_TRUE(scanner_ptr->isChildOf(robot_ptr));
    EXPECT_TRUE(scanner_ptr->isDescendantOf(robot_ptr));
    EXPECT_FALSE(robot_ptr->isDescendantOf(scanner_ptr));

    // children / descendants queries
    const auto children = robot_ptr->childObjects();
    ASSERT_EQ(children.size(), 1u);
    EXPECT_EQ(children[0], static_cast<SceneObject*>(scanner_ptr));

    const auto descendants = cell.descendantsOf(robot_ptr);
    ASSERT_EQ(descendants.size(), 1u);
    EXPECT_EQ(descendants[0], static_cast<SceneObject*>(scanner_ptr));

    // Frame-to-object lookup works for device and mounted-object frames.
    EXPECT_EQ(cell.findObject(scanner_ptr->baseFrame()), static_cast<SceneObject*>(scanner_ptr));
    EXPECT_EQ(cell.findObject(robot_ptr->joints()[0]), static_cast<SceneObject*>(robot_ptr));
    EXPECT_EQ(cell.findObject(cell.worldFrame()), nullptr);
}

TEST(WorkcellTest, DeviceGetSetQ)
{
    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));

    kinematics::State state;
    state.setup(cell.worldFrame());

    // Default joint values are all zero.
    EXPECT_EQ(robot_ptr->getQ(state), (kinematics::Q{ 0.0, 0.0 }));

    kinematics::Q q{ 1.5, -2.0 };
    robot_ptr->setQ(q, state);
    EXPECT_EQ(robot_ptr->getQ(state), q);

    // A rejected size must be refused before the first joint is written: the leading joint keeps its old value.
    EXPECT_THROW(robot_ptr->setQ(kinematics::Q{ 9.0 }, state), std::invalid_argument);
    EXPECT_EQ(robot_ptr->getQ(state), q);

    // A joint-value vector with a mismatched size is rejected.
    EXPECT_THROW(robot_ptr->setQ(kinematics::Q{ 1.0 }, state), std::invalid_argument);
    EXPECT_THROW(robot_ptr->setQ(kinematics::Q{ 1.0, 2.0, 3.0 }, state), std::invalid_argument);

    // An uninitialized device has no joints, so the empty vector matches its size; calling setQ on it is the
    // programming error the exception reports.
    MotionDevice uninitialized(u8"uninitialized");
    EXPECT_THROW(uninitialized.setQ(kinematics::Q{}, state), std::logic_error);
}

TEST(WorkcellTest, ADeviceEndingInAFixedJointIsStillPoseable)
{
    // A real chain ends in a fixed joint (a flange, a tool plate): that frame owns no dof, so it contributes no value
    // to the joint vector. setQ must not try to write it - QState registers only the frames that carry values - or a
    // device with a flange could never be posed at all.
    auto data = makeRobotData();

    auto        flange     = std::make_unique<Link>(u8"flange");
    Link* const flange_ptr = flange.get();
    data->links.push_back(std::move(flange));

    auto fixed = std::make_unique<Joint>(FrameType::Fixed);
    fixed->setName(u8"flange_joint");
    fixed->setParentLink(data->links[2].get());
    fixed->setChildLink(flange_ptr);
    data->joints.push_back(std::move(fixed));

    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(std::move(data));
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));
    ASSERT_NE(robot_ptr, nullptr);
    ASSERT_EQ(robot_ptr->joints().size(), 3u);
    ASSERT_NE(robot_ptr->kinematics(), nullptr);
    EXPECT_EQ(robot_ptr->kinematics()->dof(), 2u) << "the fixed joint is not a degree of freedom";

    kinematics::State state;
    state.setup(cell.worldFrame());

    const kinematics::Q q{ 1.5, -2.0 };
    robot_ptr->setQ(q, state);
    EXPECT_EQ(robot_ptr->getQ(state), q);
}

TEST(WorkcellTest, DeviceDataClone)
{
    const auto data  = makeRobotData();
    const auto clone = data->clone();
    ASSERT_NE(clone, nullptr);
    ASSERT_EQ(clone->links.size(), data->links.size());
    ASSERT_EQ(clone->joints.size(), data->joints.size());

    // Cloned joints are rebound to the cloned links, preserving structure.
    EXPECT_NE(clone->joints[0]->parentLink(), data->joints[0]->parentLink());
    EXPECT_EQ(clone->joints[0]->parentLink()->name(), data->joints[0]->parentLink()->name());

    // The clone can initialize an independent device.
    MotionDevice robot(u8"robot2");
    robot.init(clone->clone());
    EXPECT_TRUE(robot.isValid());
    EXPECT_EQ(robot.getNumEnds(), 1u);
}

TEST(WorkcellTest, AdditionalParametersBelongToTheDefinition)
{
    auto data = makeRobotData();
    data->additional_parameters[u8"projection_radius"] = u8"120";
    data->additional_parameters[u8"customer"]          = u8"ACME";

    // The map is part of the definition, so a clone carries it.
    const auto clone = data->clone();
    ASSERT_NE(clone, nullptr);
    EXPECT_EQ(clone->additional_parameters.at(u8"customer"), u8"ACME");
    EXPECT_EQ(clone->additional_parameters.size(), 2u);

    MotionDevice robot(u8"robot");
    robot.init(std::move(data));
    EXPECT_EQ(robot.additionalParameters().at(u8"projection_radius"), u8"120");

    // Replacing the map touches no geometry: the device stays valid and keeps its ends.
    robot.setAdditionalParameters({ { u8"only", u8"one" } });
    ASSERT_EQ(robot.additionalParameters().size(), 1u);
    EXPECT_EQ(robot.additionalParameters().at(u8"only"), u8"one");
    EXPECT_TRUE(robot.isValid());
    EXPECT_EQ(robot.getNumEnds(), 1u);

    // An empty map is a valid answer, and an uninitialized device answers an empty map too.
    robot.setAdditionalParameters({});
    EXPECT_TRUE(robot.additionalParameters().empty());
    const MotionDevice empty(u8"empty");
    EXPECT_TRUE(empty.additionalParameters().empty());
}

TEST(WorkcellTest, ReparentAndRename)
{
    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));

    auto               table     = std::make_unique<RigidObject>(u8"table");
    RigidObject* const table_ptr = static_cast<RigidObject*>(cell.addObject(std::move(table)));

    // Mount the table under the robot's end frame.
    EXPECT_TRUE(cell.changeObjectParent(table_ptr, robot_ptr->getEnd(0)));
    EXPECT_EQ(table_ptr->parentObject(), static_cast<SceneObject*>(robot_ptr));

    // Move it back to the world frame.
    EXPECT_TRUE(cell.changeObjectParent(table_ptr, cell.worldFrame()));
    EXPECT_EQ(table_ptr->parentObject(), nullptr);

    // Renaming works, but duplicate / empty names are rejected.
    EXPECT_TRUE(cell.changeObjectName(table_ptr, u8"workbench"));
    EXPECT_EQ(cell.findObject(u8"workbench"), static_cast<SceneObject*>(table_ptr));
    EXPECT_FALSE(cell.changeObjectName(table_ptr, u8"robot"));
    EXPECT_FALSE(cell.changeObjectName(table_ptr, u8""));

    // Reparenting onto an object's own frame is rejected (cycle guard).
    EXPECT_FALSE(cell.changeObjectParent(robot_ptr, robot_ptr->baseFrame()));
}

TEST(WorkcellTest, RemoveDetachesMounted)
{
    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));

    auto           scanner     = std::make_unique<Scanner>(u8"scanner");
    Scanner* const scanner_ptr = static_cast<Scanner*>(cell.addObject(std::move(scanner), robot_ptr->getEnd(0)));
    ASSERT_NE(scanner_ptr, nullptr);
    EXPECT_EQ(scanner_ptr->parentObject(), static_cast<SceneObject*>(robot_ptr));

    // Removing the robot re-parents the mounted scanner to the world frame.
    EXPECT_TRUE(cell.removeObject(u8"robot"));
    EXPECT_EQ(cell.findObject(u8"robot"), nullptr);
    EXPECT_EQ(scanner_ptr->parentObject(), nullptr);
    EXPECT_EQ(cell.findObject(u8"scanner"), static_cast<SceneObject*>(scanner_ptr));

    // The scanner itself can then be removed.
    EXPECT_TRUE(cell.removeObject(u8"scanner"));
    EXPECT_TRUE(cell.objects().empty());
}

TEST(WorkcellTest, ForeignParentFrameIsRejected)
{
    Workcell donor;
    auto     donor_object     = std::make_unique<RigidObject>(u8"donor");
    auto* const donor_ptr     = static_cast<RigidObject*>(donor.addObject(std::move(donor_object)));
    ASSERT_NE(donor_ptr, nullptr);

    Workcell cell;
    auto     mounted          = std::make_unique<RigidObject>(u8"mounted");
    // The frame is owned by another workcell: accepting it would register the
    // object here while its base frame hangs from a foreign, invisible tree.
    EXPECT_EQ(cell.addObject(std::move(mounted), donor_ptr->baseFrame()), nullptr);
    EXPECT_TRUE(cell.objects().empty());
    EXPECT_EQ(cell.findObject(u8"mounted"), nullptr);

    // The rejected call must not have touched the foreign frame tree.
    EXPECT_EQ(donor_ptr->baseFrame()->childCount(), 0u);
    EXPECT_EQ(donor.allFrames().size(), 2u); // world + donor base

    // The world frame and a frame of an object owned by this workcell still work.
    auto first = std::make_unique<RigidObject>(u8"first");
    auto* const first_ptr = static_cast<RigidObject*>(cell.addObject(std::move(first), cell.worldFrame()));
    ASSERT_NE(first_ptr, nullptr);
    EXPECT_EQ(first_ptr->parentObject(), nullptr);

    auto second = std::make_unique<RigidObject>(u8"second");
    auto* const second_ptr = static_cast<RigidObject*>(cell.addObject(std::move(second), first_ptr->baseFrame()));
    ASSERT_NE(second_ptr, nullptr);
    EXPECT_EQ(second_ptr->parentObject(), static_cast<SceneObject*>(first_ptr));
    EXPECT_TRUE(cell.changeObjectParent(second_ptr, cell.worldFrame()));

    // changeObjectParent already refuses the same foreign frame; both entry
    // points now answer with the one predicate.
    EXPECT_FALSE(cell.changeObjectParent(second_ptr, donor.worldFrame()));
    EXPECT_EQ(second_ptr->parentObject(), nullptr);
    EXPECT_EQ(donor_ptr->baseFrame()->childCount(), 0u);
}

TEST(WorkcellTest, ReinitReparentsMountedObjects)
{
    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));
    ASSERT_NE(robot_ptr, nullptr);

    auto           scanner     = std::make_unique<Scanner>(u8"scanner");
    Scanner* const scanner_ptr = static_cast<Scanner*>(cell.addObject(std::move(scanner), robot_ptr->getEnd(0)));
    ASSERT_NE(scanner_ptr, nullptr);
    EXPECT_EQ(scanner_ptr->parentObject(), static_cast<SceneObject*>(robot_ptr));

    // Re-initializing replaces the definition, which owns every joint frame,
    // including the end frame the scanner is mounted on. The scanner must
    // survive on the device base frame instead of following a freed parent.
    robot_ptr->init(makeRobotData());
    ASSERT_TRUE(robot_ptr->isValid());
    ASSERT_EQ(robot_ptr->getNumEnds(), 1u);

    EXPECT_EQ(scanner_ptr->parentObject(), static_cast<SceneObject*>(robot_ptr));
    EXPECT_TRUE(scanner_ptr->isDescendantOf(robot_ptr));

    // The frame tree reaches only the new definition's frames plus the mounted
    // object: world + base + 2 joints + scanner. A stale joint frame would be
    // traversed here as an extra node (or trip ASan).
    EXPECT_EQ(cell.allFrames().size(), 5u);

    kinematics::State state;
    state.setup(cell.worldFrame());
    EXPECT_NO_THROW((void)Frame::frameInWorld(scanner_ptr->baseFrame(), state));
    EXPECT_NO_THROW((void)Frame::frameInWorld(robot_ptr->getEnd(0), state));

    // A re-init without mounted objects must not leave a stale joint frame
    // attached to the base frame either.
    EXPECT_TRUE(cell.removeObject(u8"scanner"));
    robot_ptr->init(makeRobotData());
    EXPECT_EQ(cell.allFrames().size(), 4u); // world + base + 2 joints
}

TEST(WorkcellTest, RejectedReinitKeepsTheDeviceAndMountedObjects)
{
    Workcell cell;

    auto robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));
    ASSERT_NE(robot_ptr, nullptr);

    auto           scanner     = std::make_unique<Scanner>(u8"scanner");
    Scanner* const scanner_ptr = static_cast<Scanner*>(cell.addObject(std::move(scanner), robot_ptr->getEnd(0)));
    ASSERT_NE(scanner_ptr, nullptr);

    // A rejected definition must not release the previous one: the device,
    // its kinematics and the object mounted on its end frame stay intact.
    auto rejected = makeRobotData();
    rejected->joints[0]->setChildLink(nullptr);
    EXPECT_THROW(robot_ptr->init(std::move(rejected)), std::logic_error);

    EXPECT_TRUE(robot_ptr->isValid());
    EXPECT_EQ(robot_ptr->getNumEnds(), 1u);
    EXPECT_EQ(robot_ptr->data()->links.size(), 3u);
    ASSERT_NE(robot_ptr->kinematics(), nullptr);
    EXPECT_EQ(robot_ptr->kinematics()->dof(), 2u);

    EXPECT_EQ(scanner_ptr->baseFrame()->parent(), robot_ptr->getEnd(0));
    EXPECT_EQ(scanner_ptr->parentObject(), static_cast<SceneObject*>(robot_ptr));

    kinematics::State state;
    state.setup(cell.worldFrame());
    EXPECT_NO_THROW((void)Frame::frameInWorld(scanner_ptr->baseFrame(), state));
}

TEST(WorkcellTest, MotionDeviceBoundsAndHome)
{
    MotionDevice robot(u8"robot");
    robot.init(makeRobotData());

    ASSERT_TRUE(robot.isValid());
    ASSERT_EQ(robot.joints().size(), 2u);

    // The device owns a serial-chain kinematics model built base -> first end.
    ASSERT_NE(robot.kinematics(), nullptr);
    EXPECT_EQ(robot.kinematics()->dof(), 2u);
    ASSERT_EQ(robot.kinematics()->joints().size(), 2u);

    // Bounds are derived from the kinematics, one value per dof.
    ASSERT_EQ(robot.lowerBounds().size(), 2u);
    ASSERT_EQ(robot.upperBounds().size(), 2u);
    EXPECT_DOUBLE_EQ(robot.lowerBounds()[0], -3.14);
    EXPECT_DOUBLE_EQ(robot.upperBounds()[0], 3.14);
    EXPECT_DOUBLE_EQ(robot.lowerBounds()[1], -2.0);
    EXPECT_DOUBLE_EQ(robot.upperBounds()[1], 2.0);
    ASSERT_EQ(robot.maxVelocityLimits().size(), 2u);
    EXPECT_DOUBLE_EQ(robot.maxVelocityLimits()[0], 1.5);
    EXPECT_DOUBLE_EQ(robot.maxVelocityLimits()[1], 1.0);

    // Home defaults to the value closest to zero within the bounds.
    ASSERT_EQ(robot.homeQ().size(), 2u);
    EXPECT_DOUBLE_EQ(robot.homeQ()[0], 0.0);
    EXPECT_DOUBLE_EQ(robot.homeQ()[1], 0.0);

    // The home can be overridden.
    robot.setHomeQ(Q{ 1.0, -1.0 });
    EXPECT_EQ(robot.homeQ(), (Q{ 1.0, -1.0 }));
}

TEST(WorkcellTest, JointDofInfosFromType)
{
    Joint revolute(FrameType::RevoluteJoint);
    Joint prismatic(FrameType::PrismaticJoint);
    Joint planar(FrameType::PlanarJoint);
    Joint fixed;

    // The DoF infos are pre-sized to the type-derived dof count.
    EXPECT_EQ(revolute.dof(), 1u);
    EXPECT_EQ(revolute.dofInfos().size(), 1u);
    EXPECT_EQ(prismatic.dofInfos().size(), 1u);
    EXPECT_EQ(planar.dofInfos().size(), 3u);
    EXPECT_EQ(fixed.dofInfos().size(), 0u);

    // Each seeded dof states the motion type and axis its FrameType names, so the two descriptions cannot disagree.
    EXPECT_EQ(revolute.dofInfos()[0].type, DofType::RevoluteJoint);
    EXPECT_DOUBLE_EQ(revolute.dofInfos()[0].axis.z, 1.0);
    EXPECT_EQ(prismatic.dofInfos()[0].type, DofType::PrismaticJoint);
    EXPECT_DOUBLE_EQ(prismatic.dofInfos()[0].axis.x, 1.0);
    EXPECT_EQ(planar.dofInfos()[0].type, DofType::PrismaticJoint);
    EXPECT_EQ(planar.dofInfos()[1].type, DofType::PrismaticJoint);
    EXPECT_EQ(planar.dofInfos()[2].type, DofType::RevoluteJoint);
    EXPECT_DOUBLE_EQ(planar.dofInfos()[1].axis.y, 1.0);
    EXPECT_DOUBLE_EQ(planar.dofInfos()[2].axis.z, 1.0);
}

TEST(WorkcellTest, JointTransformNormalizesExtremeFiniteAxes)
{
    for (const double scale : { 1e200, 1e-200 }) {
        Joint prismatic(FrameType::PrismaticJoint);
        auto  p_infos = prismatic.dofInfos();
        p_infos[0].axis = vn::math::Vec3d(scale, 0.0, 0.0);
        prismatic.setDofInfos(p_infos);
        const auto moved = prismatic.transform(Q{ 5.0 });
        EXPECT_NEAR(moved.translation.x, 5.0, 1e-12);
        EXPECT_NEAR(moved.translation.y, 0.0, 1e-12);
        EXPECT_NEAR(moved.translation.z, 0.0, 1e-12);

        Joint revolute(FrameType::RevoluteJoint);
        auto  r_infos = revolute.dofInfos();
        r_infos[0].axis = vn::math::Vec3d(scale, 0.0, 0.0);
        revolute.setDofInfos(r_infos);
        const auto turned = revolute.transform(Q{ vn::math::PI_HALF });
        EXPECT_TRUE(turned.rotation.isUnit(1e-9));
        const auto rotated_y = turned.rotation * vn::math::Vec3d(0.0, 1.0, 0.0);
        EXPECT_NEAR(rotated_y.x, 0.0, 1e-12);
        EXPECT_NEAR(rotated_y.y, 0.0, 1e-12);
        EXPECT_NEAR(rotated_y.z, 1.0, 1e-12);
    }
}

TEST(WorkcellTest, InitWithANullDefinitionClearsTheDevice)
{
    MotionDevice robot(u8"robot");
    robot.init(makeRobotData());
    ASSERT_TRUE(robot.isValid());
    ASSERT_NE(robot.kinematics(), nullptr);

    // Device::init's contract says a null definition leaves the device uninitialized; a derived device must not wrap
    // that null into an empty definition initDevice() would reject as having no base link.
    EXPECT_NO_THROW(robot.init(nullptr));
    EXPECT_FALSE(robot.isValid());
    EXPECT_EQ(robot.kinematics(), nullptr);
    EXPECT_TRUE(robot.links().empty());
    EXPECT_TRUE(robot.joints().empty());
    EXPECT_EQ(robot.getNumEnds(), 0u);
    EXPECT_TRUE(robot.homeQ().empty());

    // A cleared device can still be initialized again.
    robot.init(makeRobotData());
    EXPECT_TRUE(robot.isValid());
    ASSERT_NE(robot.kinematics(), nullptr);
    EXPECT_EQ(robot.kinematics()->dof(), 2u);

    Scanner scanner(u8"scanner");
    auto   sdata = std::make_unique<ScannerData>();
    sdata->links.push_back(std::make_unique<Link>(u8"base_link"));
    auto camera = std::make_unique<Scanner::Camera>();
    camera->frame_name = u8"camera0";
    sdata->cameras.push_back(std::move(camera));
    scanner.init(std::move(sdata));
    ASSERT_TRUE(scanner.isValid());
    ASSERT_EQ(scanner.cameras().size(), 1u);

    EXPECT_NO_THROW(scanner.init(nullptr));
    EXPECT_FALSE(scanner.isValid());
    EXPECT_TRUE(scanner.cameras().empty());
    EXPECT_TRUE(scanner.projectors().empty());
}

TEST(WorkcellTest, ReinitRestoresTheSubclassDefaultKind)
{
    auto data  = makeRobotData();
    data->kind = DeviceKind::Manipulator;

    MotionDevice robot(u8"robot");
    robot.init(std::move(data));
    ASSERT_EQ(robot.deviceKind(), DeviceKind::Manipulator);

    // A definition that names no kind leaves the subclass default in force (Other for a MotionDevice), not the kind
    // the previous definition named.
    robot.init(makeRobotData());
    EXPECT_EQ(robot.deviceKind(), DeviceKind::Other);

    // A Scanner keeps its own default kind through a silent definition.
    Scanner scanner(u8"scanner");
    auto    sdata = std::make_unique<ScannerData>();
    sdata->links.push_back(std::make_unique<Link>(u8"base_link"));
    scanner.init(std::move(sdata));
    EXPECT_EQ(scanner.deviceKind(), DeviceKind::Scanner);
}

TEST(WorkcellTest, GetQKeepsOneSlotPerDofWhenAJointIsAbsentFromTheState)
{
    Workcell cell;
    auto     robot = std::make_unique<MotionDevice>(u8"robot");
    robot->init(makeRobotData());
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell.addObject(std::move(robot)));
    ASSERT_NE(robot_ptr, nullptr);
    ASSERT_EQ(robot_ptr->joints().size(), 2u);

    // A state that was never set up reads zero for every joint of the device, one slot per dof.
    kinematics::State unset_state;
    EXPECT_EQ(robot_ptr->getQ(unset_state), (kinematics::Q{ 0.0, 0.0 }));

    // A state set up on a middle frame registers only that subtree: the first joint is absent and must not shift the
    // second joint's value into its slot.
    kinematics::State partial_state;
    partial_state.setup(robot_ptr->joints()[1]);
    partial_state.qstate(robot_ptr->joints()[1]).setQ(robot_ptr->joints()[1], kinematics::Q{ 0.5 });
    EXPECT_EQ(robot_ptr->getQ(partial_state), (kinematics::Q{ 0.0, 0.5 }));
}

TEST(WorkcellTest, ScannerPartsBindToFramesAndTheMeasurementVolumeIsOne)
{
    auto data            = std::make_unique<ScannerData>();
    data->metadata.name  = u8"scanner_model";
    data->metadata.model = u8"LS-100";

    auto base_link = std::make_unique<Link>(u8"base_link");
    data->links.push_back(std::move(base_link));

    auto camera                            = std::make_unique<Scanner::Camera>();
    camera->frame_name                     = u8"camera0";
    camera->width                          = 1920;
    camera->height                         = 1080;
    camera->near_plane                     = 10.0;
    camera->far_plane                      = 2000.0;
    camera->calibrated_intrinsics.focal_x  = 1400.0;
    camera->calibrated_intrinsics.focal_y  = 1400.0;
    camera->calibrated_intrinsics.center_x = 960.0;
    camera->calibrated_intrinsics.center_y = 540.0;
    data->cameras.push_back(std::move(camera));

    auto projector        = std::make_unique<Scanner::Projector>();
    projector->frame_name = u8"projector0";
    projector->width      = 912;
    projector->height     = 1140;
    data->projectors.push_back(std::move(projector));

    data->measurement_parameters.origin_frame_name   = u8"camera0";
    data->measurement_parameters.best_plane.width    = 100.0;
    data->measurement_parameters.best_plane.height   = 80.0;
    data->measurement_parameters.best_plane.distance = 500.0;

    Scanner scanner(u8"scanner");
    scanner.baseFrame()->setName(u8"camera0");

    // Clone the definition before it is transferred to the scanner.
    auto cloned = data->clone();
    ASSERT_TRUE(cloned);

    scanner.init(std::move(data));

    EXPECT_EQ(scanner.deviceKind(), DeviceKind::Scanner);
    EXPECT_TRUE(scanner.isValid());

    ASSERT_EQ(scanner.cameras().size(), 1u);
    ASSERT_EQ(scanner.projectors().size(), 1u);
    EXPECT_EQ(scanner.cameras()[0]->frame_name, u8"camera0");
    EXPECT_EQ(scanner.projectors()[0]->frame_name, u8"projector0");

    // The camera frame binds to the base frame by name; the projector frame
    // name has no matching frame in the tree and stays null.
    EXPECT_EQ(scanner.cameras()[0]->frame, scanner.baseFrame());
    EXPECT_EQ(scanner.projectors()[0]->frame, nullptr);

    // The design pose is the bound frame's own fixed transform (identity by default).
    expectNear(scanner.cameras()[0]->designTransform(), Isometry3d{});

    // A field of view is derived from the intrinsics and the resolution, never stored beside them.
    const double expected_fov = 2.0 * std::atan(1920.0 / (2.0 * 1400.0));
    EXPECT_NEAR(scanner.cameras()[0]->fovH(), expected_fov, 1.0e-12);
    EXPECT_NEAR(scanner.measurementParameters().best_plane.fovH(), 2.0 * std::atan(100.0 / (2.0 * 500.0)), 1.0e-12);

    // The measurement volume is the definition's one value and its origin binds like a part's frame.
    EXPECT_EQ(scanner.measurementParameters().origin_frame, scanner.baseFrame());

    // Replacing the volume writes the definition data and binds a name-only value against this device's frames.
    Scanner::MeasurementParameters replaced;
    replaced.origin_frame_name   = u8"projector0"; // names no frame of this device
    replaced.near_plane.distance = 100.0;
    scanner.setMeasurementParameters(replaced);
    EXPECT_EQ(scanner.measurementParameters().origin_frame, nullptr);
    EXPECT_DOUBLE_EQ(scanner.measurementParameters().near_plane.distance, 100.0);
    replaced.origin_frame_name = u8"camera0";
    scanner.setMeasurementParameters(replaced);
    EXPECT_EQ(scanner.measurementParameters().origin_frame, scanner.baseFrame());

    // Cloning preserves cameras but clears the frame binding.
    auto* const cloned_scanner_data = dynamic_cast<ScannerData*>(cloned.get());
    ASSERT_NE(cloned_scanner_data, nullptr);
    ASSERT_EQ(cloned_scanner_data->cameras.size(), 1u);
    EXPECT_EQ(cloned_scanner_data->cameras[0]->frame, nullptr);
    EXPECT_EQ(cloned_scanner_data->cameras[0]->frame_name, u8"camera0");
    EXPECT_EQ(cloned_scanner_data->measurement_parameters.origin_frame, nullptr);
    EXPECT_EQ(cloned_scanner_data->measurement_parameters.origin_frame_name, u8"camera0");
    EXPECT_DOUBLE_EQ(cloned_scanner_data->measurement_parameters.best_plane.distance, 500.0);
}

TEST(FrameTest, FrameInWorldAndFrameInFrame)
{
    Frame world;
    world.setName(u8"world");
    Frame j1;
    j1.setName(u8"j1");
    Frame j2;
    j2.setName(u8"j2");
    Frame tool;
    tool.setName(u8"tool");

    world.addChild(&j1);
    j1.addChild(&j2);
    j2.addChild(&tool);

    // Set fixed transforms: world -> j1 (x+10), j1 -> j2 (y+20),
    // j2 -> tool (z+30).
    Isometry3d t1;
    t1.translation = Point3d{ 10.0, 0.0, 0.0 };
    j1.setFixedTransform(t1);
    Isometry3d t2;
    t2.translation = Point3d{ 0.0, 20.0, 0.0 };
    j2.setFixedTransform(t2);
    Isometry3d t3;
    t3.translation = Point3d{ 0.0, 0.0, 30.0 };
    tool.setFixedTransform(t3);

    State state;

    // tool in world: t1 * t2 * t3.
    const auto tool_in_world = Frame::frameInWorld(&tool, state);
    const auto expected      = t1 * t2 * t3;
    expectNear(tool_in_world, expected);

    // j1 in world is just t1.
    expectNear(Frame::frameInWorld(&j1, state), t1);

    // frameInFrame(world, j1) maps a point in world to j1 coords.
    const auto world_in_j1 = Frame::frameInFrame(&world, &j1, state);
    expectNear(world_in_j1, t1.inverted());

    // frameInFrame(tool, j2) maps a point in tool to j2 coords.
    expectNear(Frame::frameInFrame(&tool, &j2, state), t3);

    // frameInFrame with the same frame is identity.
    expectNear(Frame::frameInFrame(&j2, &j2, state), Isometry3d{});

    // Frames from different trees are rejected.
    Frame other_world;
    EXPECT_THROW(Frame::frameInFrame(&j1, &other_world, state), std::invalid_argument);
    EXPECT_THROW(Frame::frameInWorld(nullptr, state), std::invalid_argument);
}

TEST(FrameTest, JointTransformUsesState)
{
    // world -> j1 (revolute about world Z).
    Frame   world;
    Joint   j1(FrameType::RevoluteJoint);
    DofInfo dof;
    dof.type = DofType::RevoluteJoint;
    dof.axis = Vec3d{ 0.0, 0.0, 1.0 };
    j1.setDofInfos({ dof });
    world.addChild(&j1);

    State state;
    state.setup(&world);
    state.qstate(&world).setQ(&j1, Q{ 3.141592653589793 / 2.0 });

    // Rotating 90° about Z maps the local X axis to world +Y.
    const auto j1_in_world = Frame::frameInWorld(&j1, state);
    const auto x_axis      = j1_in_world * Vec3d{ 1.0, 0.0, 0.0 };
    EXPECT_NEAR(x_axis[0], 0.0, 1e-9);
    EXPECT_NEAR(x_axis[1], 1.0, 1e-9);
    EXPECT_NEAR(x_axis[2], 0.0, 1e-9);

    // The explicit-q overload matches the state-based transform.
    expectNear(j1.transform(Q{ 3.141592653589793 / 2.0 }), j1_in_world);

    // A joint value vector with the wrong size is rejected instead of silently returning the fixed transform.
    EXPECT_THROW(j1.transform(Q{}), std::invalid_argument);

    // The identity joint value leaves the frame unchanged.
    state.qstate(&world).setQ(&j1, Q{ 0.0 });
    expectNear(Frame::frameInWorld(&j1, state), Isometry3d{});
}
