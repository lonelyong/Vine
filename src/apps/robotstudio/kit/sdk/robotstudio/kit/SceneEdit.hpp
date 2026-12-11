#pragma once

#include "kit_global.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>

#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

/**
 * @brief The kit's scene edits: one composition over `Workcell`, each answering what it did.
 *
 * @details
 * - A command and a panel never re-implement a name check, a cycle check or a mount rule: every edit goes through
 *   `Workcell`'s own verb, and this layer adds the answer the command layer needs (`ok` / `changed` / `reason`).
 * - The functions never announce: the document that owns the workcell decides when the change is broadcast
 *   (`ContentDocument::commitChange()` in the plugin), which is what lets a headless test drive the kit.
 */
namespace robotstudio::kit
{

/**
 * @brief What one edit did.
 *
 * @details
 * - `ok` is "the edit ran, or there was nothing to do"; `changed` says the workcell is different; `reason` carries
 *   the sentence a command shows when the edit refused (`ok == false`) or explains a no-op.
 */
struct ROBOTSTUDIO_KIT_API EditResult {
    /// false when the edit refused; true otherwise (including a no-op).
    bool ok{ false };
    /// true when the workcell is different from before the call.
    bool changed{ false };
    /// Why the edit refused or did nothing; empty on a real change.
    vn::String reason;
};

/**
 * @brief Adds a rigid object at a mount frame.
 *
 * @param cell    The workcell to edit.
 * @param object  The object to add; the workcell takes ownership on success.
 * @param parent  The mount frame, or null for the world frame.
 * @return Whether the object was added.
 */
ROBOTSTUDIO_KIT_API EditResult addRigidObject(vn::robotics::workcell::Workcell& cell, std::unique_ptr<vn::robotics::workcell::RigidObject> object,
                                              vn::raw_ptr<vn::robotics::kinematics::Frame> parent = nullptr);

/**
 * @brief Adds one device to a workcell at a mount frame.
 *
 * @details
 * - THE SCENE'S OTHER KIND OF OBJECT: a device read from its package is a `SceneObject` like a rigid object, so a scene
 *   composes robots the same way it composes parts - the workcell takes the instance and its frame tree poses it
 *   (`G1`, `2.19`).
 * - It refuses what `Workcell::addObject()` refuses (a taken name, an object owned elsewhere, a mount frame of another
 *   workcell or one that would close a cycle), and names the device in the sentence (`G4`).
 * - The device brings its own frame subtree (links and joints), so a document must install this through its STRUCTURE
 *   edit, which re-sets the state on the world frame before committing (`2.19`, `P10`).
 *
 * @param cell   The workcell to edit.
 * @param device The device to add; the workcell takes ownership on success.
 * @param parent The mount frame, or null for the world frame.
 * @return `changed == true` when the device was added, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult addDevice(vn::robotics::workcell::Workcell& cell,
                                         std::unique_ptr<vn::robotics::workcell::Device> device,
                                         vn::raw_ptr<vn::robotics::kinematics::Frame> parent = nullptr);

/**
 * @brief Adds one coordinate (reference frame) to a workcell at a mount frame.
 *
 * @details
 * - A COORDINATE IS ITS NAME AND ITS POSE: it carries no body and no attributes, so the scene can hold a pose that
 *   matters without geometry standing in for it (`G1`, `G8`). Its frame joins the frame tree like any other object's, so
 *   a document installs it through its STRUCTURE edit (`2.19`).
 * - An EMPTY NAME is refused here, not by the workcell: the workcell accepts an unnamed object, but a coordinate's name
 *   is its whole identity - an unnamed one cannot be selected, written to a package or created again.
 * - A name the scene already uses, an object owned by another workcell and a mount frame that belongs elsewhere or
 *   would close a cycle are refused with the same sentence `Workcell::addObject()` answers (`G4`).
 *
 * @param cell   The workcell to edit.
 * @param name   The coordinate's name; must not be empty, and must be unused in @p cell.
 * @param parent The mount frame, or null for the world frame.
 * @return `changed == true` when the coordinate was added, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult addCoordinate(vn::robotics::workcell::Workcell& cell, const vn::String& name,
                                             vn::raw_ptr<vn::robotics::kinematics::Frame> parent = nullptr);

/**
 * @brief One rigid object read from a mesh file.
 *
 * @details
 * - The read is separated from the edit so a command can run it on a worker: a mesh file is I/O and parsing, while
 *   installing it is a workcell edit that must stay on the document's thread.
 */
struct ROBOTSTUDIO_KIT_API RigidObjectReadResult {
    /// The object, or null when the read failed.
    std::unique_ptr<vn::robotics::workcell::RigidObject> object;
    /// Why the read failed; empty on success.
    vn::String reason;
};

/**
 * @brief Reads a rigid object whose visual is a mesh file, without touching a workcell.
 *
 * @details
 * - The mesh is read with `vn::meshio` and merged into one shape; a structure in the source is not kept, because a
 *   rigid object is one body with one placement. A caller that needs a node tree uses the device/scene formats.
 * - The object is not owned by any workcell yet: `addRigidObject` installs it, which is the edit `EditResult` answers.
 *
 * @param path     The mesh file to read.
 * @param name     The object name; empty asks for the file's stem.
 * @param progress Reporting range for the read; may be empty.
 * @return The object, or the reason it could not be read.
 */
ROBOTSTUDIO_KIT_API RigidObjectReadResult readRigidObject(const std::filesystem::path& path, const vn::String& name,
                                                    vn::progress::ProgressRange progress = {});

/**
 * @brief Adds a rigid object whose visual is a mesh file.
 *
 * @details
 * - This is `readRigidObject` followed by `addRigidObject`; a caller that wants the read on a worker calls the two
 *   steps itself.
 *
 * @param cell     The workcell to edit.
 * @param path     The mesh file to read.
 * @param name     The object name; empty asks for the file's stem.
 * @param parent   The mount frame, or null for the world frame.
 * @param progress Reporting range for the read; may be empty.
 * @return Whether the object was added, and why not.
 */
ROBOTSTUDIO_KIT_API EditResult addRigidObjectFromFile(vn::robotics::workcell::Workcell& cell, const std::filesystem::path& path, const vn::String& name,
                                                      vn::raw_ptr<vn::robotics::kinematics::Frame> parent = nullptr,
                                                      vn::progress::ProgressRange progress = {});

/**
 * @brief Removes an object by name.
 *
 * @param cell The workcell to edit.
 * @param name The object name.
 * @return `changed == true` when an object was removed; an unknown name is `ok` with no change and a reason.
 */
ROBOTSTUDIO_KIT_API EditResult removeObject(vn::robotics::workcell::Workcell& cell, const vn::String& name);

/**
 * @brief Renames an object, keeping names unique.
 *
 * @param cell     The workcell to edit.
 * @param object   The object to rename; must belong to @p cell.
 * @param new_name The new name; non-empty and unused.
 * @return Whether the object was renamed.
 */
ROBOTSTUDIO_KIT_API EditResult renameObject(vn::robotics::workcell::Workcell& cell, vn::robotics::workcell::SceneObject& object, const vn::String& new_name);

/**
 * @brief Re-parents an object onto another frame.
 *
 * @details
 * - A null @p parent names the workcell's world frame, like `addObject`; a move that changes nothing answers
 *   `changed == false`, so a caller does not dirty a document for an edit the user did not make.
 * - The frame must belong to @p cell and must not be the object's own frame or one inside its subtree.
 *
 * @param cell   The workcell to edit.
 * @param object The object to move; must belong to @p cell.
 * @param parent The new mount frame, or null for the world frame.
 * @return Whether the object was re-parented.
 */
ROBOTSTUDIO_KIT_API EditResult mountObject(vn::robotics::workcell::Workcell& cell, vn::robotics::workcell::SceneObject& object,
                                           vn::raw_ptr<vn::robotics::kinematics::Frame> parent);

/**
 * @brief A scene object's base frame as six numbers in a reference frame.
 *
 * @details
 * - THE POSE A MOVER SHOWS: the object's base frame read in `reference`, as millimetres and an extrinsic-XYZ rotation
 *   in degrees - the one pose convention `JointSpec` and `GeometryPlacement` state, so a mover and a joint cannot read
 *   the same numbers differently (`G6`).
 * - THE REFERENCE IS PART OF THE VALUE: the same object states different numbers in different frames, so a pose that
 *   did not name its frame would be a second, undocumented convention (`G4`).
 * - A reference is the workcell's world frame or any frame of one of its objects (a base frame, a link, a joint, a
 *   device's end); `Workcell::worldFrame()` and `Workcell::allFrames()` are where a surface reads them.
 */
struct ROBOTSTUDIO_KIT_API ObjectPose {
    /// The frame the numbers are read in and written against; never null in a value this kit produced.
    vn::raw_ptr<const vn::robotics::kinematics::Frame> reference;
    /// The object's base frame in `reference`, millimetres.
    vn::math::Vec3d offset_mm{ 0.0, 0.0, 0.0 };
    /// The object's base frame in `reference`, degrees, extrinsic XYZ (X applied first).
    vn::math::Vec3d rotation_deg{ 0.0, 0.0, 0.0 };
};

/**
 * @brief Reads one scene object's base frame as six numbers in a reference frame.
 *
 * @details
 * - THE READ HALF of `setObjectPose()`: what a mover fills its fields with in the frame the user picked.
 * - A reference frame that moves (a device's end frame, a joint) is composed through @p state, so the numbers are the
 *   pose of the object's base frame in the frame AS THE SCENE CURRENTLY POSES IT (`G1`).
 *
 * @warning
 * - Both frames must lie in one workcell frame tree; `Frame::frameInFrame()` refuses frames from different trees with
 *   an exception, because a pose between two trees names no rigid motion. A caller reads `reference` from the object's
 *   own workcell.
 *
 * @param object    The scene object to read; must be part of a workcell.
 * @param reference The frame the numbers are stated in; must not be null.
 * @param state     The scene state that poses any joint between the two frames.
 * @return The object's base frame in @p reference, and that frame.
 */
ROBOTSTUDIO_KIT_API ObjectPose objectPose(const vn::robotics::workcell::SceneObject& object,
                                          vn::raw_ptr<const vn::robotics::kinematics::Frame> reference,
                                          const vn::robotics::kinematics::State& state);

/**
 * @brief Places one scene object's base frame at a pose stated in a reference frame.
 *
 * @details
 * - ONE PLACEMENT, ONE CONTENT EDIT: the six numbers are composed through the reference frame into the object's PARENT
 *   frame, so a surface may state a pose against the world, another object or a device frame while the workcell stores
 *   the one transform its package writes (`G1`, `G13`).
 * - The frame tree does not change, so a document commits one content change and the state stays as it is (`2.19`); a
 *   move takes the object's whole subtree with it.
 * - A pose that states what the object already holds answers `changed == false`, so a surface that re-applies its fields
 *   does not dirty the document (`G4`).
 * - The reference must be a frame of @p cell (the world frame or a frame of one of its objects), and the object must
 *   belong to @p cell: a pose stated against a frame of another workcell would place the object in a tree it is not in
 *   (`C12`).
 *
 * @param cell        The workcell being edited.
 * @param object_name The scene object to place; a name no object answers is refused.
 * @param pose        The six numbers and the reference frame they are stated in; a null reference is refused.
 * @param state       The scene state that poses any joint between the reference and the object's parent.
 * @return `changed == true` when the base frame moved, or the sentence that refused the placement.
 */
ROBOTSTUDIO_KIT_API EditResult setObjectPose(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                             const ObjectPose& pose, const vn::robotics::kinematics::State& state);

/**
 * @brief Appends one collision geometry to a scene rigid object's body.
 *
 * @details
 * - The scene counterpart of `addLinkCollision()`: the owner is a SCENE OBJECT name, and it must name a `RigidObject`.
 *   A device is refused with that sentence, because a device's link bodies belong to its definition and are edited as a
 *   definition edit (`2.33`), never through the scene.
 * - A body changes no frame, so the state still fits the tree; the document that owns the workcell commits one content
 *   change (`2.19`).
 * - The shape is already built: a file-backed geometry was read before this call, so a scene edit never pays for IO.
 *
 * @param cell        The workcell to edit.
 * @param object_name The rigid object that receives the geometry; must exist and be a `RigidObject`.
 * @param shape       The built shape; null is refused.
 * @param placement   Where it sits in the object's base frame.
 * @return `changed == true` when the geometry was appended, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult addObjectCollision(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                                  const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                  const GeometryPlacement& placement);

/**
 * @brief Appends one visual geometry to a scene rigid object's body.
 *
 * @details
 * - The visual counterpart of `addObjectCollision()`: the same owner rule, appending to `IRigidBody::visuals()`.
 * - It states no material; binding one is `assignVisualMaterial()`'s separate edit.
 *
 * @param cell        The workcell to edit.
 * @param object_name The rigid object that receives the geometry; must exist and be a `RigidObject`.
 * @param shape       The built shape; null is refused.
 * @param placement   Where it sits in the object's base frame.
 * @return `changed == true` when the geometry was appended, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult addObjectVisual(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                               const vn::intrusive_ptr<vn::models::Shape>& shape,
                                               const GeometryPlacement& placement);

/**
 * @brief Removes one collision geometry from a scene rigid object's body.
 *
 * @details
 * - The body is addressed by its index in the object's collision list, the order a surface lists.
 * - The same owner rules as `addObjectCollision()`: a name that is unknown or not a `RigidObject` is refused, as is an
 *   index outside the list; nothing else changes.
 *
 * @param cell            The workcell to edit.
 * @param object_name     The rigid object that loses the geometry; must exist and be a `RigidObject`.
 * @param collision_index The geometry's index in the object's collision list.
 * @return `changed == true` when the geometry was removed, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult removeObjectCollision(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                                     std::size_t collision_index);

/**
 * @brief Removes one visual geometry from a scene rigid object's body.
 *
 * @details
 * - The visual counterpart of `removeObjectCollision()`: the index is the order `RigidObject::visuals()` lists.
 *
 * @param cell         The workcell to edit.
 * @param object_name  The rigid object that loses the geometry; must exist and be a `RigidObject`.
 * @param visual_index The geometry's index in the object's visual list.
 * @return `changed == true` when the geometry was removed, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult removeObjectVisual(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                                  std::size_t visual_index);

/**
 * @brief Replaces one collision geometry of a scene rigid object's body, keeping its index.
 *
 * @details
 * - The scene counterpart of `setLinkCollision()`: the owner is a SCENE OBJECT name that must name a `RigidObject` (a
 *   device is refused, its link bodies belong to its definition, `2.33`), and the body is addressed by its index in
 *   the owner's collision list - the order a surface lists.
 * - A body changes no frame, so this is a content change: the document that owns the workcell commits once (`2.19`).
 * - A replacement that states what the object already holds answers `changed == false`.
 *
 * @param cell            The workcell to edit.
 * @param object_name     The rigid object whose body is edited; must exist and be a `RigidObject`.
 * @param collision_index The geometry's index in the object's collision list.
 * @param shape           The built shape; null is refused.
 * @param placement       The geometry's placement in the object's base frame.
 * @return `changed == true` when the geometry was replaced, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult setObjectCollision(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                                  std::size_t collision_index,
                                                  const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                  const GeometryPlacement& placement);

/**
 * @brief Replaces one visual geometry of a scene rigid object's body, keeping its index and its material.
 *
 * @details
 * - The visual counterpart of `setObjectCollision()`: the same owner rule and the same in-place body rule.
 * - The visual keeps its material binding; assigning an entry is `assignVisualMaterial()`'s edit.
 *
 * @param cell         The workcell to edit.
 * @param object_name  The rigid object whose body is edited; must exist and be a `RigidObject`.
 * @param visual_index The geometry's index in the object's visual list.
 * @param shape        The built shape; null is refused.
 * @param placement    The geometry's placement in the object's base frame.
 * @return `changed == true` when the geometry was replaced, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult setObjectVisual(vn::robotics::workcell::Workcell& cell, const vn::String& object_name,
                                               std::size_t visual_index,
                                               const vn::intrusive_ptr<vn::models::Shape>& shape,
                                               const GeometryPlacement& placement);

/**
 * @brief Writes a joint configuration into a scene state.
 *
 * @details
 * - The size must match the device's degree of freedom; a mismatch is refused with a sentence and changes nothing.
 * - Writing the same values is `changed == false`.
 *
 * @param device The motion device to pose.
 * @param q      The joint values.
 * @param state  The scene state to write.
 * @return Whether the state changed.
 */
ROBOTSTUDIO_KIT_API EditResult applyQ(vn::robotics::workcell::MotionDevice& device, const vn::robotics::kinematics::Q& q,
                                      vn::robotics::kinematics::State& state);

/**
 * @brief Writes the device's home configuration into a scene state.
 *
 * @param device The motion device to pose.
 * @param state  The scene state to write.
 * @return Whether the state changed; a device without a home is refused with a sentence.
 */
ROBOTSTUDIO_KIT_API EditResult applyHome(vn::robotics::workcell::MotionDevice& device, vn::robotics::kinematics::State& state);

/**
 * @brief Stores one device's joint values as the home configuration a scene package writes.
 *
 * @details
 * - HOME IS SCENE CONTENT: a workcell package carries each device's `home` attribute (2.7), so this edit is the content
 *   side of `applyHome()` - the pose a "go home" returns to, stated once in the package rather than held by a surface
 *   (`G1`).
 * - A device with no joint values has nothing to store, and a value set the device already holds is a no-op: a
 *   command that re-applies its own form must not dirty the scene (`G4`).
 *
 * @param device The motion device whose home is written.
 * @param q      The joint values, one per degree of freedom, in `Device::joints()` order.
 * @return `changed == true` when the home was replaced, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API EditResult setHome(vn::robotics::workcell::MotionDevice& device, const vn::robotics::kinematics::Q& q);

} // namespace robotstudio::kit
