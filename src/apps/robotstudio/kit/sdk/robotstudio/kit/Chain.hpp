#pragma once

#include "kit_global.hpp"

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/raw_ptr.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>

/**
 * @brief The kinematic chain as the builder's surfaces show it: one entry per link, parents before children.
 *
 * @details
 * - The chain is the definition's STRUCTURE, which `Device` already carries in pieces: `links()` in chain order,
 *   `baseLink()`, and each joint's `parentLink()` / `childLink()`. What a panel needs on top is the nesting - the
 *   joint that carries one link and the link that joint hangs from - and deriving that in each panel is how the
 *   builder's list and the scene tree grew two nearly identical walks that could drift apart (`G1`, `G5`).
 * - One walk answers it for both: this header is the ONE spelling of "walk a device's chain", so a surface that shows
 *   the chain (the link list, the scene tree) reads the same order, the same carrier and the same parent.
 */
namespace robotstudio::kit
{

/**
 * @brief One link of a device's chain, together with the joint that carries it.
 */
struct ROBOTSTUDIO_KIT_API ChainLink {
    /// Index of the link in `Device::links()`.
    std::uint32_t link_index{ 0 };
    /// Index of the link the carrier joint hangs from; nothing for the base link.
    std::optional<std::uint32_t> parent_index;
    /// The joint that carries this link (the joint whose child link it is); null for the base link.
    vn::raw_ptr<const vn::robotics::workcell::Joint> joint{ nullptr };
};

/**
 * @brief Returns the device's chain, one entry per link, in the order a tree shows it.
 *
 * @details
 * - The order is the one a builder's tree renders: the base link first, then each link's subtree before its next
 *   sibling, and siblings in the order their carrier joints appear in `Device::joints()`. A caller that nests each
 *   entry under its `parent_index` therefore gets the picture the reference builder shows.
 * - Every link reachable from the base link appears once; a link the definitions cannot reach (a malformed graph,
 *   which `Device::init()` refuses anyway) is absent rather than placed at an invented position.
 * - The entries BORROW the device: its joints outlive the answer only as long as the device does, and a definition
 *   edit replaces the whole definition, so a chain is read again after one rather than kept.
 *
 * @param device The device to walk; borrowed.
 * @return The chain; empty when the device has no base link.
 */
ROBOTSTUDIO_KIT_API std::vector<ChainLink> deviceChain(const vn::robotics::workcell::Device& device);

/**
 * @brief Returns the joint that carries one link (the joint whose child link it is).
 *
 * @details
 * - The single-link form of the relation `deviceChain()` walks: a surface that already holds one link asks for its
 *   carrier without building the whole chain.
 * - A link no joint carries is the base link, and answers null - the same "no carrier" the chain states with an empty
 *   `parent_index`.
 *
 * @param device The device that owns the link; borrowed.
 * @param link   The link to ask about; borrowed, and must be one of the device's links.
 * @return The carrier joint, or null for the base link and for a link the device does not own.
 */
ROBOTSTUDIO_KIT_API vn::raw_ptr<const vn::robotics::workcell::Joint>
carrierJoint(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Link& link);

} // namespace robotstudio::kit
