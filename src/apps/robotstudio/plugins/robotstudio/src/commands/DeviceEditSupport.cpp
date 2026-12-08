#include "DeviceEditSupport.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>

#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceDocument.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio::detail
{

DeviceDocument* deviceDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<DeviceDocument*>(context->target().document) : nullptr;
}

std::uint32_t selectedLinkOf(vn::appfw::CommandExecutionContext* context,
                             const vn::robotics::workcell::Device& device)
{
    auto* view = context != nullptr ? dynamic_cast<SceneRenderView*>(context->target().view) : nullptr;
    if (view == nullptr || view->selectedObject() != &device) {
        return kNoLink;
    }
    const std::uint32_t link = view->selectedLink();
    return link < device.links().size() ? link : kNoLink;
}

const vn::robotics::workcell::Joint* carrierJointOf(const vn::robotics::workcell::Device& device, std::uint32_t link)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (link >= links.size() || links[link] == nullptr) {
        return nullptr;
    }
    return robotstudio::kit::carrierJoint(device, *links[link]);
}

vn::appfw::CommandResult installEdit(DeviceDocument& document, robotstudio::kit::DefinitionEdit edit)
{
    if (edit.definition == nullptr) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(edit.reason));
    }
    if (!edit.changed) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
    const robotstudio::kit::EditResult installed = document.installDefinition(std::move(edit.definition));
    if (!installed.ok) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, installed.reason);
    }
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

std::optional<vn::String> linkNameOf(vn::appfw::CommandExecutionContext* context,
                                     const vn::robotics::workcell::Device& device,
                                     const std::optional<vn::String>& argument)
{
    if (argument.has_value() && !argument->empty()) {
        return *argument;
    }
    const std::uint32_t index = selectedLinkOf(context, device);
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (index >= links.size() || links[index] == nullptr) {
        return std::nullopt;
    }
    return links[index]->name();
}

} // namespace robotstudio::detail
