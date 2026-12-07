#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>

#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceDocument.hpp"
#include "RobotRenderView.hpp"

namespace robotstudio::detail
{

/**
 * @brief The device document a definition edit acts on, or null.
 *
 * @param context The execution context; may be null.
 * @return The document, or null when the target is not a device definition.
 */
inline DeviceDocument* deviceDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<DeviceDocument*>(context->target().document) : nullptr;
}

/**
 * @brief The definition index of the link the picture selected, or `kNoLink`.
 *
 * @details
 * - This is the ONE "which link does an argument leave out" rule the link commands share: an explicit argument
 *   wins, and otherwise the picture's selected link is the answer (`G1`). The selection is validated against the
 *   definition, so a stale index names nothing instead of the wrong link.
 *
 * @param context The execution context; may be null.
 * @param device  The device being edited.
 * @return The index into `Device::links()`, or `kNoLink`.
 */
inline std::uint32_t selectedLinkOf(vn::appfw::CommandExecutionContext* context,
                                    const vn::robotics::workcell::Device& device)
{
    auto* view = context != nullptr ? dynamic_cast<RobotRenderView*>(context->target().view) : nullptr;
    if (view == nullptr || view->selectedObject() != &device) {
        return kNoLink;
    }
    const std::uint32_t link = view->selectedLink();
    return link < device.links().size() ? link : kNoLink;
}

/**
 * @brief The joint that carries one link, named by its index.
 *
 * @details
 * - The kit answers which joint carries a link (`kit::carrierJoint`), and this is only the index-shaped form of that
 *   one rule, for a caller that holds `Device::links()` positions rather than a link (batch 13).
 *
 * @param device The device that owns the links.
 * @param link   The link index into `Device::links()`.
 * @return The carrying joint, or null for the base link or a bad index.
 */
inline const vn::robotics::workcell::Joint* carrierJointOf(const vn::robotics::workcell::Device& device,
                                                           std::uint32_t link)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (link >= links.size() || links[link] == nullptr) {
        return nullptr;
    }
    return robotstudio::kit::carrierJoint(device, *links[link]);
}

/**
 * @brief Applies one kit definition edit to its document, one content change at most.
 *
 * @details
 * - A refusal answers `Failed` with the kit's sentence; an unchanged edit answers `Success` and installs nothing,
 *   because installing would replace every frame and dirty the document for nothing (`G3`, `G10`).
 * - This is the one place a command maps `DefinitionEdit` to a `CommandResult`, so the three link commands cannot
 *   answer the same kit result differently (`G6`).
 *
 * @param document The document receiving the definition.
 * @param edit     The kit's answer; consumed.
 * @return The command result.
 */
inline vn::appfw::CommandResult installEdit(DeviceDocument& document, robotstudio::kit::DefinitionEdit edit)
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

/**
 * @brief The link name an optional `link` argument names, or the selected link's name.
 *
 * @param context  The execution context.
 * @param device   The device being edited.
 * @param argument The optional argument the caller supplied.
 * @return The link name, or nothing when neither the argument nor the selection names a link.
 */
inline std::optional<vn::String> linkNameOf(vn::appfw::CommandExecutionContext* context,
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
