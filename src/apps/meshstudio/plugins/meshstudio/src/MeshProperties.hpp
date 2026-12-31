#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <meshstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/models/Material.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>

#include "MeshDocument.hpp"

namespace meshstudio
{

/// Read-only view data for one mesh entry shown by the properties panel.
struct MeshEntryProperties {
    vn::String  mesh_name;
    vn::String  material_name;
    std::size_t vertices{ 0 };
    std::size_t triangles{ 0 };
    bool        has_normals{ false };
    bool        has_texcoords{ false };
    bool        has_colors{ false };
};

/// Read-only view data for one selected node and its entries.
struct MeshNodeProperties {
    std::uint32_t                    node_index{ 0 };
    vn::String                       name;
    vn::math::Mat4d                  transform{};
    std::vector<MeshEntryProperties> entries;
};

/**
 * @brief Read-only properties of the current selection: the selected nodes and their entries, or a triangle set.
 *
 * @details
 * - Headless model of what the properties panel renders, so the extraction from the document/view is testable
 *   without Qt and the panel stays a thin presentation adapter (the same split as `MeshSelection` and the view).
 * - The node selection is a set: `nodes` holds every selected model node in ascending index order. A single-node
 *   selection is the one-element case (`singleNode()`), which the panel presents as an editable name plus transform
 *   and entry facts; a multi-node selection is summarized per node.
 */
struct MeshPropertiesView {
    enum class SelectionKind : std::uint8_t
    {
        None,
        Nodes,
        Triangles,
    };

    SelectionKind                    kind{ SelectionKind::None };
    std::vector<MeshNodeProperties>  nodes;
    std::size_t                      selected_triangles{ 0 };

    /// @return True when exactly one model node is selected.
    bool singleNode() const noexcept
    {
        return kind == SelectionKind::Nodes && nodes.size() == 1u;
    }

    /// @return The single selected node, or null when zero or several nodes are selected.
    const MeshNodeProperties* node() const noexcept
    {
        return singleNode() ? &nodes.front() : nullptr;
    }
};

/**
 * @brief Extracts the properties of a selection from @p document.
 *
 * @details
 * - The caller passes the selected node indices and triangle addresses, so this snapshot reads the model alone and
 *   stays independent of the render view and Qt. The panel supplies the view's current selection spans.
 *
 * @param document           Document whose model supplies node and entry facts; borrowed.
 * @param selected_nodes     Selected model-node indices; may be empty.
 * @param selected_triangles Selected `(entry, triangle)` addresses; used only when @p selected_nodes is empty.
 * @return The selection kind and the selected node/entry or triangle facts.
 */
inline MeshPropertiesView describeSelection(const MeshDocument& document,
                                            const std::span<const std::uint32_t> selected_nodes,
                                            const std::span<const kit::TriangleRef> selected_triangles)
{
    MeshPropertiesView result;
    const vn::models::Model* model = document.model();
    if (model == nullptr) {
        return result;
    }
    if (!selected_nodes.empty()) {
        for (const std::uint32_t node_index : selected_nodes) {
            if (node_index >= model->nodes().size()) {
                continue;
            }
            const vn::models::Model::Node& node = model->nodes()[node_index];
            MeshNodeProperties             properties;
            properties.node_index = node_index;
            properties.name       = node.name;
            properties.transform  = node.transform;
            for (const std::uint32_t entry_index : node.meshes) {
                if (entry_index >= model->meshes().size()) {
                    continue;
                }
                const vn::models::Model::Entry& entry = model->meshes()[entry_index];
                const auto*                     mesh  = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
                if (mesh == nullptr) {
                    continue;
                }
                MeshEntryProperties entry_properties;
                entry_properties.mesh_name     = mesh->name();
                entry_properties.material_name = entry.material != nullptr ? entry.material->name() : vn::String{};
                entry_properties.vertices      = mesh->vertexCount();
                entry_properties.triangles     = mesh->triangleCount();
                entry_properties.has_normals   = mesh->normals().size() == entry_properties.vertices;
                entry_properties.has_texcoords = mesh->texcoords().size() == entry_properties.vertices;
                entry_properties.has_colors    = mesh->colors().size() == entry_properties.vertices;
                properties.entries.push_back(std::move(entry_properties));
            }
            result.nodes.push_back(std::move(properties));
        }
        if (!result.nodes.empty()) {
            result.kind = MeshPropertiesView::SelectionKind::Nodes;
        }
        return result;
    }
    if (!selected_triangles.empty()) {
        result.kind               = MeshPropertiesView::SelectionKind::Triangles;
        result.selected_triangles = selected_triangles.size();
    }
    return result;
}

} // namespace meshstudio
