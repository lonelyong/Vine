#pragma once

#include "kit_global.hpp"

#include <filesystem>
#include <memory>

#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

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
 * @brief Adds a rigid object whose visual is a mesh file.
 *
 * @details
 * - The mesh is read with `vn::meshio` and merged into one shape; a structure in the source is not kept, because a
 *   rigid object is one body with one placement. A caller that needs a node tree uses the device/scene formats.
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
 * @param cell   The workcell to edit.
 * @param object The object to move; must belong to @p cell.
 * @param parent The new mount frame, or null for the world frame.
 * @return Whether the object was re-parented.
 */
ROBOTSTUDIO_KIT_API EditResult mountObject(vn::robotics::workcell::Workcell& cell, vn::robotics::workcell::SceneObject& object,
                                           vn::raw_ptr<vn::robotics::kinematics::Frame> parent);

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

} // namespace robotstudio::kit
