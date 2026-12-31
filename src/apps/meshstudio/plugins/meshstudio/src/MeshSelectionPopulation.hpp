#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include <meshstudio/kit/Operations.hpp>
#include <vine/models/Model.hpp>

#include "MeshScene.hpp"
#include "MeshSelection.hpp"
#include "MeshVisibility.hpp"

namespace meshstudio
{

/**
 * @brief The effectively visible elements the selection commands act on, and the selection pruning that hiding causes.
 *
 * @details
 * - One owner for "which elements can selection see": a node is visible when no ancestor is hidden and the scene
 *   table drew it; an entry is visible when at least one visible node references it and the entry carries faces; its
 *   triangles are the visible triangles. Selection commands, availability and hiding all ask this module instead of
 *   each walking the model with slightly different rules.
 * - It reads the model, built scene table and visibility state and mutates only the caller's `MeshSelection` through
 *   `SelectionMode::Remove` when pruning, so the active domain stays unchanged. It knows no camera, render control or
 *   Qt type and mutates no document or scene node.
 */
namespace selectionpopulation
{

/**
 * @brief Returns the visible model-node indices present in @p scene.
 *
 * @param model      Model the visibility walk reads; borrowed.
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return Visible node indices in ascending order, unique.
 */
inline std::vector<std::uint32_t> visibleNodePopulation(const vn::models::Model& model, const MeshScene& scene,
                                                        const MeshVisibility& visibility)
{
    std::vector<std::uint32_t> nodes = visibility.visibleNodes(model);
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                               [&scene](const std::uint32_t index) { return !scene.hasNode(index); }),
                nodes.end());
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    return nodes;
}

/**
 * @brief Returns the mesh entries with faces that a visible scene node draws.
 *
 * @details
 * - An entry referenced by several visible nodes is listed once. An entry with no faces is omitted because its
 *   triangle population is empty and selecting it would add nothing; hiding prunes triangles through the same rule.
 *
 * @param model      Model whose node meshes are walked; borrowed.
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return Entry indices in ascending order, unique.
 */
inline std::vector<std::uint32_t> visibleEntryPopulation(const vn::models::Model& model, const MeshScene& scene,
                                                         const MeshVisibility& visibility)
{
    std::vector<bool>          seen(model.meshes().size(), false);
    std::vector<std::uint32_t> entries;
    for (const std::uint32_t node_index : visibility.visibleNodes(model)) {
        if (node_index >= model.nodes().size() || !scene.hasNode(node_index)) {
            continue;
        }
        for (const std::uint32_t entry_index : model.nodes()[node_index].meshes) {
            if (entry_index >= model.meshes().size() || seen[entry_index]) {
                continue;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr || entry.mesh->triangleCount() == 0u) {
                continue;
            }
            seen[entry_index] = true;
            entries.push_back(entry_index);
        }
    }
    std::sort(entries.begin(), entries.end());
    return entries;
}

/**
 * @brief Returns every triangle of the entries a visible scene node draws.
 *
 * @param model      Model whose entries are walked; borrowed.
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return Addresses in ascending `(entry, triangle)` order.
 */
inline std::vector<kit::TriangleRef> visibleTrianglePopulation(const vn::models::Model& model, const MeshScene& scene,
                                                               const MeshVisibility& visibility)
{
    std::vector<kit::TriangleRef> triangles;
    for (const std::uint32_t entry_index : visibleEntryPopulation(model, scene, visibility)) {
        const auto triangle_count = static_cast<std::uint32_t>(model.meshes()[entry_index].mesh->triangleCount());
        for (std::uint32_t triangle = 0u; triangle < triangle_count; ++triangle) {
            triangles.push_back(kit::TriangleRef{ entry_index, triangle });
        }
    }
    return triangles;
}

/**
 * @brief Tests whether the active domain has a visible element without building the triangle list.
 *
 * @param selection  Current selection whose active domain selects the population kind; borrowed.
 * @param model      Model the visibility walk reads; borrowed.
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return true when the active domain has at least one visible node or visible entry.
 */
inline bool hasVisiblePopulation(const MeshSelection& selection, const vn::models::Model& model, const MeshScene& scene,
                                 const MeshVisibility& visibility)
{
    if (selection.activeDomain() == SelectionDomain::Node) {
        for (const std::uint32_t node_index : visibility.visibleNodes(model)) {
            if (scene.hasNode(node_index)) {
                return true;
            }
        }
        return false;
    }
    return !visibleEntryPopulation(model, scene, visibility).empty();
}

/**
 * @brief Tests whether one placement belongs to the visible, addressable triangle-bearing box-selection population.
 *
 * @details
 * - This is the one definition of the box-selectable placement population: effective visibility (including a
 *   folded opacity of zero), at least one drawn triangle, and the single instance-free triangle-list primitive that
 *   lets a hit's triangle ordinal be read as the model mesh's ordinal. Availability and both typed resolvers ask this
 *   predicate, so a malformed placement cannot enable the action and then resolve to nothing.
 *
 * @param scene      Built scene tables; borrowed.
 * @param placement  Placement to test; borrowed from @p scene.
 * @param visibility Hidden-node state; borrowed.
 * @return true when the placement is effectively visible, draws a triangle, and holds the address contract.
 */
inline bool placementIsBoxSelectable(const MeshScene& scene, const MeshPlacement& placement,
                                     const MeshVisibility& visibility) noexcept
{
    return scene.isPlacementVisible(placement, visibility) && scene.placementHasTriangles(placement) &&
           scene.placementMappingValid(placement);
}

/**
 * @brief Returns the visible triangle-bearing placements box selection and its availability act on.
 *
 * @details
 * - The population is per placement: a shared model node has one placement per parent path, a hidden parent removes
 *   only the placements under that path, and a placement with no triangle primitive, zero folded opacity or a broken
 *   single-triangle-list address contract is outside the population.
 * - Order is the built placement table's deterministic order; callers that address set members sort their result.
 *
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return Pointers to the box-selectable placements, borrowed from @p scene.
 */
inline std::vector<const MeshPlacement*> boxSelectablePlacements(const MeshScene& scene, const MeshVisibility& visibility)
{
    std::vector<const MeshPlacement*> placements;
    const std::span<const MeshPlacement> all = scene.placements();
    placements.reserve(all.size());
    for (const MeshPlacement& placement : all) {
        if (placementIsBoxSelectable(scene, placement, visibility)) {
            placements.push_back(&placement);
        }
    }
    return placements;
}

/**
 * @brief Tests whether any visible triangle-bearing placement exists without building the pointer list.
 *
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return true when box selection has a placement it can address.
 */
inline bool hasBoxSelectablePlacement(const MeshScene& scene, const MeshVisibility& visibility)
{
    for (const MeshPlacement& placement : scene.placements()) {
        if (placementIsBoxSelectable(scene, placement, visibility)) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Removes selected nodes and triangles that visibility and the scene no longer show.
 *
 * @details
 * - Selected nodes outside the visible scene node population and selected triangles whose entry no visible node draws
 *   are removed with `SelectionMode::Remove`, so the active domain is kept. The caller applies and announces the
 *   returned change once.
 *
 * @param selection  Selection to prune; mutated only when a hidden element is selected.
 * @param model      Model the visibility walk reads; borrowed.
 * @param scene      Built scene tables; borrowed.
 * @param visibility Hidden-node state; borrowed.
 * @return What changed (empty when every selected element is still visible).
 */
inline SelectionChange pruneHiddenSelection(MeshSelection& selection, const vn::models::Model& model,
                                             const MeshScene& scene, const MeshVisibility& visibility)
{
    SelectionChange change;

    std::vector<bool> node_visible(model.nodes().size(), false);
    for (const std::uint32_t node_index : visibleNodePopulation(model, scene, visibility)) {
        node_visible[node_index] = true;
    }
    std::vector<std::uint32_t> hidden_nodes;
    for (const std::uint32_t node_index : selection.selectedNodes()) {
        if (node_index >= model.nodes().size() || !node_visible[node_index]) {
            hidden_nodes.push_back(node_index);
        }
    }
    if (!hidden_nodes.empty()) {
        change |= selection.selectNodes(hidden_nodes, SelectionMode::Remove);
    }

    std::vector<bool> entry_visible(model.meshes().size(), false);
    for (const std::uint32_t entry_index : visibleEntryPopulation(model, scene, visibility)) {
        entry_visible[entry_index] = true;
    }
    std::vector<kit::TriangleRef> hidden_triangles;
    for (const kit::TriangleRef& ref : selection.selectedTriangles()) {
        if (ref.entry >= entry_visible.size() || !entry_visible[ref.entry]) {
            hidden_triangles.push_back(ref);
        }
    }
    if (!hidden_triangles.empty()) {
        change |= selection.selectTriangles(hidden_triangles, SelectionMode::Remove);
    }
    return change;
}

} // namespace selectionpopulation

} // namespace meshstudio
