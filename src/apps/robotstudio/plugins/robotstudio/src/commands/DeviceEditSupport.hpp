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
#include "SceneRenderView.hpp"

namespace robotstudio::detail
{

/**
 * @brief The device document a definition edit acts on, or null.
 *
 * @param context The execution context; may be null.
 * @return The document, or null when the target is not a device definition.
 */
DeviceDocument* deviceDocumentOf(vn::appfw::CommandExecutionContext* context);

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
std::uint32_t selectedLinkOf(vn::appfw::CommandExecutionContext* context,
                             const vn::robotics::workcell::Device& device);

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
const vn::robotics::workcell::Joint* carrierJointOf(const vn::robotics::workcell::Device& device,
                                                    std::uint32_t link);

/**
 * @brief The link name an optional `link` argument names, or the selected link's name.
 *
 * @param context  The execution context.
 * @param device   The device being edited.
 * @param argument The optional argument the caller supplied.
 * @return The link name, or nothing when neither the argument nor the selection names a link.
 */
std::optional<vn::String> linkNameOf(vn::appfw::CommandExecutionContext* context,
                                     const vn::robotics::workcell::Device& device,
                                     const std::optional<vn::String>& argument);

/**
 * @brief Selects a link of the definition in the picture, when the dispatch has one.
 *
 * @details
 * - A CREATE STATES WHAT IT MADE: `add_link` grows the chain and the picture shows the new link, which is what makes the
 *   link information panel report it. The name is resolved against the definition the document holds after the install,
 *   so the rule reads the same structure the panels read (`G1`).
 * - A name the definition does not have selects nothing: the edit and the selection are separate facts, and an unknown
 *   name is evidence of a bug in the caller, not a reason to pick a neighbour.
 *
 * @param context   The execution context; may be null.
 * @param device    The device the definition was installed into.
 * @param link_name The name of the link to select.
 */
void selectLink(vn::appfw::CommandExecutionContext* context, const vn::robotics::workcell::Device& device,
                const vn::String& link_name);

/**
 * @brief Selects the device itself in the picture, dropping any link selection.
 *
 * @details
 * - WHAT A REMOVAL LEAVES: the link that was selected no longer exists, and the device is what a builder names when no
 *   link is picked (`builderLink()` answers the base link), so a removed link leaves its device selected rather than a
 *   neighbour (`2.17`).
 *
 * @param context The execution context; may be null.
 * @param device  The device definition to select.
 */
void selectDevice(vn::appfw::CommandExecutionContext* context, const vn::robotics::workcell::Device& device);

} // namespace robotstudio::detail
