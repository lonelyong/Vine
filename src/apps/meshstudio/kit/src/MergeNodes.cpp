#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Material.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

namespace detail
{

/// One material's share of a merge: the material object and the global corner indices its triangles use.
struct MergeGroup {
    vn::sptr<vn::models::Material> material;
    vn::String                              name;
    std::vector<std::uint32_t>              corners;
};

/// The vertex arrays a merge bakes, plus the flags that decide which channels survive.
struct MergeBake {
    vn::models::Vec3fArray      positions;
    vn::models::Vec3fArray      normals;
    vn::models::Vec2fArray      texcoords;
    vn::models::Vec4fArray      colors;
    bool                        any_colors{ false };
    bool                        all_texcoords{ true };
    bool                        all_normals{ true };
    bool                        normals_ok{ true };
    std::vector<MergeGroup>     groups;
    std::unordered_map<const vn::models::Material*, std::size_t> group_of;
};

/**
 * @brief Appends one placement's vertices and triangles to a merge bake.
 *
 * @details
 * - Positions are placed by @p relative; normals by its inverse-transpose and normalized. A negative
 *   determinant swaps a corner pair so the winding still faces out.
 * - Missing attributes follow the `loadMerged` rule: a colour-less mesh contributes opaque white, texture
 *   coordinates are all-or-nothing, and a normal array is dropped whole when any placement lacks it (the
 *   caller then re-authors smooth normals through `smoothNormals()`).
 *
 * @param bake     Target arrays and groups.
 * @param entry    Model entry the placement draws (its material selects the group).
 * @param mesh     Mesh to append.
 * @param relative Transform from the mesh's local space to the merge's output space.
 * @param meter    Progress/cancellation meter of the run.
 * @return false when the meter observed a stop request (the caller discards the staged bake).
 */
inline bool appendMergePlacement(MergeBake& bake, const vn::models::Model::Entry& entry, const vn::models::Mesh& mesh,
                                 const vn::math::Mat4d& relative, WorkMeter& meter)
{
    const auto positions = mesh.positions();
    if (positions.empty()) {
        return true;
    }
    const auto normals   = mesh.normals();
    const auto texcoords = mesh.texcoords();
    const auto colors    = mesh.colors();
    const bool has_normals = normals.size() == positions.size();
    const bool has_uv      = texcoords.size() == positions.size();
    const bool has_colors  = colors.size() == positions.size();
    if (!has_normals) {
        bake.all_normals = false;
    }
    if (!has_uv) {
        bake.all_texcoords = false;
    }
    if (has_colors) {
        bake.any_colors = true;
    }

    const double          determinant = relative.determinant();
    vn::math::Mat4d       inverse     = relative;
    const bool            invertible  = inverse.invert();
    if (has_normals && !invertible) {
        bake.normals_ok = false;
    }
    const vn::math::Mat4d normal_matrix = inverse.transposed();

    const auto base = static_cast<std::uint32_t>(bake.positions.size());
    // Vectors grow geometrically instead of reserving an exact capacity per placement: a model with many placements
    // would otherwise reallocate (and copy) its whole baked arrays once per node.
    for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
        if (!meter.tick()) {
            return false;
        }
        const vn::math::Vec3f     source = positions[vertex];
        const vn::math::Point3d   placed = relative * vn::math::Point3d(source.x, source.y, source.z);
        bake.positions.emplace_back(static_cast<float>(placed.x), static_cast<float>(placed.y), static_cast<float>(placed.z));

        if (has_normals && invertible) {
            const vn::math::Vec3d transformed = normal_matrix * vn::math::Vec3d(normals[vertex].x, normals[vertex].y, normals[vertex].z);
            const double          length2     = transformed.length2();
            const double          scale       = length2 > 0.0 ? 1.0 / std::sqrt(length2) : 0.0;
            bake.normals.emplace_back(static_cast<float>(transformed.x * scale),
                                      static_cast<float>(transformed.y * scale),
                                      static_cast<float>(transformed.z * scale));
        }
        else {
            // Placeholder; the array is cleared whole when any placement lacks normals (see all_normals).
            bake.normals.emplace_back(0.0f, 0.0f, 1.0f);
        }
        bake.texcoords.push_back(has_uv ? texcoords[vertex] : vn::math::Vec2f(0.0f, 0.0f));
        bake.colors.push_back(has_colors ? colors[vertex] : vn::math::Vec4f(1.0f, 1.0f, 1.0f, 1.0f));
    }

    const vn::models::Material* const key = entry.material.get();
    auto [found, inserted]                = bake.group_of.try_emplace(key, bake.groups.size());
    if (inserted) {
        bake.groups.push_back(MergeGroup{ entry.material, mesh.name(), {} });
    }
    MergeGroup& group = bake.groups[found->second];
    if (group.name.empty()) {
        group.name = mesh.name();
    }

    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (!meter.tick(3u)) {
            return false;
        }
        auto corners = mesh.triangleAt(triangle);
        if (!corners) {
            continue;
        }
        if (determinant < 0.0) {
            std::swap((*corners)[1], (*corners)[2]);
        }
        group.corners.push_back(base + (*corners)[0]);
        group.corners.push_back(base + (*corners)[1]);
        group.corners.push_back(base + (*corners)[2]);
    }
    return true;
}

} // namespace detail

MergeResult mergeNodes(vn::models::Model& model, std::span<const std::uint32_t> roots, const MergeOptions& options,
                       vn::progress::ProgressRange progress)
{
    const auto cancelled_merge = [] {
        MergeResult cancelled;
        cancelled.result = detail::cancelledResult();
        return cancelled;
    };

    MergeResult out;
    const std::vector<vn::models::Model::Node>& nodes = model.nodes();
    const std::size_t                            count = nodes.size();
    if (count == 0 || model.root() >= count) {
        out.result.ok      = false;
        out.result.changed = false;
        out.result.message = vn::String(u8"the model holds no node to merge");
        return out;
    }

    std::vector<std::uint32_t> wanted;
    if (options.scope == MergeScope::Model || roots.empty()) {
        wanted.push_back(model.root());
    }
    else {
        for (const std::uint32_t root : roots) {
            if (root < count) {
                wanted.push_back(root);
            }
        }
    }
    if (wanted.empty()) {
        out.result.ok      = false;
        out.result.changed = false;
        out.result.message = vn::String(u8"no node was named to merge");
        return out;
    }
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());

    // A wanted root is dropped when another wanted root reaches it. One traversal stamp per wanted root avoids the
    // pairwise search and its per-pair visited table; the table itself stays O(#nodes + #wanted) in memory.
    std::vector<std::uint32_t> wanted_at(count, detail::kNoIndex);
    for (std::size_t index = 0; index < wanted.size(); ++index) {
        wanted_at[wanted[index]] = static_cast<std::uint32_t>(index);
    }
    std::vector<bool>          inside_another(wanted.size(), false);
    std::vector<std::uint32_t> visited_stamp(count, 0u);
    std::vector<std::uint32_t> stack;
    std::uint32_t              stamp = 0u;
    for (std::size_t wanted_index = 0; wanted_index < wanted.size(); ++wanted_index) {
        const std::uint32_t start = wanted[wanted_index];
        if (++stamp == 0u) {
            std::fill(visited_stamp.begin(), visited_stamp.end(), 0u);
            stamp = 1u;
        }
        stack.clear();
        stack.push_back(start);
        while (!stack.empty()) {
            const std::uint32_t index = stack.back();
            stack.pop_back();
            if (index >= count || visited_stamp[index] == stamp) {
                continue;
            }
            visited_stamp[index] = stamp;
            if (index != start && wanted_at[index] != detail::kNoIndex) {
                inside_another[wanted_at[index]] = true;
            }
            for (const std::uint32_t child : nodes[index].children) {
                stack.push_back(child);
            }
        }
    }
    std::vector<std::uint32_t> effective;
    for (std::size_t index = 0; index < wanted.size(); ++index) {
        if (!inside_another[index]) {
            effective.push_back(wanted[index]);
        }
    }
    if (effective.empty()) {
        out.result.ok      = true;
        out.result.changed = false;
        out.result.message = vn::String(u8"nothing to merge");
        return out;
    }

    std::vector<bool> selected(count, false);
    for (const std::uint32_t root : effective) {
        std::vector<bool> visited(count, false);
        std::vector<std::uint32_t> stack{ root };
        while (!stack.empty()) {
            const std::uint32_t index = stack.back();
            stack.pop_back();
            if (index >= count || visited[index]) {
                continue;
            }
            visited[index] = true;
            selected[index] = true;
            for (const std::uint32_t child : nodes[index].children) {
                stack.push_back(child);
            }
        }
    }

    // Parents of every node, so "is this node drawn from outside the selection" has one answer.
    std::vector<std::vector<std::uint32_t>> parents(count);
    for (std::size_t index = 0; index < count; ++index) {
        for (const std::uint32_t child : nodes[index].children) {
            if (child < count) {
                parents[child].push_back(static_cast<std::uint32_t>(index));
            }
        }
    }
    std::vector<bool> effective_root(count, false);
    for (const std::uint32_t root : effective) {
        effective_root[root] = true;
    }
    for (std::size_t index = 0; index < count; ++index) {
        if (!selected[index]) {
            continue;
        }
        std::size_t outside_parents = 0;
        for (const std::uint32_t parent : parents[index]) {
            if (!selected[parent]) {
                ++outside_parents;
            }
        }
        // A selected ROOT is lifted from the one parent it hangs under; two outside parents would mean one of the
        // placements is baked and both are removed - a silent loss - so that is refused like a shared descendant.
        if (effective_root[index]) {
            if (outside_parents > 1) {
                out.result.ok      = false;
                out.result.changed = false;
                out.result.message = vn::String(u8"the selected node is drawn from more than one parent; nothing was merged");
                return out;
            }
        }
        else if (outside_parents > 0) {
            out.result.ok      = false;
            out.result.changed = false;
            out.result.message = vn::String(u8"the selection shares a node with a node outside it; nothing was merged");
            return out;
        }
    }

    // The model's first-parent tree and world transforms. The safety check above used the FULL parent table, which is
    // conservative and never drops a placement; this first-parent world is only the reference frame for the bake,
    // while walk_geometry below revisits every placement from each effective root.
    std::vector<std::uint32_t>  first_parent(count, detail::kNoIndex);
    std::vector<vn::math::Mat4d> world(count, vn::math::Mat4d{});
    std::vector<bool>            seen(count, false);
    {
        const auto walk_world = [&](auto&& self, std::uint32_t index) -> void {
            seen[index] = true;
            for (const std::uint32_t child : nodes[index].children) {
                if (child < count && !seen[child]) {
                    first_parent[child] = index;
                    world[child]        = world[index] * nodes[child].transform;
                    self(self, child);
                }
            }
        };
        world[model.root()] = nodes[model.root()].transform;
        walk_world(walk_world, model.root());
    }

    const auto ancestor_chain = [&](std::uint32_t index) {
        std::vector<std::uint32_t> chain;
        while (index < count && chain.size() <= count) {
            chain.push_back(index);
            if (index == model.root()) {
                break;
            }
            index = first_parent[index];
        }
        return chain;
    };

    std::uint32_t lca = model.root();
    {
        std::vector<std::vector<std::uint32_t>> chains;
        chains.reserve(effective.size());
        for (const std::uint32_t root : effective) {
            chains.push_back(ancestor_chain(root));
        }
        for (const std::uint32_t candidate : chains.front()) {
            bool common = true;
            for (std::size_t index = 1; index < chains.size(); ++index) {
                if (std::find(chains[index].begin(), chains[index].end(), candidate) == chains[index].end()) {
                    common = false;
                    break;
                }
            }
            if (common) {
                lca = candidate; // the first common node walking up from the selected root is the deepest
                break;
            }
        }
    }

    // The merged node goes under the nearest ancestor that SURVIVES the merge (the model root case has none).
    std::uint32_t attachment = lca;
    while (attachment < count && selected[attachment]) {
        attachment = first_parent[attachment];
    }
    if (attachment >= count && !selected[model.root()]) {
        attachment = model.root(); // a malformed tree: keep the merged node under the surviving root
    }
    if (attachment < count && !seen[attachment]) {
        attachment = detail::kNoIndex;
    }
    vn::math::Mat4d attach_inverse{};
    if (attachment < count) {
        attach_inverse = world[attachment];
        if (!attach_inverse.invert()) {
            attachment     = detail::kNoIndex;
            attach_inverse = vn::math::Mat4d{};
        }
    }

    // A single node with nothing to bake is content-identical: report it and leave the model alone.
    if (effective.size() == 1) {
        const vn::models::Model::Node& only = nodes[effective.front()];
        if (only.children.empty() && only.meshes.size() == 1) {
            const vn::math::Mat4d relative = attach_inverse * world[effective.front()];
            if (relative.isIdentity()) {
                out.result.ok      = true;
                out.result.changed = false;
                out.result.message = vn::String(u8"the selection is already one node with nothing to bake");
                out.node           = effective.front();
                return out;
            }
        }
    }

    std::size_t total_work = 0u;
    {
        std::vector<bool> on_path(count, false);
        const auto        estimate = [&](auto&& self, std::uint32_t index) -> void {
            if (index >= count || on_path[index]) {
                return;
            }
            on_path[index] = true;
            for (const std::uint32_t entry_index : nodes[index].meshes) {
                if (entry_index >= model.meshes().size()) {
                    continue;
                }
                const auto* mesh = vn::obj_cast<vn::models::Mesh>(model.meshes()[entry_index].mesh.get());
                if (mesh == nullptr || mesh->triangleCount() == 0u) {
                    continue;
                }
                total_work += mesh->positions().size() + static_cast<std::size_t>(mesh->triangleCount()) * 3u * 2u;
            }
            for (const std::uint32_t child : nodes[index].children) {
                if (child < count) {
                    self(self, child);
                }
            }
            on_path[index] = false;
        };
        for (const std::uint32_t root : effective) {
            estimate(estimate, root);
        }
    }

    detail::WorkMeter meter(std::move(progress), total_work);
    if (meter.isCancelled()) {
        return cancelled_merge();
    }

    detail::MergeBake bake;
    bool              bake_cancelled = false;
    {
        std::vector<bool> on_path(count, false);
        const auto        walk_geometry = [&](auto&& self, std::uint32_t index, const vn::math::Mat4d& node_world) -> void {
            if (index >= count || on_path[index] || bake_cancelled) {
                return;
            }
            on_path[index] = true;
            const vn::math::Mat4d relative = attach_inverse * node_world;
            for (const std::uint32_t entry_index : nodes[index].meshes) {
                if (bake_cancelled) {
                    break;
                }
                if (entry_index >= model.meshes().size()) {
                    continue;
                }
                const vn::models::Model::Entry& entry = model.meshes()[entry_index];
                const auto* const               mesh  = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
                if (mesh == nullptr || mesh->triangleCount() == 0u) {
                    continue;
                }
                if (!detail::appendMergePlacement(bake, entry, *mesh, relative, meter)) {
                    bake_cancelled = true;
                }
            }
            for (const std::uint32_t child : nodes[index].children) {
                if (!bake_cancelled && child < count) {
                    self(self, child, node_world * nodes[child].transform);
                }
            }
            on_path[index] = false;
        };
        for (const std::uint32_t root : effective) {
            if (!bake_cancelled) {
                walk_geometry(walk_geometry, root, world[root]);
            }
        }
    }
    if (bake_cancelled) {
        return cancelled_merge();
    }

    bool has_triangles = false;
    for (const detail::MergeGroup& group : bake.groups) {
        if (!group.corners.empty()) {
            has_triangles = true;
            break;
        }
    }
    if (!has_triangles || bake.positions.empty()) {
        out.result.ok      = true;
        out.result.changed = false;
        out.result.message = vn::String(u8"the selection draws no triangle");
        out.node           = effective.front();
        return out;
    }

    const bool carry_normals = bake.all_normals && bake.normals_ok && bake.normals.size() == bake.positions.size();
    const bool carry_uv      = bake.all_texcoords && bake.texcoords.size() == bake.positions.size();
    const bool carry_colors  = bake.any_colors && bake.colors.size() == bake.positions.size();

    std::vector<vn::models::Model::Entry> merged_entries;
    merged_entries.reserve(bake.groups.size());
    // Each placement's global vertices belong to the one material group its entries use, so one remap table can be
    // filled by every group without clearing it: a group only writes the ids it owns.
    std::vector<std::uint32_t> remap(bake.positions.size(), detail::kNoIndex);
    bool                       compaction_cancelled = false;
    for (const detail::MergeGroup& group : bake.groups) {
        if (group.corners.empty()) {
            continue;
        }
        vn::models::Vec3fArray  positions;
        vn::models::UInt32Array indices;
        vn::models::Vec3fArray  normals;
        vn::models::Vec2fArray  texcoords;
        vn::models::Vec4fArray  colors;
        positions.reserve(group.corners.size());
        indices.reserve(group.corners.size());
        if (carry_normals) {
            normals.reserve(group.corners.size());
        }
        if (carry_uv) {
            texcoords.reserve(group.corners.size());
        }
        if (carry_colors) {
            colors.reserve(group.corners.size());
        }

        for (const std::uint32_t global : group.corners) {
            if (!meter.tick()) {
                compaction_cancelled = true;
                break;
            }
            std::uint32_t& local = remap[global];
            if (local == detail::kNoIndex) {
                local = static_cast<std::uint32_t>(positions.size());
                positions.push_back(bake.positions[global]);
                if (carry_normals) {
                    normals.push_back(bake.normals[global]);
                }
                if (carry_uv) {
                    texcoords.push_back(bake.texcoords[global]);
                }
                if (carry_colors) {
                    colors.push_back(bake.colors[global]);
                }
            }
            indices.push_back(local);
        }
        if (compaction_cancelled) {
            break;
        }

        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions(std::move(positions));
        mesh->setIndices(std::move(indices));
        if (carry_normals) {
            mesh->setNormals(std::move(normals));
        }
        if (carry_uv) {
            mesh->setTexcoords(std::move(texcoords));
        }
        if (carry_colors) {
            mesh->setColors(std::move(colors));
        }
        mesh->setName(group.name.empty() ? vn::String(u8"merged") : group.name);
        if (!carry_normals) {
            // A document mesh must be drawable by the smooth stage (location 1); re-authoring is that one rule.
            smoothNormals(*mesh);
        }
        merged_entries.push_back(vn::models::Model::Entry{ std::move(mesh), group.material });
    }
    if (compaction_cancelled || !meter.finish()) {
        return cancelled_merge();
    }

    std::vector<vn::models::Model::Node> new_nodes;
    std::vector<std::uint32_t>            node_map(count, detail::kNoIndex);
    const std::size_t                     removed_nodes = static_cast<std::size_t>(std::count(selected.begin(), selected.end(), true));
    new_nodes.reserve(count - removed_nodes + 1u);
    for (std::size_t index = 0; index < count; ++index) {
        if (selected[index]) {
            continue;
        }
        node_map[index] = static_cast<std::uint32_t>(new_nodes.size());
        new_nodes.push_back(nodes[index]);
    }
    for (vn::models::Model::Node& node : new_nodes) {
        std::vector<std::uint32_t> children;
        children.reserve(node.children.size());
        for (const std::uint32_t child : node.children) {
            if (child < count && node_map[child] != detail::kNoIndex) {
                children.push_back(node_map[child]);
            }
        }
        node.children = std::move(children);
    }

    std::unordered_set<std::uint32_t> used_entries;
    for (const vn::models::Model::Node& node : new_nodes) {
        for (const std::uint32_t entry : node.meshes) {
            if (entry < model.meshes().size()) {
                used_entries.insert(entry);
            }
        }
    }
    std::vector<vn::models::Model::Entry> new_entries;
    std::vector<std::uint32_t>            entry_map(model.meshes().size(), detail::kNoIndex);
    for (std::size_t index = 0; index < model.meshes().size(); ++index) {
        if (!used_entries.contains(static_cast<std::uint32_t>(index))) {
            continue;
        }
        entry_map[index] = static_cast<std::uint32_t>(new_entries.size());
        new_entries.push_back(model.meshes()[index]);
    }
    for (vn::models::Model::Node& node : new_nodes) {
        std::vector<std::uint32_t> meshes;
        meshes.reserve(node.meshes.size());
        for (const std::uint32_t entry : node.meshes) {
            if (entry < entry_map.size() && entry_map[entry] != detail::kNoIndex) {
                meshes.push_back(entry_map[entry]);
            }
        }
        node.meshes = std::move(meshes);
    }

    const std::uint32_t entry_base = static_cast<std::uint32_t>(new_entries.size());
    for (vn::models::Model::Entry& entry : merged_entries) {
        new_entries.push_back(std::move(entry));
    }

    const std::uint32_t merged_index = static_cast<std::uint32_t>(new_nodes.size());
    vn::models::Model::Node merged_node;
    merged_node.name = effective.size() == 1 ? nodes[effective.front()].name : vn::String(u8"merged");
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(merged_entries.size()); ++index) {
        merged_node.meshes.push_back(entry_base + index);
    }
    if (attachment < count && node_map[attachment] != detail::kNoIndex) {
        new_nodes[node_map[attachment]].children.push_back(merged_index);
    }
    new_nodes.push_back(std::move(merged_node));

    const std::uint32_t mapped_root = node_map[model.root()];
    const std::uint32_t new_root    = mapped_root != detail::kNoIndex ? mapped_root : merged_index;
    model.setNodes(std::move(new_nodes));
    model.setMeshes(std::move(new_entries));
    model.setRoot(new_root);

    out.result.ok      = true;
    out.result.changed = true;
    out.node           = merged_index;
    return out;
}

MergeResult mergeNodes(vn::models::Model& model, std::span<const std::uint32_t> roots, const MergeOptions& options)
{
    return mergeNodes(model, roots, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
