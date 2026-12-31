#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>

#include <vine/graphics/Picker.hpp>
#include <vine/models/Model.hpp>

#include <meshstudio/kit/Operations.hpp>

#include "MeshRegionTypes.hpp"
#include "MeshScene.hpp"
#include "MeshSelectionPopulation.hpp"
#include "MeshVisibility.hpp"

namespace meshstudio
{

namespace regionselection
{

/**
 * @brief Resolves one geometry hit to its visible, triangle-bearing placement when the MeshStudio placement contract
 *        holds.
 *
 * @details
 * - This is the shared gate of both typed resolvers: a hit geometry must be a placement of @p scene, effectively
 *   visible under @p visibility, draw triangles, and expose the single instance-free triangle primitive the
 *   MeshStudio triangle address assumes.
 *
 * @param scene      Built scene tables; borrowed.
 * @param visibility Model visibility state; borrowed.
 * @param result     Geometry hit to resolve.
 * @return The matching placement, or null when the hit is not part of the box-selectable population.
 */
inline const MeshPlacement* placementForHit(const MeshScene& scene, const MeshVisibility& visibility,
                                            const vn::graphics::RegionGeometryResult& result) noexcept;

/**
 * @brief Returns whether a placement has the single plain triangle primitive MeshStudio's triangle address assumes.
 *
 * @param placement Placement to inspect.
 * @return true when the leaf has one triangle primitive without an instance stream.
 */
inline bool placementMappingValid(const MeshPlacement& placement) noexcept
{
    if (placement.geometry == nullptr || placement.geometry->primitiveCount() != 1u) {
        return false;
    }
    const vn::rptr<const vn::graphics::Primitive> primitive = placement.geometry->primitive(0u);
    return primitive != nullptr && vn::graphics::isTriangleTopology(primitive->topology) && !primitive->hasInstances();
}

inline const MeshPlacement* placementForHit(const MeshScene& scene, const MeshVisibility& visibility,
                                            const vn::graphics::RegionGeometryResult& result) noexcept
{
    if (result.geometry == nullptr) {
        return nullptr;
    }
    const MeshPlacement* const placement = scene.placementOf(result.geometry.get());
    if (placement == nullptr || !scene.isPlacementVisible(*placement, visibility) ||
        !scene.placementHasTriangles(*placement) || !placementMappingValid(*placement)) {
        return nullptr;
    }
    return placement;
}

/**
 * @brief Maps region geometry hits to sorted unique visible triangle addresses.
 *
 * @details
 * - Each hit geometry must belong to a visible triangle-bearing placement of @p scene, satisfy the one-triangle
 *   placement contract, and name a valid triangle ordinal of its model entry. @p rule decides whether only contained
 *   hits count; shared entries collapse to one `(entry, triangle)` address.
 *
 * @param model        Model the scene was built from; borrowed and not mutated.
 * @param scene        Built scene tables; borrowed and not mutated.
 * @param visibility   View visibility state; borrowed and not mutated.
 * @param geometry_hits Query hits from `Picker::pickRegion()`.
 * @param rule         Geometric matching rule.
 * @return Sorted unique triangle addresses, empty when nothing matches.
 */
inline std::vector<kit::TriangleRef> regionTriangleCandidates(
  const vn::models::Model& model, const MeshScene& scene, const MeshVisibility& visibility,
  std::span<const vn::graphics::RegionGeometryResult> geometry_hits, const MeshRegionRule rule)
{
    std::vector<kit::TriangleRef> candidates;
    for (const vn::graphics::RegionGeometryResult& geometry_result : geometry_hits) {
        const MeshPlacement* const placement = placementForHit(scene, visibility, geometry_result);
        if (placement == nullptr) {
            continue;
        }
        if (placement->entry >= model.meshes().size() || model.meshes()[placement->entry].mesh == nullptr) {
            continue;
        }
        const std::size_t triangle_count = model.meshes()[placement->entry].mesh->triangleCount();
        for (const vn::graphics::RegionTriangleResult& triangle : geometry_result.triangles) {
            if (triangle.primitiveIndex != 0u ||
                triangle.instanceIndex != std::numeric_limits<std::uint32_t>::max() ||
                triangle.triangleIndex >= triangle_count ||
                triangle.triangleIndex > std::numeric_limits<std::uint32_t>::max()) {
                continue;
            }
            if (rule == MeshRegionRule::Enclosed && !triangle.contained) {
                continue;
            }
            candidates.push_back(kit::TriangleRef{ placement->entry, static_cast<std::uint32_t>(triangle.triangleIndex) });
        }
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    return candidates;
}

/**
 * @brief Maps region geometry hits to sorted unique visible model-node indices.
 *
 * @details
 * - The node membership is aggregated over the visible triangle-bearing placements that belong to each node:
 *   `Crossing` matches a node when any placement has an intersecting triangle; `Enclosed` matches only when every
 *   such placement has `fullyContained == true`.
 * - Nodes with no visible triangle-bearing placement are excluded; face-less and line-only placements do not block a
 *   node's enclosed membership because they are outside the population.
 *
 * @param model        Model the scene was built from; borrowed and not mutated.
 * @param scene        Built scene tables; borrowed and not mutated.
 * @param visibility   View visibility state; borrowed and not mutated.
 * @param geometry_hits Query hits from `Picker::pickRegion()`.
 * @param rule         Geometric matching rule.
 * @return Sorted unique model-node indices, empty when nothing matches.
 */
inline std::vector<std::uint32_t> regionNodeCandidates(
  const vn::models::Model& model, const MeshScene& scene, const MeshVisibility& visibility,
  std::span<const vn::graphics::RegionGeometryResult> geometry_hits, const MeshRegionRule rule)
{
    struct GeometryHitState {
        bool hit{ false };
        bool fully_contained{ true };
    };

    std::unordered_map<const vn::graphics::Geometry*, GeometryHitState> hit_states;
    for (const vn::graphics::RegionGeometryResult& geometry_result : geometry_hits) {
        if (placementForHit(scene, visibility, geometry_result) == nullptr) {
            continue;
        }
        GeometryHitState& state = hit_states[geometry_result.geometry.get()];
        const bool        intersects =
          !geometry_result.triangles.empty() || geometry_result.fullyContained;
        state.hit             = state.hit || intersects;
        state.fully_contained = state.fully_contained && geometry_result.fullyContained && intersects;
    }

    struct NodeHitState {
        bool any_hit{ false };
        bool all_contained{ true };
    };

    std::unordered_map<std::uint32_t, NodeHitState> node_states;
    for (const MeshPlacement* const placement : selectionpopulation::boxSelectablePlacements(scene, visibility)) {
        if (placement->node >= model.nodes().size()) {
            continue;
        }
        const auto found         = hit_states.find(placement->geometry.get());
        const bool placement_hit =
          found != hit_states.end() &&
          (rule == MeshRegionRule::Crossing ? found->second.hit : found->second.fully_contained);
        NodeHitState& state = node_states[placement->node];
        state.any_hit       = state.any_hit || placement_hit;
        state.all_contained = state.all_contained && placement_hit;
    }

    std::vector<std::uint32_t> candidates;
    candidates.reserve(node_states.size());
    for (const auto& [node, state] : node_states) {
        if (rule == MeshRegionRule::Crossing ? state.any_hit : state.all_contained) {
            candidates.push_back(node);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    return candidates;
}

} // namespace regionselection

} // namespace meshstudio
