#pragma once

#include "kit_global.hpp"

#include <memory>
#include <span>

#include <vine/String.hpp>
#include <vine/robotics/workcell/Device.hpp>

namespace robotstudio::kit
{

/// The base link a new definition starts with: a device definition has exactly one link that carries no joint.
inline constexpr char8_t kBaseLinkName[] = u8"base";

/**
 * @brief One device kind this product can build, and the one factory that builds it.
 *
 * @details
 * - THE ROW IS THE KIND'S WHOLE DEFINITION: `id` is what a creation choice and a script spell, `kind` is the value
 *   the produced definition stores (and `DeviceIO` round-trips), and `create` is how a new one comes into being.
 *   A New entry, a command's choice list and the document factory read this row instead of keeping a second table,
 *   so a new kind is one row and nothing else (`G1`, `G9`).
 * - DEVICE KINDS ARE A CLOSED SET: a kind the product cannot build (a scanner until its own builder lands, a tool,
 *   `Other`) is absent rather than refused later, because a choice that cannot be built must never be offered
 *   (`G4`).
 * - The kind is DATA a definition carries, not a behaviour: the builder is one generic surface for every kind, so
 *   the row exists to name the kind and to create one, not to choose a different editor.
 */
struct ROBOTSTUDIO_KIT_API DeviceKindInfo {
    /// Stable id a creation choice and a script spell (lower case, `_` separated).
    vn::String id;
    /// The kind the produced definition stores; `Device::deviceKind()` and the IO round-trip it.
    vn::robotics::workcell::DeviceKind kind;
    /// Builds a new definition of this kind: one base link named `kBaseLinkName`, no joints. Never null.
    std::unique_ptr<vn::robotics::workcell::Device> (*create)(const vn::String& name);
};

/**
 * @brief Lists the device kinds this product can build, in the order a New surface offers them.
 *
 * @return The closed set; an empty span would mean the product builds no device at all.
 */
ROBOTSTUDIO_KIT_API std::span<const DeviceKindInfo> deviceKinds();

/**
 * @brief Finds one buildable kind by its id.
 *
 * @details
 * - The comparison is exact, because the caller normalizes first: a command's `Choice` parameter answers the
 *   canonical spelling of its choices, so the id that reaches a factory is the one this table states.
 *
 * @param id The id a caller spells (see `DeviceKindInfo::id`).
 * @return The row, or null when the product builds no such kind.
 */
ROBOTSTUDIO_KIT_API const DeviceKindInfo* findDeviceKind(const vn::String& id);

} // namespace robotstudio::kit
