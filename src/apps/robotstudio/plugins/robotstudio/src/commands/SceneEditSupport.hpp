#pragma once

#include <optional>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

#include <robotstudio/kit/SceneEdit.hpp>

#include "SceneRenderView.hpp"
#include "WorkcellDocument.hpp"

namespace robotstudio::detail
{

/**
 * @brief The scene document a scene edit acts on, or null.
 *
 * @param context The execution context; may be null.
 * @return The document, or null when the target is not a workcell's document.
 */
inline WorkcellDocument* sceneDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<WorkcellDocument*>(context->target().document) : nullptr;
}

/**
 * @brief The scene object a command's optional `object` argument names, or the picture's selection.
 *
 * @details
 * - An explicit name wins; otherwise the view's selected object is the answer, and it must be an object of THIS
 *   workcell - a selection left over from another document names nothing (`G1`). The one rule is shared so the four
 *   scene commands cannot disagree about what "the selected object" means.
 *
 * @param context  The execution context; may be null.
 * @param cell     The workcell being edited.
 * @param argument The optional `object` argument the caller supplied.
 * @return The object, or null when neither the argument nor the selection names one of `cell`.
 */
inline vn::raw_ptr<vn::robotics::workcell::SceneObject> sceneObjectOf(vn::appfw::CommandExecutionContext* context,
                                                                     const vn::robotics::workcell::Workcell& cell,
                                                                     const std::optional<vn::String>& argument)
{
    if (argument.has_value() && !argument->empty()) {
        return cell.findObject(*argument);
    }

    auto* view = context != nullptr ? dynamic_cast<SceneRenderView*>(context->target().view) : nullptr;
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> selected =
      view != nullptr ? view->selectedObject() : nullptr;
    if (selected == nullptr) {
        return nullptr;
    }
    for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : cell.objects()) {
        if (object == selected) {
            return object;
        }
    }
    return nullptr;
}

/**
 * @brief A resolved mount frame: the frame, or the reason its name did not resolve.
 */
struct ParentFrame {
    /// The mount frame; null means the workcell's world frame.
    vn::raw_ptr<vn::robotics::kinematics::Frame> frame;
    /// Why the name could not be resolved; empty on success.
    vn::String reason;
};

/**
 * @brief Resolves a command's optional `parent` argument to a frame of the workcell.
 *
 * @details
 * - Empty names the world frame, which the kit reads from a null frame; the parent is a NAME because it travels as a
 *   command argument, and a name is what a form and a script can both state.
 *
 * @param cell     The workcell being edited.
 * @param argument The optional `parent` argument the caller supplied.
 * @return The frame, or the reason the named object is not there.
 */
inline ParentFrame parentFrameOf(const vn::robotics::workcell::Workcell& cell, const std::optional<vn::String>& argument)
{
    if (!argument.has_value() || argument->empty()) {
        return { nullptr, {} };
    }
    auto* object = cell.findObject(*argument);
    if (object == nullptr) {
        return { nullptr, vn::appfw::translate(u8"robotstudio", u8"No scene object is named ") + *argument };
    }
    return { object->baseFrame(), {} };
}

/**
 * @brief Maps one kit scene edit to a command result.
 *
 * @details
 * - A refusal answers `Failed` with the kit's sentence; a no-op answers `Success` and, when the kit explained it, keeps
 *   that sentence as the result message so a caller learns why nothing changed. This is the one mapping the scene
 *   commands share, so they cannot answer the same kit result differently (`G6`).
 *
 * @param edit The kit's answer; consumed.
 * @return The command result.
 */
inline vn::appfw::CommandResult sceneEditResult(robotstudio::kit::EditResult edit)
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
