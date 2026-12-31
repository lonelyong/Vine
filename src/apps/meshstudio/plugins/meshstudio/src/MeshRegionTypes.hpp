#pragma once

#include <cstdint>

#include <vine/math/Rect2.hpp>

#include "MeshSelection.hpp"

namespace meshstudio
{

/**
 * @brief Geometric matching rule for a box-selection region.
 *
 * @details
 * - The rule is product geometry policy, independent of the selection mode: `Crossing` matches an element that
 *   touches or crosses the rectangle, while `Enclosed` requires it to lie wholly inside the rectangle.
 */
enum class MeshRegionRule : std::uint8_t
{
    Crossing, ///< An element touching or crossing the rectangle matches.
    Enclosed, ///< Only an element wholly inside the rectangle matches.
};

/**
 * @brief One normalized box-selection request: rectangle, rule and target selection domain.
 *
 * @details
 * - `rect` is normalized (min <= max) and expressed in the events' pixel coordinates; the tool builder owns that
 *   normalization once, and the picker/resolver never convert units.
 * - `domain` is the target domain captured when the gesture starts; modifiers choose only the `SelectionMode`, never
 *   the domain.
 */
struct MeshRegionRequest {
    vn::math::Rect2d rect{};                           ///< Normalized rectangle in event pixel coordinates.
    MeshRegionRule   rule{ MeshRegionRule::Crossing }; ///< Geometric matching rule.
    SelectionDomain  domain{ SelectionDomain::Node };  ///< Selection domain the result addresses.
};

/**
 * @brief One gesture preview value: what the overlay draws and what release commits.
 *
 * @details
 * - The tool's one pure predicate produces this value from press, current pointer and modifiers; the same value
 *   feeds the HUD overlay and the committed region request, so preview and result cannot disagree.
 */
struct MeshBoxPreview {
    vn::math::Rect2d rect{};                           ///< Normalized rectangle in logical event pixels.
    MeshRegionRule   rule{ MeshRegionRule::Crossing }; ///< Enclosed for a rightward drag, Crossing otherwise.
    SelectionMode    mode{ SelectionMode::Replace };   ///< Selection mode derived from the live modifiers.

    friend bool operator==(const MeshBoxPreview&, const MeshBoxPreview&) = default;
};

} // namespace meshstudio
