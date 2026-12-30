#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>

#include "MeshScene.hpp"
#include "MeshSelection.hpp"

namespace meshstudio
{

/**
 * @brief Computes the world-space box a view should frame for the current selection.
 *
 * @details
 * - A non-empty node selection frames the union of the selected model nodes' world boxes (each scene node's
 *   `boundingBox()`); with no node selected, a triangle selection frames the union of its triangles in world space,
 *   applying every placement's accumulated node transform.
 * - It reads the headless selection and the built scene tables; it mutates nothing and knows no camera or render
 *   control, so the framing rule is testable without a view.
 *
 * @param model     Model the scene was built from; borrowed.
 * @param scene     Built scene tables; borrowed.
 * @param selection Current selection; borrowed.
 * @return The world box, or no value when nothing valid is selected or the selected geometry has no bounds.
 */
inline std::optional<vn::geom::spatial::Aabbd> selectionFrameBox(const vn::models::Model& model, const MeshScene& scene,
                                                                  const MeshSelection& selection)
{
    const std::span<const std::uint32_t> nodes = selection.selectedNodes();
    if (!nodes.empty()) {
        vn::geom::spatial::Aabbd box = vn::geom::spatial::Aabbd::empty();
        for (const std::uint32_t index : nodes) {
            const vn::sptr<vn::graphics::Node>& node = scene.nodeAt(index);
            if (node == nullptr) {
                continue;
            }
            const vn::geom::spatial::Aabbd node_box = node->boundingBox();
            if (node_box.isValid()) {
                box.expandBy(node_box);
            }
        }
        if (box.isValid()) {
            return box;
        }
        return std::nullopt;
    }

    const std::span<const kit::TriangleRef> selected = selection.selectedTriangles();
    if (selected.empty() || model.nodes().empty() || model.root() >= model.nodes().size()) {
        return std::nullopt;
    }

    vn::geom::spatial::Aabbd box = vn::geom::spatial::Aabbd::empty();
    std::vector<bool>         on_path(model.nodes().size(), false);
    const auto                visit = [&](auto&& self, const std::uint32_t index, const vn::math::Mat4d& parent) -> void {
        if (index >= model.nodes().size() || on_path[index]) {
            return;
        }
        on_path[index] = true;
        const vn::models::Model::Node& node  = model.nodes()[index];
        const vn::math::Mat4d          world = parent * node.transform;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size() || model.meshes()[entry_index].mesh == nullptr) {
                continue;
            }
            const auto* mesh = vn::obj_cast<vn::models::Mesh>(model.meshes()[entry_index].mesh.get());
            if (mesh == nullptr) {
                continue;
            }
            const auto positions = mesh->positions();
            for (const kit::TriangleRef& ref : selected) {
                if (ref.entry != entry_index) {
                    continue;
                }
                const auto corners = mesh->triangleAt(ref.triangle);
                if (!corners.has_value()) {
                    continue;
                }
                for (const std::uint32_t corner : *corners) {
                    if (corner >= positions.size()) {
                        continue;
                    }
                    const vn::math::Vec3f& position = positions[corner];
                    box.expandBy(world * vn::math::Point3d(position.x, position.y, position.z));
                }
            }
        }
        for (const std::uint32_t child : node.children) {
            self(self, child, world);
        }
        on_path[index] = false;
    };
    visit(visit, model.root(), vn::math::Mat4d{});
    if (!box.isValid()) {
        return std::nullopt;
    }
    return box;
}

} // namespace meshstudio
