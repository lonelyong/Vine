#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

namespace meshstudio::kit
{

namespace
{

/**
 * @brief The local-space box of the vertices the mesh's topology actually draws.
 *
 * @details
 * - A triangle mesh reads its triangles and a line mesh its segments; vertices no corner names stay stored in the
 *   mesh but are not drawn, so they must not stretch the readout. Non-finite positions are ignored rather than
 *   turning the box into NaN.
 *
 * @param mesh Mesh to measure; borrowed.
 * @return The valid local box, or an empty (invalid) box when no topology draws a finite vertex.
 */
vn::geom::spatial::Aabbd drawnLocalBounds(const vn::models::Mesh& mesh)
{
    vn::geom::spatial::Aabbd local = vn::geom::spatial::Aabbd::empty();
    const auto                positions = mesh.positions();
    const auto                include   = [&local, positions](const std::uint32_t vertex) {
        if (vertex >= positions.size()) {
            return;
        }
        const vn::math::Vec3f& position = positions[vertex];
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
            return;
        }
        local.expandBy(vn::math::Point3d(position.x, position.y, position.z));
    };

    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        const auto corners = mesh.triangleAt(triangle);
        if (!corners.has_value()) {
            continue;
        }
        for (const std::uint32_t corner : *corners) {
            include(corner);
        }
    }
    const std::size_t segments = mesh.segmentCount();
    for (std::size_t segment = 0; segment < segments; ++segment) {
        const auto ends = mesh.segmentAt(segment);
        if (!ends.has_value()) {
            continue;
        }
        for (const std::uint32_t end : *ends) {
            include(end);
        }
    }
    return local;
}

} // namespace

ModelBounds modelBounds(const vn::models::Model& model)
{
    ModelBounds bounds;
    if (model.nodes().empty() || model.root() >= model.nodes().size()) {
        return bounds;
    }

    // One local box per entry: a shared entry placed by several nodes is measured once and transformed per placement.
    std::vector<std::optional<vn::geom::spatial::Aabbd>> local_bounds(model.meshes().size());

    // One walk with the accumulated transform. A cyclic reference is cut at the second visit - the same rule
    // sceneFromModel() applies - because a malformed file must not make a readout recurse forever.
    std::vector<bool> on_path(model.nodes().size(), false);
    const auto        visit = [&](auto&& self, std::uint32_t index, const vn::math::Mat4d& parent) -> void {
        if (index >= model.nodes().size() || on_path[index]) {
            return;
        }
        on_path[index] = true;

        const vn::models::Model::Node& node  = model.nodes()[index];
        const vn::math::Mat4d          world = parent * node.transform;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                continue;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr) {
                continue;
            }
            std::optional<vn::geom::spatial::Aabbd>& cached = local_bounds[entry_index];
            if (!cached.has_value()) {
                cached = drawnLocalBounds(*entry.mesh);
            }
            if (!cached->isValid()) {
                continue;
            }
            const vn::geom::spatial::Aabbd placed = cached->transformed(world);
            if (!placed.isValid()) {
                continue;
            }

            const vn::math::Point3d low  = placed.min();
            const vn::math::Point3d high = placed.max();
            if (!std::isfinite(low.x) || !std::isfinite(low.y) || !std::isfinite(low.z) || !std::isfinite(high.x) ||
                !std::isfinite(high.y) || !std::isfinite(high.z)) {
                continue;
            }
            if (bounds.empty) {
                bounds.minimum = vn::math::Vec3d(low.x, low.y, low.z);
                bounds.maximum = vn::math::Vec3d(high.x, high.y, high.z);
                bounds.empty   = false;
            }
            else {
                bounds.minimum = vn::math::Vec3d(std::min(bounds.minimum.x, low.x), std::min(bounds.minimum.y, low.y), std::min(bounds.minimum.z, low.z));
                bounds.maximum = vn::math::Vec3d(std::max(bounds.maximum.x, high.x), std::max(bounds.maximum.y, high.y), std::max(bounds.maximum.z, high.z));
            }
        }

        for (const std::uint32_t child_index : node.children) {
            self(self, child_index, world);
        }
        on_path[index] = false;
    };
    visit(visit, model.root(), vn::math::Mat4d{});
    return bounds;
}

} // namespace meshstudio::kit
