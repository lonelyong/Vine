#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "RoboticsDocument.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio::detail
{

/**
 * @brief The robot document family a collision edit acts on, or null.
 *
 * @details
 * - THE COLLISION COMMANDS ASK THE FAMILY, NOT THE TYPE: `add_collision` / `remove_collision` declare both document
 *   types and call `RoboticsDocument::addCollision()` / `removeCollision()`, so each document answers what a body means
 *   for its own content (`2.33`, `2.27`, `C27`).
 *
 * @param context The execution context; may be null.
 * @return The document, or null when the target is not a robot document.
 */
RoboticsDocument* roboticsDocumentOf(vn::appfw::CommandExecutionContext* context);

/**
 * @brief The rigid body's owner a collision command addresses, in the current document's vocabulary.
 *
 * @details
 * - AN EXPLICIT NAME WINS; otherwise the picture's selection decides, because that is the owner the user is looking at.
 *   The fallback is asked of the DOCUMENT FAMILY, never of a concrete type: a device answers its selected link, else
 *   its base link (a definition always has one to grow); a scene answers the selected object only when it is a
 *   `RigidObject` of that workcell - there is no "default object" (`G1`, `G4`).
 * - A selection left over from another document names nothing, so a stale pick can never edit the wrong body.
 *
 * @param context  The execution context; may be null.
 * @param document The robot document being edited.
 * @param argument The optional `owner` argument the caller supplied.
 * @return The owner's name, or nothing when neither the argument nor the selection names a rigid body.
 */
std::optional<vn::String> collisionOwnerOf(vn::appfw::CommandExecutionContext* context,
                                           const RoboticsDocument& document,
                                           const std::optional<vn::String>& argument);

/**
 * @brief Maps one document edit's answer to a command result.
 *
 * @details
 * - A refusal answers `Failed` with the sentence; a no-op answers `Success` and keeps the sentence when the document
 *   explained why nothing changed. One mapping, so the two collision commands cannot answer the same result
 *   differently (`G6`).
 *
 * @param edit The document's answer; consumed.
 * @return The command result.
 */
vn::appfw::CommandResult collisionEditResult(robotstudio::kit::EditResult edit);

} // namespace robotstudio::detail
