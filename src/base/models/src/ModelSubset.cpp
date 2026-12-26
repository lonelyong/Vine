#include <vine/models/ModelSubset.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/TriangleMesh.hpp>

VN_MODELS_NS_BEGIN

namespace
{

constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

/**
 * @brief Normalizes a triangle selection against one mesh's triangle count.
 *
 * @param triangles      Requested triangle ordinals.
 * @param triangle_count Number of triangles in the mesh.
 * @return Sorted unique valid ordinals; empty when none is valid.
 */
std::vector<std::uint32_t> normalizeTriangles(std::vector<std::uint32_t> triangles, const std::size_t triangle_count)
{
    std::erase_if(triangles, [triangle_count](const std::uint32_t triangle) { return triangle >= triangle_count; });
    std::sort(triangles.begin(), triangles.end());
    triangles.erase(std::unique(triangles.begin(), triangles.end()), triangles.end());
    return triangles;
}

/**
 * @brief Builds a compacted triangle mesh holding only @p triangles of @p mesh.
 *
 * @details
 * - Vertices are compacted in first-use order; valid per-vertex channels follow the same remapping. The source
 *   mesh's name is preserved. The caller has already normalized @p triangles to valid, sorted unique ordinals.
 *
 * @param mesh      Source mesh; borrowed.
 * @param triangles Valid triangle ordinals to keep.
 * @return The new mesh, or null when no triangle survives or the source mesh is invalid.
 */
vn::sptr<vn::models::TriangleMesh> buildFilteredMesh(const vn::models::Mesh& mesh,
                                                     const std::vector<std::uint32_t>& triangles)
{
    if (!mesh.isValid() || triangles.empty()) {
        return {};
    }
    const std::size_t vertex_count = mesh.vertexCount();
    const auto        positions    = mesh.positions();
    const auto        normals      = mesh.normals();
    const auto        texcoords    = mesh.texcoords();
    const auto        colors       = mesh.colors();
    const bool        has_normals  = normals.size() == vertex_count;
    const bool        has_texcoords = texcoords.size() == vertex_count;
    const bool        has_colors   = colors.size() == vertex_count;

    std::vector<std::uint32_t> old_to_new(vertex_count, kNoIndex);
    vn::models::Vec3fArray     new_positions;
    vn::models::Vec3fArray     new_normals;
    vn::models::Vec2fArray     new_texcoords;
    vn::models::Vec4fArray     new_colors;
    vn::models::UInt32Array    new_indices;
    new_positions.reserve(std::min(vertex_count, triangles.size() * 3u));
    new_indices.reserve(triangles.size() * 3u);
    if (has_normals) {
        new_normals.reserve(std::min(vertex_count, triangles.size() * 3u));
    }
    if (has_texcoords) {
        new_texcoords.reserve(std::min(vertex_count, triangles.size() * 3u));
    }
    if (has_colors) {
        new_colors.reserve(std::min(vertex_count, triangles.size() * 3u));
    }

    for (const std::uint32_t triangle : triangles) {
        const std::optional<std::array<std::uint32_t, 3>> corners = mesh.triangleAt(triangle);
        if (!corners.has_value()) {
            continue;
        }
        for (const std::uint32_t old_index : *corners) {
            if (old_index >= vertex_count) {
                continue;
            }
            std::uint32_t& mapped = old_to_new[old_index];
            if (mapped == kNoIndex) {
                mapped = static_cast<std::uint32_t>(new_positions.size());
                new_positions.push_back(positions[old_index]);
                if (has_normals) {
                    new_normals.push_back(normals[old_index]);
                }
                if (has_texcoords) {
                    new_texcoords.push_back(texcoords[old_index]);
                }
                if (has_colors) {
                    new_colors.push_back(colors[old_index]);
                }
            }
            new_indices.push_back(mapped);
        }
    }
    if (new_indices.empty()) {
        return {};
    }

    auto result = vn::make_shared<vn::models::TriangleMesh>();
    result->setPositions(std::move(new_positions));
    result->setIndices(std::move(new_indices));
    if (has_normals) {
        result->setNormals(std::move(new_normals));
    }
    if (has_texcoords) {
        result->setTexcoords(std::move(new_texcoords));
    }
    if (has_colors) {
        result->setColors(std::move(new_colors));
    }
    result->setName(mesh.name());
    return result;
}

struct EntryVariantKey {
    std::uint32_t              entry{ 0 };
    std::vector<std::uint32_t> triangles;

    friend bool operator<(const EntryVariantKey& left, const EntryVariantKey& right)
    {
        if (left.entry != right.entry) {
            return left.entry < right.entry;
        }
        return left.triangles < right.triangles;
    }
};

} // namespace

ModelSubset::ModelSubset(const Model& source)
  : source_(&source)
  , explicit_nodes_(source.nodes().size(), false)
  , explicit_entries_(source.meshes().size(), false)
  , node_overrides_(source.nodes().size())
{}

void ModelSubset::includeAll()
{
    include_all_nodes_ = true;
    all_entries_       = true;
}

void ModelSubset::includeAllNodes()
{
    include_all_nodes_ = true;
}

void ModelSubset::includeNode(const std::uint32_t node)
{
    if (source_ != nullptr && node < explicit_nodes_.size()) {
        explicit_nodes_[node] = true;
    }
}

void ModelSubset::includeSubtree(const std::uint32_t node)
{
    if (source_ == nullptr || node >= source_->nodes().size()) {
        return;
    }
    std::vector<std::uint32_t> stack{ node };
    std::vector<bool>          visited(source_->nodes().size(), false);
    while (!stack.empty()) {
        const std::uint32_t current = stack.back();
        stack.pop_back();
        if (current >= source_->nodes().size() || visited[current]) {
            continue;
        }
        visited[current]        = true;
        explicit_nodes_[current] = true;
        for (const std::uint32_t child : source_->nodes()[current].children) {
            if (child < source_->nodes().size()) {
                stack.push_back(child);
            }
        }
    }
}

void ModelSubset::includeAllEntries()
{
    all_entries_ = true;
}

void ModelSubset::includeEntry(const std::uint32_t entry)
{
    if (source_ != nullptr && entry < explicit_entries_.size()) {
        explicit_entries_[entry] = true;
    }
}

void ModelSubset::includeTriangle(const std::uint32_t entry, const std::uint32_t triangle)
{
    if (source_ == nullptr || entry >= explicit_entries_.size()) {
        return;
    }
    explicit_entries_[entry] = true;
    global_triangles_[entry].push_back(triangle);
}

void ModelSubset::includeNodeEntry(const std::uint32_t node, const std::uint32_t entry)
{
    if (source_ == nullptr || node >= explicit_nodes_.size() || entry >= explicit_entries_.size()) {
        return;
    }
    explicit_nodes_[node] = true;
    if (!node_overrides_[node].has_value()) {
        node_overrides_[node] = NodeOverride{};
    }
    node_overrides_[node]->entries.try_emplace(entry);
}

void ModelSubset::includeNodeTriangle(const std::uint32_t node, const std::uint32_t entry,
                                      const std::uint32_t triangle)
{
    if (source_ == nullptr || node >= explicit_nodes_.size() || entry >= explicit_entries_.size()) {
        return;
    }
    explicit_nodes_[node] = true;
    if (!node_overrides_[node].has_value()) {
        node_overrides_[node] = NodeOverride{};
    }
    node_overrides_[node]->entries[entry].push_back(triangle);
}

std::optional<Model> ModelSubset::build() const
{
    if (source_ == nullptr) {
        return std::nullopt;
    }
    const Model&                 model   = *source_;
    const std::vector<Model::Node>& nodes = model.nodes();
    const std::vector<Model::Entry>& entries = model.meshes();
    if (nodes.empty() || model.root() >= nodes.size()) {
        return std::nullopt;
    }

    std::vector<std::vector<std::uint32_t>> parents(nodes.size());
    for (std::uint32_t node_index = 0u; node_index < nodes.size(); ++node_index) {
        for (const std::uint32_t child : nodes[node_index].children) {
            if (child >= nodes.size()) {
                return std::nullopt;
            }
            parents[child].push_back(node_index);
        }
        for (const std::uint32_t entry : nodes[node_index].meshes) {
            if (entry >= entries.size()) {
                return std::nullopt;
            }
        }
    }

    // Reachability and cycle check from the root; finish order is children-before-parents.
    std::vector<std::uint8_t> color(nodes.size(), 0u);
    std::vector<std::uint32_t> finish_order;
    finish_order.reserve(nodes.size());
    struct Frame {
        std::uint32_t node{ 0 };
        std::size_t   next_child{ 0 };
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{ model.root(), 0u });
    color[model.root()] = 1u;
    while (!stack.empty()) {
        Frame& frame = stack.back();
        const std::vector<std::uint32_t>& children = nodes[frame.node].children;
        if (frame.next_child < children.size()) {
            const std::uint32_t child = children[frame.next_child++];
            if (color[child] == 1u) {
                return std::nullopt;
            }
            if (color[child] == 0u) {
                color[child] = 1u;
                stack.push_back(Frame{ child, 0u });
            }
        }
        else {
            color[frame.node] = 2u;
            finish_order.push_back(frame.node);
            stack.pop_back();
        }
    }

    std::vector<bool> included(nodes.size(), false);
    if (include_all_nodes_) {
        for (std::uint32_t node_index = 0u; node_index < nodes.size(); ++node_index) {
            if (color[node_index] != 0u) {
                included[node_index] = true;
            }
        }
    }
    else {
        std::vector<std::uint32_t> pending;
        for (std::uint32_t node_index = 0u; node_index < nodes.size(); ++node_index) {
            if (explicit_nodes_[node_index] && color[node_index] != 0u) {
                pending.push_back(node_index);
            }
        }
        while (!pending.empty()) {
            const std::uint32_t node_index = pending.back();
            pending.pop_back();
            if (included[node_index]) {
                continue;
            }
            included[node_index] = true;
            for (const std::uint32_t parent : parents[node_index]) {
                if (!included[parent]) {
                    pending.push_back(parent);
                }
            }
        }
    }

    std::vector<Model::Entry> new_entries;
    std::map<EntryVariantKey, std::uint32_t> variant_to_entry;
    std::vector<std::vector<std::uint32_t>> node_new_meshes(nodes.size());

    const auto resolve_entry = [&](const std::uint32_t source_entry_index,
                                   const std::vector<std::uint32_t>& raw_triangles) -> std::optional<std::uint32_t> {
        if (source_entry_index >= entries.size()) {
            return std::nullopt;
        }
        const Model::Entry& source_entry = entries[source_entry_index];
        if (source_entry.mesh == nullptr || !source_entry.mesh->isValid()) {
            return std::nullopt;
        }
        const vn::models::Mesh& mesh           = *source_entry.mesh;
        const std::size_t       triangle_count = mesh.triangleCount();
        std::vector<std::uint32_t> triangles   = normalizeTriangles(raw_triangles, triangle_count);
        if (!raw_triangles.empty() && triangles.empty()) {
            return std::nullopt;
        }
        if (!triangles.empty() && triangles.size() == triangle_count) {
            triangles.clear(); // selecting every triangle is the whole entry; keep the source mesh shared
        }

        EntryVariantKey key{ source_entry_index, triangles };
        if (const auto found = variant_to_entry.find(key); found != variant_to_entry.end()) {
            return found->second;
        }

        Model::Entry derived;
        derived.material = source_entry.material;
        if (triangles.empty()) {
            derived.mesh = source_entry.mesh;
        }
        else {
            vn::sptr<vn::models::TriangleMesh> filtered = buildFilteredMesh(mesh, triangles);
            if (filtered == nullptr) {
                return std::nullopt;
            }
            derived.mesh = std::move(filtered);
        }
        const std::uint32_t new_index = static_cast<std::uint32_t>(new_entries.size());
        new_entries.push_back(std::move(derived));
        variant_to_entry.emplace(std::move(key), new_index);
        return new_index;
    };

    for (std::uint32_t node_index = 0u; node_index < nodes.size(); ++node_index) {
        if (!included[node_index]) {
            continue;
        }
        const Model::Node& node = nodes[node_index];
        std::map<std::uint32_t, std::vector<std::uint32_t>> requested;

        for (const std::uint32_t entry_index : node.meshes) {
            if (!all_entries_ && !explicit_entries_[entry_index]) {
                continue;
            }
            const auto global = global_triangles_.find(entry_index);
            requested[entry_index] = global != global_triangles_.end() ? global->second : std::vector<std::uint32_t>{};
        }
        if (node_overrides_[node_index].has_value()) {
            for (const auto& [entry_index, triangles] : node_overrides_[node_index]->entries) {
                if (std::find(node.meshes.begin(), node.meshes.end(), entry_index) == node.meshes.end()) {
                    continue;
                }
                requested[entry_index] = triangles;
            }
        }

        for (const auto& [entry_index, triangles] : requested) {
            if (entry_index >= entries.size() || entries[entry_index].mesh == nullptr ||
                !entries[entry_index].mesh->isValid()) {
                return std::nullopt;
            }
            const std::optional<std::uint32_t> new_entry = resolve_entry(entry_index, triangles);
            if (new_entry.has_value()) {
                node_new_meshes[node_index].push_back(*new_entry);
            }
        }
    }

    if (new_entries.empty()) {
        return std::nullopt;
    }

    std::vector<bool> kept(nodes.size(), false);
    for (const std::uint32_t node_index : finish_order) {
        if (!included[node_index]) {
            continue;
        }
        bool has_child = false;
        for (const std::uint32_t child : nodes[node_index].children) {
            if (kept[child]) {
                has_child = true;
                break;
            }
        }
        kept[node_index] = !node_new_meshes[node_index].empty() || has_child;
    }
    if (!kept[model.root()]) {
        return std::nullopt;
    }

    std::vector<std::uint32_t> old_to_new_node(nodes.size(), kNoIndex);
    std::uint32_t              next_node = 0u;
    for (std::uint32_t node_index = 0u; node_index < nodes.size(); ++node_index) {
        if (kept[node_index]) {
            old_to_new_node[node_index] = next_node++;
        }
    }

    std::vector<Model::Node> new_nodes;
    new_nodes.reserve(next_node);
    for (std::uint32_t node_index = 0u; node_index < nodes.size(); ++node_index) {
        if (!kept[node_index]) {
            continue;
        }
        const Model::Node& source_node = nodes[node_index];
        Model::Node        derived_node;
        derived_node.name      = source_node.name;
        derived_node.transform = source_node.transform;
        for (const std::uint32_t child : source_node.children) {
            if (kept[child]) {
                derived_node.children.push_back(old_to_new_node[child]);
            }
        }
        derived_node.meshes = node_new_meshes[node_index];
        new_nodes.push_back(std::move(derived_node));
    }

    Model result;
    result.setRoot(old_to_new_node[model.root()]);
    result.setNodes(std::move(new_nodes));
    result.setMeshes(std::move(new_entries));
    return result;
}

VN_MODELS_NS_END
