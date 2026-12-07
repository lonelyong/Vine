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
inline RoboticsDocument* roboticsDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<RoboticsDocument*>(context->target().document) : nullptr;
}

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
inline std::optional<vn::String> collisionOwnerOf(vn::appfw::CommandExecutionContext* context,
                                                  const RoboticsDocument& document,
                                                  const std::optional<vn::String>& argument)
{
    if (argument.has_value() && !argument->empty()) {
        return *argument;
    }

    auto* view = context != nullptr ? dynamic_cast<SceneRenderView*>(context->target().view) : nullptr;
    if (view == nullptr) {
        return std::nullopt;
    }

    if (const vn::raw_ptr<const vn::robotics::workcell::Device> device = document.definitionDevice();
        device != nullptr) {
        const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
        if (links.empty()) {
            return std::nullopt;
        }
        if (view->selectedObject() == device && view->selectedLink() < links.size() &&
            links[view->selectedLink()] != nullptr) {
            return links[view->selectedLink()]->name();
        }
        return device->baseLink() != nullptr ? std::optional<vn::String>(device->baseLink()->name()) : std::nullopt;
    }

    const vn::raw_ptr<vn::robotics::workcell::Workcell> cell = document.workcell();
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> selected =
      cell != nullptr ? view->selectedObject() : nullptr;
    if (selected == nullptr) {
        return std::nullopt;
    }
    // ANY selected object of this workcell is the owner; whether it can carry a body is the EDIT's answer, with the
    // sentence that says what a device's bodies are instead of a silent "nothing selected" (`G4`).
    for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : cell->objects()) {
        if (object == selected) {
            return object->name();
        }
    }
    return std::nullopt;
}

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
inline vn::appfw::CommandResult collisionEditResult(robotstudio::kit::EditResult edit)
{
    if (!edit.ok) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(edit.reason));
    }
    if (!edit.changed && !edit.reason.empty()) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, std::move(edit.reason));
    }
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio::detail
