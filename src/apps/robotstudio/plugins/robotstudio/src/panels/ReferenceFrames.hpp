#pragma once

#include <vector>

#include <QString>

#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

#include "RoboticsDocument.hpp"

namespace robotstudio
{

/**
 * @brief One frame a pose can be stated in: the frame and the name a picker shows.
 *
 * @details
 * - A PICKER NEEDS BOTH FACTS: the frame is what a write states, and the label is what the user reads; keeping them in
 *   one value is what lets the combo and the frame list be filled and searched by the same walk (`G4`).
 * - `frame` is BORROWED from the scene the list was built from: the workcell owns every frame, and the list is valid
 *   while that workcell lives - a rebuild drops it, exactly like the selection it is built beside (`C15`).
 */
struct ReferenceFrame {
    /// The frame the numbers are read in and written against; borrowed.
    vn::raw_ptr<const vn::robotics::kinematics::Frame> frame;
    /// The name a picker shows: the product's word for the world, else the owning object's name.
    QString label;
};

/**
 * @brief The frames a scene offers as a pose reference: the world frame, then every object's base frame.
 *
 * @details
 * - ONE LIST, TWO PICKERS: the teaching panel's end-effector rows and the object pose panel both ask the same scene for
 *   "what may a pose be stated against", so this is the one walk that answers it (`G1`). The world is first because a
 *   scene's root pose is the frame a user starts from, and each object contributes its base frame - the frame that
 *   states where the object is.
 * - The names come from the objects, not from the frames: an object's name is unique in a workcell, while several
 *   devices can carry a frame of the same name.
 *
 * @param source The scene to read; an empty scene offers the world frame and nothing else.
 * @return The frames, in document order, with the world frame first when the scene has a root.
 */
std::vector<ReferenceFrame> referenceFrames(const SceneSource& source);

} // namespace robotstudio
