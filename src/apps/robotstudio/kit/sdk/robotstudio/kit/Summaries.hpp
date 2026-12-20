#pragma once

#include "kit_global.hpp"

#include <cstddef>

#include <vine/String.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

/**
 * @brief Read-only facts the product's panels display.
 *
 * @details
 * - The numbers are counted from the robotics objects, not remembered by a panel: a device summary walks its links,
 *   a scene summary walks its object list, so a panel that refreshes sees the truth after any edit.
 * - These are display facts, not a model: a caller that needs to act on an object asks the object.
 */
namespace robotstudio::kit
{

/**
 * @brief What a properties panel shows for one device.
 */
struct ROBOTSTUDIO_KIT_API DeviceSummary {
    /// The object name.
    vn::String name;
    /// The device kind (robot, external axis, positioner, scanner, tool, other).
    vn::robotics::workcell::DeviceKind kind{ vn::robotics::workcell::DeviceKind::Other };
    /// Links in the kinematic chain.
    std::size_t link_count{ 0 };
    /// Joints in the kinematic chain (the base frame excluded).
    std::size_t joint_count{ 0 };
    /// Degrees of freedom the kinematics reports (0 for a fixed device).
    std::size_t dof{ 0 };
    /// Visual shapes across all links.
    std::size_t visual_count{ 0 };
    /// Collision shapes across all links.
    std::size_t collision_count{ 0 };
};

/**
 * @brief What a properties panel shows for one workcell.
 */
struct ROBOTSTUDIO_KIT_API SceneSummary {
    /// Scene objects (devices, rigid objects and coordinates).
    std::size_t object_count{ 0 };
    /// Objects whose kind is `Device`.
    std::size_t device_count{ 0 };
    /// Objects whose kind is `RigidObject`.
    std::size_t rigid_count{ 0 };
    /// Objects whose kind is `Coordinate`: a reference frame with no body.
    std::size_t coordinate_count{ 0 };
    /// Every frame in the workcell, the world frame included.
    std::size_t frame_count{ 0 };
};

/**
 * @brief Summarises one device.
 *
 * @param device The device to read; borrowed.
 * @return The facts a properties panel shows.
 */
ROBOTSTUDIO_KIT_API DeviceSummary deviceSummary(const vn::robotics::workcell::Device& device);

/**
 * @brief Summarises one workcell.
 *
 * @param cell The workcell to read; borrowed.
 * @return The facts a properties panel shows.
 */
ROBOTSTUDIO_KIT_API SceneSummary sceneSummary(const vn::robotics::workcell::Workcell& cell);

} // namespace robotstudio::kit
