#include "CollisionSupport.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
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

RoboticsDocument* roboticsDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<RoboticsDocument*>(context->target().document) : nullptr;
}

std::optional<vn::String> collisionOwnerOf(vn::appfw::CommandExecutionContext* context,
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

    const vn::raw_ptr<vn::robotics::workcell::Workcell>           cell = document.workcell();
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

vn::appfw::CommandResult collisionEditResult(robotstudio::kit::EditResult edit)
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
