#pragma once

#include <cstdint>

#include <vine/Ptr.hpp>

#include <vine/graphics/Geometry.hpp>

#include "DrawListBake.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief Walks a scene's baked rows and visits every drawable geometry leaf the layer mask selects.
 *
 * @details
 * - ONE DERIVED TABLE: scene picking reads the same live rows a collection reads, so boxes, folded opacity, resolved
 *   layers and accumulated world matrices have one owner and one invalidation path (the change feed and the watched
 *   position/instance buffers). The walk never touches a node's own transform or bounds.
 * - A row's subtree is skipped when its folded opacity is zero, when its layer union does not intersect the mask, or
 *   when its current world box misses the query's box test. A row whose box is unbounded or not valid is never culled.
 * - A geometry leaf is visited only when its resolved layers match; a container stands for structure, so its own
 *   layers never prune a child (its layer union gate already covers the subtree).
 *
 * @tparam BoxMayHit      Callable `(const Aabbd&) -> bool` answering whether a world-space box may hit.
 * @tparam VisitGeometry  Callable `(const sptr<Geometry>&, const Mat4d&)`, receiving the leaf and its world matrix.
 * @param bake       Live scene rows (see SceneRows::liveRows).
 * @param layer_mask Layers this query picks.
 * @param box_may_hit Conservative world-box reject.
 * @param visit_geometry Leaf callback.
 */
template <typename BoxMayHit, typename VisitGeometry>
void walkPickableRows(const SceneBake& bake, const std::uint32_t layer_mask, BoxMayHit&& box_may_hit,
                      VisitGeometry&& visit_geometry)
{
    const auto& rows = bake.rows;
    for (std::uint32_t index = 0U; index < rows.size();) {
        const Row& row = rows[index];
        if (row.resolved.opacity <= 0.0F || (row.resolved.layers_union & layer_mask) == 0U ||
            (!row.resolved.unbounded && row.resolved.world_box.isValid() && !box_may_hit(row.resolved.world_box))) {
            index = row.links.end;
            continue;
        }
        if (row.own.body.geometry_slot != kNoGeometrySlot && (row.resolved.layers & layer_mask) != 0U) {
            const GeometrySlot& slot = bake.content.geometries.at(row.own.body.geometry_slot);
            visit_geometry(slot.geometry, row.resolved.world);
        }
        ++index;
    }
}

} // namespace detail

VN_GRAPHICS_NS_END
