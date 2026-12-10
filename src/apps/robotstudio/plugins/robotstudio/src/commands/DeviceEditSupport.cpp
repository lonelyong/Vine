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
#include "EditSupport.hpp"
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
    SceneRenderView* const view = sceneViewOf(context);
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

void selectLink(vn::appfw::CommandExecutionContext* context, const vn::robotics::workcell::Device& device,
                const vn::String& link_name)
{
    SceneRenderView* const view = sceneViewOf(context);
    if (view == nullptr) {
        return;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    for (std::size_t index = 0; index < links.size(); ++index) {
        if (links[index] != nullptr && links[index]->name() == link_name) {
            view->selectLink(&device, static_cast<std::uint32_t>(index));
            return;
        }
    }
}

void selectDevice(vn::appfw::CommandExecutionContext* context, const vn::robotics::workcell::Device& device)
{
    if (SceneRenderView* const view = sceneViewOf(context); view != nullptr) {
        view->selectObject(&device);
    }
}

} // namespace robotstudio::detail
