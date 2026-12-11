#include <robotstudio/kit/SceneEdit.hpp>

#include <exception>
#include <utility>
#include <vector>

#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/Coordinate.hpp>
#include <vine/robotics/workcell/Visual.hpp>

#include "GeometryBuild.hpp"
#include "PoseConvention.hpp"

namespace robotstudio::kit
{

namespace
{

/**
 * @brief The scene object a name resolves to, or the sentence that refused the name.
 *
 * @details
 * - ONE NAME RULE FOR EVERY SCENE EDIT: an unknown name is the first way an edit cannot act, and its sentence is
 *   written here once, so a placement and a body edit cannot answer the same miss differently (`G1`, `G6`).
 * - The class is the one all scene objects share: a placement moves a device, a body or a coordinate, while a body
 *   edit narrows the answer afterwards (`2.42`, `G1`).
 *
 * @param cell        The workcell being edited.
 * @param object_name The name to resolve.
 * @param reason      Receives the refusal; empty when the object is returned.
 * @return The object, or null with @p reason set.
 */
vn::robotics::workcell::SceneObject* sceneObjectOf(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                                   vn::String& reason)
{
    vn::robotics::workcell::SceneObject* const object = cell.findObject(object_name);
    if (object == nullptr) {
        reason = vn::String(u8"no object named '") + object_name + vn::String(u8"' exists");
    }
    return object;
}

/**
 * @brief The rigid object a collision edit names, or the sentence that refused the name.
 *
 * @details
 * - ONE OWNER RULE for the scene collision edits: the name is resolved by `sceneObjectOf()`, and the one thing left to
 *   state is that the body must be a `RigidObject`.
 * - A device is a scene object but its links' bodies are its DEFINITION's; editing them here would leave the package
 *   and the scene disagreeing about who owns the geometry (`G1`, `G13`).
 *
 * @param cell        The workcell being edited.
 * @param object_name The name to resolve.
 * @param reason      Receives the refusal; empty when the object is returned.
 * @return The object, or null with @p reason set.
 */
vn::robotics::workcell::RigidObject* rigidObjectOf(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                                   vn::String& reason)
{
    vn::robotics::workcell::SceneObject* const object = sceneObjectOf(cell, object_name, reason);
    if (object == nullptr) {
        return nullptr;
    }
    auto* const rigid = dynamic_cast<vn::robotics::workcell::RigidObject*>(object);
    if (rigid == nullptr) {
        reason = vn::String(u8"'") + object_name +
                 vn::String(u8"' is not a rigid object; a device's link bodies are edited in its definition");
        return nullptr;
    }
    return rigid;
}

} // namespace

EditResult addRigidObject(vn::robotics::workcell::Workcell& cell, std::unique_ptr<vn::robotics::workcell::RigidObject> object,
                          vn::raw_ptr<vn::robotics::kinematics::Frame> parent)
{
    if (object == nullptr) {
        return { false, false, vn::String(u8"no object was given") };
    }

    if (cell.addObject(std::move(object), parent) == nullptr) {
        return { false, false, vn::String(u8"the object could not be added (its name is taken or the mount frame is invalid)") };
    }
    return { true, true, {} };
}

EditResult addDevice(vn::robotics::workcell::Workcell& cell, std::unique_ptr<vn::robotics::workcell::Device> device,
                     vn::raw_ptr<vn::robotics::kinematics::Frame> parent)
{
    if (device == nullptr) {
        return { false, false, vn::String(u8"no device was given") };
    }

    // The name is captured before the workcell takes ownership, so the refusal can state what it could not add.
    const vn::String name = device->name();
    if (cell.addObject(std::move(device), parent) == nullptr) {
        return { false, false, vn::String(u8"a device named '") + name +
                               vn::String(u8"' could not be added (its name is taken or the mount frame is invalid)") };
    }
    return { true, true, {} };
}

EditResult addCoordinate(vn::robotics::workcell::Workcell& cell, const vn::String& name,
                         vn::raw_ptr<vn::robotics::kinematics::Frame> parent)
{
    // A coordinate's name is its whole identity, and the workcell would accept an unnamed object: refusing here is what
    // keeps a scene free of an object that cannot be selected, saved or created again.
    if (name.empty()) {
        return { false, false, vn::String(u8"a coordinate needs a name") };
    }

    if (cell.addObject(std::make_unique<vn::robotics::workcell::Coordinate>(name), parent) == nullptr) {
        return { false, false, vn::String(u8"a coordinate named '") + name +
                               vn::String(u8"' could not be added (its name is taken or the mount frame is invalid)") };
    }
    return { true, true, {} };
}

RigidObjectReadResult readRigidObject(const std::filesystem::path& path, const vn::String& name, vn::progress::ProgressRange progress)
{
    if (path.empty()) {
        return { nullptr, vn::String(u8"no mesh file was named") };
    }

    // ONE MESH DOOR: the geometry row and this reader ask the same function, so the formats, the unit scaling and the
    // error sentence are stated once (`G1`).
    const ShapeBuildResult built = readShapeFile(vn::String(path.u8string()), std::move(progress));
    if (!built) {
        return { nullptr, built.reason };
    }

    const vn::String object_name = name.empty() ? vn::String::fromLocal8Bit(path.stem().string().c_str()) : name;

    auto object = std::make_unique<vn::robotics::workcell::RigidObject>(object_name);
    vn::robotics::workcell::Visual visual;
    visual.setShape(built.shape);
    object->setVisuals({ visual });
    return { std::move(object), {} };
}

EditResult addRigidObjectFromFile(vn::robotics::workcell::Workcell& cell, const std::filesystem::path& path, const vn::String& name,
                                  vn::raw_ptr<vn::robotics::kinematics::Frame> parent, vn::progress::ProgressRange progress)
{
    RigidObjectReadResult read = readRigidObject(path, name, std::move(progress));
    if (read.object == nullptr) {
        return { false, false, std::move(read.reason) };
    }
    return addRigidObject(cell, std::move(read.object), parent);
}

EditResult removeObject(vn::robotics::workcell::Workcell& cell, const vn::String& name)
{
    if (!cell.removeObject(name)) {
        return { true, false, vn::String(u8"no object named ") + name };
    }
    return { true, true, {} };
}

EditResult renameObject(vn::robotics::workcell::Workcell& cell, vn::robotics::workcell::SceneObject& object, const vn::String& new_name)
{
    const vn::String old_name = object.name();
    if (old_name == new_name) {
        return { true, false, vn::String(u8"the name is already ") + new_name };
    }
    if (!cell.changeObjectName(&object, new_name)) {
        return { false, false, vn::String(u8"the name could not be changed (empty or already taken)") };
    }
    return { true, true, {} };
}

EditResult mountObject(vn::robotics::workcell::Workcell& cell, vn::robotics::workcell::SceneObject& object,
                       vn::raw_ptr<vn::robotics::kinematics::Frame> parent)
{
    // The world frame is what a null parent names, exactly as `Workcell::addObject` reads it; passing the null through
    // would be refused by `changeObjectParent`, which requires a frame of this workcell.
    vn::raw_ptr<vn::robotics::kinematics::Frame> target = parent != nullptr ? parent : cell.worldFrame();
    if (object.baseFrame() != nullptr && object.baseFrame()->parent() == target) {
        return { true, false, vn::String(u8"the object is already mounted there") };
    }
    if (!cell.changeObjectParent(&object, target)) {
        return { false, false, vn::String(u8"the frame cannot hold this object") };
    }
    return { true, true, {} };
}

ObjectPose objectPose(const vn::robotics::workcell::SceneObject& object,
                      vn::raw_ptr<const vn::robotics::kinematics::Frame> reference,
                      const vn::robotics::kinematics::State& state)
{
    ObjectPose pose;
    pose.reference = reference;

    const vn::math::Isometry3d tf = vn::robotics::kinematics::Frame::frameInFrame(object.baseFrame(), reference, state);
    pose.offset_mm                = { tf.translation.x, tf.translation.y, tf.translation.z };
    pose.rotation_deg             = detail::rotationOfPose(tf);
    return pose;
}

EditResult setObjectPose(vn::robotics::workcell::Workcell& cell, const vn::String& object_name, const ObjectPose& pose,
                         const vn::robotics::kinematics::State& state)
{
    if (pose.reference == nullptr) {
        return { false, false, vn::String(u8"a pose needs a reference frame") };
    }

    vn::String                           reason;
    vn::robotics::workcell::SceneObject* const object = sceneObjectOf(cell, object_name, reason);
    if (object == nullptr) {
        return { false, false, std::move(reason) };
    }

    // The reference is a frame of THIS workcell: the world frame answers no object, every other frame answers its owner.
    if (pose.reference != cell.worldFrame() && cell.findObject(pose.reference) == nullptr) {
        return { false, false, vn::String(u8"the reference frame is not part of this workcell") };
    }

    const vn::raw_ptr<vn::robotics::kinematics::Frame> parent = object->baseFrame()->parent();
    if (parent == nullptr) {
        return { false, false, vn::String(u8"the object has no parent frame to be placed in") };
    }

    // Stated in the reference, stored in the parent: the one composition this edit makes (`2.44`).
    const vn::math::Isometry3d tf = vn::robotics::kinematics::Frame::frameInFrame(pose.reference, parent, state) *
                                    detail::poseTransform(pose.offset_mm, pose.rotation_deg);
    if (detail::samePose(object->baseFrame()->fixedTransform(), tf)) {
        return { true, false, {} };
    }

    object->setBaseTransform(tf);
    return { true, true, {} };
}

EditResult applyQ(vn::robotics::workcell::MotionDevice& device, const vn::robotics::kinematics::Q& q, vn::robotics::kinematics::State& state)
{
    auto* kinematics = device.kinematics();
    if (kinematics == nullptr) {
        return { false, false, vn::String(u8"the device has no kinematics") };
    }
    if (q.size() != kinematics->dof()) {
        return { false, false, vn::String(u8"the joint count does not match the device") };
    }
    if (device.getQ(state) == q) {
        return { true, false, {} };
    }

    try {
        device.setQ(q, state);
        return { true, true, {} };
    }
    catch (const std::exception& e) {
        return { false, false, vn::String::fromUtf8(e.what()) };
    }
}

EditResult applyHome(vn::robotics::workcell::MotionDevice& device, vn::robotics::kinematics::State& state)
{
    const vn::robotics::kinematics::Q& home = device.homeQ();
    if (home.empty()) {
        return { false, false, vn::String(u8"the device has no home configuration") };
    }
    return applyQ(device, home, state);
}

EditResult setHome(vn::robotics::workcell::MotionDevice& device, const vn::robotics::kinematics::Q& q)
{
    if (q.empty()) {
        return { false, false, vn::String(u8"the device has no joint values to store as home") };
    }
    if (device.homeQ() == q) {
        return { true, false, {} };
    }
    device.setHomeQ(q);
    return { true, true, {} };
}

EditResult addObjectCollision(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                              const vn::intrusive_ptr<vn::models::Shape>& shape,
                              const GeometryPlacement& placement)
{
    vn::String                      reason;
    vn::robotics::workcell::RigidObject* const rigid = rigidObjectOf(cell, object_name, reason);
    if (rigid == nullptr) {
        return { false, false, std::move(reason) };
    }

    // The body rule is the kit's one (`addCollisionBody`): this function only decides which body of this WORKCELL it is.
    if (vn::String refused = addCollisionBody(*rigid, shape, placement); !refused.empty()) {
        return { false, false, std::move(refused) };
    }
    return { true, true, {} };
}

EditResult addObjectVisual(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                           const vn::intrusive_ptr<vn::models::Shape>& shape, const GeometryPlacement& placement)
{
    vn::String                      reason;
    vn::robotics::workcell::RigidObject* const rigid = rigidObjectOf(cell, object_name, reason);
    if (rigid == nullptr) {
        return { false, false, std::move(reason) };
    }

    if (vn::String refused = addVisualBody(*rigid, shape, placement); !refused.empty()) {
        return { false, false, std::move(refused) };
    }
    return { true, true, {} };
}

EditResult removeObjectCollision(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                 std::size_t collision_index)
{
    vn::String                      reason;
    vn::robotics::workcell::RigidObject* const rigid = rigidObjectOf(cell, object_name, reason);
    if (rigid == nullptr) {
        return { false, false, std::move(reason) };
    }

    if (vn::String refused = removeCollisionBody(*rigid, collision_index); !refused.empty()) {
        return { false, false,
                 vn::String(u8"object '") + object_name + vn::String(u8"' ") + std::move(refused) };
    }
    return { true, true, {} };
}

EditResult removeObjectVisual(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                              std::size_t visual_index)
{
    vn::String                      reason;
    vn::robotics::workcell::RigidObject* const rigid = rigidObjectOf(cell, object_name, reason);
    if (rigid == nullptr) {
        return { false, false, std::move(reason) };
    }

    if (vn::String refused = removeVisualBody(*rigid, visual_index); !refused.empty()) {
        return { false, false,
                 vn::String(u8"object '") + object_name + vn::String(u8"' ") + std::move(refused) };
    }
    return { true, true, {} };
}

EditResult setObjectCollision(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                              std::size_t collision_index, const vn::intrusive_ptr<vn::models::Shape>& shape,
                              const GeometryPlacement& placement)
{
    vn::String                                 reason;
    vn::robotics::workcell::RigidObject* const rigid = rigidObjectOf(cell, object_name, reason);
    if (rigid == nullptr) {
        return { false, false, std::move(reason) };
    }

    std::vector<vn::robotics::workcell::Collision>& collisions = rigid->collisions();
    if (collision_index >= collisions.size()) {
        return { false, false,
                 vn::String(u8"object '") + object_name + vn::String(u8"' has no collision at index ") +
                   vn::String::number(static_cast<long long>(collision_index)) };
    }

    // The stored geometry is compared with the stated one before the body rule runs: the same numbers again is a no-op
    // the document must not commit (`G4`).
    const vn::intrusive_ptr<vn::models::Shape>& current = collisions[collision_index].shape();
    if (shape != nullptr && current != nullptr &&
        detail::statesSameGeometry(*current, collisions[collision_index].tf(), *shape, placement)) {
        return { true, false, {} };
    }

    if (vn::String refused = setCollisionBody(*rigid, collision_index, shape, placement); !refused.empty()) {
        return { false, false, std::move(refused) };
    }
    return { true, true, {} };
}

EditResult setObjectVisual(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                           std::size_t visual_index, const vn::intrusive_ptr<vn::models::Shape>& shape,
                           const GeometryPlacement& placement)
{
    vn::String                                 reason;
    vn::robotics::workcell::RigidObject* const rigid = rigidObjectOf(cell, object_name, reason);
    if (rigid == nullptr) {
        return { false, false, std::move(reason) };
    }

    std::vector<vn::robotics::workcell::Visual>& visuals = rigid->visuals();
    if (visual_index >= visuals.size()) {
        return { false, false,
                 vn::String(u8"object '") + object_name + vn::String(u8"' has no visual at index ") +
                   vn::String::number(static_cast<long long>(visual_index)) };
    }

    const vn::intrusive_ptr<vn::models::Shape>& current = visuals[visual_index].shape();
    if (shape != nullptr && current != nullptr &&
        detail::statesSameGeometry(*current, visuals[visual_index].tf(), *shape, placement)) {
        return { true, false, {} };
    }

    if (vn::String refused = setVisualBody(*rigid, visual_index, shape, placement); !refused.empty()) {
        return { false, false, std::move(refused) };
    }
    return { true, true, {} };
}

} // namespace robotstudio::kit
