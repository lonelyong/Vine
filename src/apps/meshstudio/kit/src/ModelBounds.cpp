#include <vine/meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

namespace vn::meshstudio::kit
{

ModelBounds modelBounds(const vn::models::Model& model)
{
    ModelBounds bounds;
    if (model.nodes().empty() || model.root() >= model.nodes().size()) {
        return bounds;
    }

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

            vn::geom::spatial::Aabbd local = vn::geom::spatial::Aabbd::empty();
            for (const vn::math::Vec3f& position : entry.mesh->positions()) {
                local.expandBy(vn::math::Point3d(position.x, position.y, position.z));
            }
            const vn::geom::spatial::Aabbd placed = local.transformed(world);
            if (!placed.isValid()) {
                continue;
            }

            const vn::math::Point3d low  = placed.min();
            const vn::math::Point3d high = placed.max();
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

} // namespace vn::meshstudio::kit
