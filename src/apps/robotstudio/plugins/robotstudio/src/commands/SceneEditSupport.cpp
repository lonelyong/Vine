#include "SceneEditSupport.hpp"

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

WorkcellDocument* sceneDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<WorkcellDocument*>(context->target().document) : nullptr;
}

vn::raw_ptr<vn::robotics::workcell::SceneObject> sceneObjectOf(vn::appfw::CommandExecutionContext* context,
                                                              const vn::robotics::workcell::Workcell& cell,
                                                              const std::optional<vn::String>& argument)
{
    if (argument.has_value() && !argument->empty()) {
        return cell.findObject(*argument);
    }

    auto*                                                        view = context != nullptr
                                                                         ? dynamic_cast<SceneRenderView*>(context->target().view)
                                                                         : nullptr;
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

ParentFrame parentFrameOf(const vn::robotics::workcell::Workcell& cell, const std::optional<vn::String>& argument)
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

vn::appfw::CommandResult sceneEditResult(robotstudio::kit::EditResult edit)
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
