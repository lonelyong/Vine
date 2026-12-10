#pragma once

#include <vector>

#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

namespace robotstudio
{

/**
 * @brief The scene one robot document shows, in the three facts a view needs to draw it posed.
 *
 * @details
 * - `root` is the frame the object list hangs from: a workcell's world frame for a scene document, a device's base
 *   frame for a device document. A pose is always asked relative to it, so the same walk serves both (`G1`).
 * - `objects` is a borrowed list; the document owns every object (through its workcell or its device), and the view
 *   only reads them. A document re-reads the list after each change rather than keeping one.
 * - `state` is the document's own state, posed on the same root: a state is per-session view data, not part of a
 *   definition, so the document owns it and the view borrows it (`G14`).
 * - All three pointers are valid while the document lives. Nothing here is a snapshot a caller may keep across a
 *   change: a view re-asks `RoboticsDocument::sceneSource()` after every `changed`.
 * - IT IS A VALUE, NOT A DOCUMENT FACT: a panel that lists what a scene offers (a reference frame per object) reads
 *   this header, while only the document family needs `RoboticsDocument.hpp` (`G5`, `G12`).
 */
struct SceneSource {
    /// The frame every object is posed relative to; null for an empty document.
    vn::raw_ptr<const vn::robotics::kinematics::Frame> root;
    /// The objects to draw, borrowed in document order.
    std::vector<vn::raw_ptr<const vn::robotics::workcell::SceneObject>> objects;
    /// The document's one state, always present (only `root` is null for an empty document); borrowed.
    vn::raw_ptr<const vn::robotics::kinematics::State> state;
};

} // namespace robotstudio
