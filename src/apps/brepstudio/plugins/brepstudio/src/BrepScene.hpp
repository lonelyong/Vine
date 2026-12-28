#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/models/Material.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>

#include "BrepDisplayMap.hpp"
#include "BrepDisplayMode.hpp"

namespace brepstudio
{

/**
 * @brief BrepStudio's retained scene construction for one tessellated assembly revision.
 *
 * @details
 * - Partitioning mirrors the generic face/edge display policy: face entries go to the opaque main scene and line
 *   entries go to the forward-only transparent edge scene, both converted by `graphics::sceneFromModel(model,
 *   included_entries)` over the one source model, sharing its node table transforms and entry mesh buffers without
 *   copying the model or cloning its node structure.
 * - Placements record `(node, entry, kind)` per built geometry leaf and feed `BrepDisplayMap`, which adds the source
 *   element addresses (occurrence path, `PartId`/`BodyId`, kind, `ElementId`) through the assembly topology sidecar.
 * - The class owns scene roots, node tables, placements and the display map only; installing roots into the view,
 *   lighting, selection/highlight and document state stay with `BrepRenderView`. `build()` takes the view's display
 *   mode and `setDisplayMode()` switches the visibility of the built face and edge roots without rebuilding either
 *   scene or changing the display map.
 * - A content revision shares unchanged body revisions and chunk meshes with the previous projection. When the
 *   model's node structure is unchanged, `build()` reconciles the existing roots and node tree in place: a placement
 *   whose entry mesh and source material are still the same keeps its `Geometry` leaf (and with it its local bounds,
 *   lazy pick tree and material binding), a changed entry is converted once and cloned for all of its placements, and
 *   only the affected node groups are relinked. A newly converted leaf reuses the converted binding a retained leaf
 *   already holds for the same source material and scene partition, so material identity stays one object across the
 *   revision. A structural change (open, reload, or a different product tree) rebuilds from `sceneFromModel()` as
 *   before. The view restores highlight material overrides before calling `build()` so retained leaves and newly
 *   converted leaves keep the conversion's base material binding.
 */
class BrepScene {
  public:
    /// Polygon offset pushing faces away from the viewer (reverse-Z: negative) so B-rep edges win coincident depth.
    inline static constexpr vn::graphics::PolygonOffset kFaceDepthOffset{ -1.0F, -2.0F };
    /// Edge depth policy in the split scene: test against faces, never write depth, accept equal depth.
    inline static constexpr vn::graphics::DepthState kEdgeDepthState{ true, false, vn::graphics::CompareOp::LessEqual };
    /// Width of B-rep edge lines in the transparent edge scene, in framebuffer pixels (device-clamped).
    inline static constexpr float kEdgeLineWidth = 1.5F;

    BrepScene() = default;

    /**
     * @brief Builds or reconciles the scene tables and roots for one source + projection pair in @p display_mode.
     *
     * @details
     * - When the projection's node structure matches the previous build, unchanged placement leaves and node groups
     *   are retained and only changed chunk entries are converted. Any structural mismatch falls back to one full
     *   `sceneFromModel()` conversion.
     *
     * @param assembly     Source assembly snapshot paired with @p display.
     * @param display      Tessellated assembly projection to draw.
     * @param display_mode View display mode applied to the built roots before returning.
     */
    void build(vn::sptr<const vn::brep::Assembly> assembly,
               vn::sptr<const vn::brep::TessellatedAssembly> display,
               BrepDisplayMode display_mode = kBrepDefaultDisplayMode);

    /// Drops roots, tables, placements, retained leaves and display map; base materials are kept for reuse.
    void clear();

    /**
     * @brief Applies a view display mode to the built scene roots.
     *
     * @details
     * - `Edge` hides the face root, `Face` hides the edge root and `EdgeAndFace` shows both. The scene roots, meshes
     *   and display map are not rebuilt, so switching the mode only changes the visibility gate the renderer and
     *   picker already read.
     * - A projection without one kind leaves that root absent; hiding the only root leaves that mode empty.
     *
     * @param mode Display mode to apply.
     */
    void setDisplayMode(BrepDisplayMode mode);

    /// @return True when at least one scene root was built.
    [[nodiscard]] bool hasRoots() const noexcept
    {
        return main_root_ != nullptr || edge_root_ != nullptr;
    }

    /// @return True when face and edge entries live in separate roots/scenes.
    [[nodiscard]] bool splitEdgeScene() const noexcept
    {
        return split_edge_scene_;
    }

    /// @return Main scene root (opaque faces, or the only root for a one-kind model).
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& mainRoot() const noexcept
    {
        return main_root_;
    }

    /// @return Forward-only edge root when @ref splitEdgeScene() is true; otherwise the main edge root or null.
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& edgeRoot() const noexcept
    {
        return edge_root_;
    }

    /// @return Model node index -> face scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> faceNodes() const noexcept
    {
        return face_nodes_;
    }

    /// @return Model node index -> edge scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> edgeNodes() const noexcept
    {
        return edge_nodes_;
    }

    /// @return Current display map (placements and source element addresses).
    [[nodiscard]] const BrepDisplayMap& displayMap() const noexcept
    {
        return display_map_;
    }

    /// @return Number of model node slots in the scene tables.
    [[nodiscard]] std::size_t nodeCount() const noexcept
    {
        return face_nodes_.size();
    }

    /**
     * @brief Answers whether @p index has at least one scene node.
     *
     * @param index Model node index.
     * @return true when the node draws faces or edges, regardless of current display mode or visibility flags.
     */
    [[nodiscard]] bool hasNode(std::uint32_t index) const noexcept;

    /**
     * @brief Answers whether @p index draws a geometry kind the current display mode shows.
     *
     * @details
     * - Used by occurrence visibility/selection so a node with only hidden kinds (for example an edge-less projection
     *   in `Edge` mode) is treated like a hidden occurrence.
     *
     * @param index Model node index.
     * @return true when a face or edge node exists under a visible display-mode root.
     */
    [[nodiscard]] bool hasVisibleNode(std::uint32_t index) const noexcept;

    /**
     * @brief Applies one node's visibility to both scene trees that hold it.
     *
     * @param index   Model node index.
     * @param visible false hides the node subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /**
     * @brief Returns the visible scene node the camera should frame for @p index.
     *
     * @param index Model node index.
     * @return A face or edge scene node shown by the current display mode, else empty.
     */
    [[nodiscard]] vn::sptr<vn::graphics::Node> nodeForFrame(std::uint32_t index) const;

  private:
    /// One scene leaf retained by its source model identity so an unchanged placement can survive a revision.
    struct NodeLeaf {
        vn::sptr<const vn::models::Mesh>     mesh;         ///< Source entry mesh; keeps the reuse key alive.
        vn::sptr<const vn::models::Material> material;     ///< Source entry material; part of the reuse key.
        std::uint32_t                        entry{ 0 };   ///< Model entry index in the current revision.
        vn::sptr<vn::graphics::Geometry>     geometry;     ///< Built placement leaf.
    };

    /// One model node's structural facts compared across revisions before reusing its scene node.
    struct NodeSignature {
        vn::String                 name;
        vn::math::Mat4d            transform;
        std::vector<std::uint32_t> children;
        vn::brep::OccurrencePath   path;
        vn::brep::PartId           part;
    };

    /// One placement that needs a newly converted entry leaf.
    struct MissingPlacement {
        std::uint32_t node{ 0 };       ///< Model node index.
        std::size_t   leaf_index{ 0 }; ///< Index into that node's planned leaf row.
        std::uint32_t entry{ 0 };      ///< Model entry index the new leaf draws.
    };

    /// One element kind's reconciliation plan against the previous retained leaf tables.
    struct KindPlan {
        std::vector<std::vector<NodeLeaf>> leaves;  ///< Planned leaves for changed nodes.
        std::vector<unsigned char>         reused;  ///< 1 when the previous row of this node is kept verbatim.
        std::vector<MissingPlacement>      missing; ///< New placements needing conversion.

        /// Returns the planned leaf row for @p node, borrowing @p previous for an untouched node.
        [[nodiscard]] const std::vector<NodeLeaf>& nodeLeaves(
          const std::size_t node, const std::vector<std::vector<NodeLeaf>>& previous) const noexcept
        {
            return reused[node] != 0u ? previous[node] : leaves[node];
        }
    };

    /// Converted graphics bindings of the retained leaves, keyed by source material identity.
    using MaterialBindings = std::unordered_map<const vn::models::Material*, vn::graphics::MaterialBinding>;

    /// Ensures the shared face and edge base materials exist.
    void ensureMaterials();

    /// Applies @p shared to every material-less geometry leaf in @p leaves.
    static void applyDefaultMaterials(std::span<const vn::sptr<vn::graphics::Geometry>> leaves,
                                      const vn::sptr<vn::graphics::Material>& shared);

    /// Answers whether @p model and @p topology keep the previous build's node hierarchy and source placement paths.
    [[nodiscard]] bool structureMatches(const vn::models::Model& model,
                                        const vn::brep::AssemblyTopology& topology) const noexcept;

    /// Records the built model node hierarchy and source placement paths for the next reconciliation.
    void rememberStructure(const vn::models::Model& model, const vn::brep::AssemblyTopology& topology);

    /// Returns the element kind @p entry draws; @p entry.mesh must be non-null.
    [[nodiscard]] static ElementKind entryKind(const vn::models::Model::Entry& entry) noexcept;

    /// Records the converted binding of every retained source material in @p table.
    [[nodiscard]] static MaterialBindings collectMaterialBindings(const std::vector<std::vector<NodeLeaf>>& table);

    /// Plans the leaves of one element kind against its previous table; false on an invalid model entry.
    [[nodiscard]] static bool planKind(const vn::models::Model& model, ElementKind kind,
                                       const std::vector<std::vector<NodeLeaf>>& previous, KindPlan& plan);

    /// Converts the changed entries of @p plan once through `sceneFromModel()` and fills their planned leaves.
    [[nodiscard]] static bool convertMissing(const vn::models::Model& model, KindPlan& plan,
                                             const MaterialBindings& bindings,
                                             const vn::sptr<vn::graphics::Material>& default_material);

    /// Validates every planned row and child reference before any retained scene node is relinked.
    [[nodiscard]] static bool validatePlan(const vn::models::Model& model, const KindPlan& plan,
                                           const std::vector<std::vector<NodeLeaf>>& previous,
                                           const std::vector<vn::sptr<vn::graphics::Node>>& node_table);

    /// Relinks only node groups whose child list actually changed.
    static void applyPlan(const vn::models::Model& model, const KindPlan& plan,
                          const std::vector<std::vector<NodeLeaf>>& previous,
                          const std::vector<vn::sptr<vn::graphics::Node>>& node_table);

    /// Moves the changed rows of @p plan into @p previous, leaving retained rows untouched.
    static void adoptPlan(KindPlan& plan, std::vector<std::vector<NodeLeaf>>& previous);

    /// Collects display placements from the retained node leaf tables in deterministic scene order.
    [[nodiscard]] static std::vector<BrepDisplayPlacement> collectPlacements(
      const vn::models::Model& model, const std::vector<std::vector<NodeLeaf>>& face_leaves,
      const std::vector<std::vector<NodeLeaf>>& edge_leaves);

    /// Reconciles an existing scene with a structurally equal revision; false leaves it untouched for a full rebuild.
    [[nodiscard]] bool reconcile(const vn::sptr<const vn::brep::Assembly>& assembly,
                                 const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                                 const vn::models::Model& model, BrepDisplayMode display_mode);

    /// Builds one scene from scratch through `sceneFromModel()`, after the caller cleared any previous build.
    void buildFull(vn::sptr<const vn::brep::Assembly> assembly,
                   const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                   const vn::models::Model& model, BrepDisplayMode display_mode);

    /// Root installed as the view's content scene: the face root when present, otherwise the edge root.
    vn::sptr<vn::graphics::Node>              main_root_;
    /// Face-only root (polygon-offset state when split), or null when no face entries exist.
    vn::sptr<vn::graphics::Node>              face_root_;
    /// Edge root (line state, depth-tested when split), or null when no edge entries exist.
    vn::sptr<vn::graphics::Node>              edge_root_;
    bool                                      split_edge_scene_{ false };
    std::vector<vn::sptr<vn::graphics::Node>> face_nodes_;
    std::vector<vn::sptr<vn::graphics::Node>> edge_nodes_;
    std::vector<std::vector<NodeLeaf>>        face_node_leaves_;
    std::vector<std::vector<NodeLeaf>>        edge_node_leaves_;
    std::vector<NodeSignature>                structure_;
    std::uint32_t                             root_index_{ 0 };
    bool                                      has_structure_{ false };
    bool                                      has_face_entries_{ false };
    bool                                      has_edge_entries_{ false };
    bool                                      has_source_materials_{ false };
    BrepDisplayMap                            display_map_;
    vn::sptr<vn::graphics::Material>          face_material_;
    vn::sptr<vn::graphics::Material>          edge_material_;
};

inline void BrepScene::ensureMaterials()
{
    if (face_material_ == nullptr) {
        face_material_ = vn::make_shared<vn::graphics::Material>();
        face_material_->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
        face_material_->setRoughness(0.2f);
    }
    if (edge_material_ == nullptr) {
        edge_material_ = vn::make_shared<vn::graphics::Material>();
        edge_material_->setBaseColor(vn::Colorf(0.10f, 0.11f, 0.13f, 1.0f));
        edge_material_->setRoughness(0.5f);
    }
}

inline void BrepScene::applyDefaultMaterials(const std::span<const vn::sptr<vn::graphics::Geometry>> leaves,
                                             const vn::sptr<vn::graphics::Material>& shared)
{
    for (const vn::sptr<vn::graphics::Geometry>& geometry : leaves) {
        if (geometry != nullptr && geometry->material().empty()) {
            geometry->setMaterial(vn::graphics::MaterialBinding(shared));
        }
    }
}

inline void BrepScene::clear()
{
    main_root_.reset();
    face_root_.reset();
    edge_root_.reset();
    split_edge_scene_ = false;
    face_nodes_.clear();
    edge_nodes_.clear();
    face_node_leaves_.clear();
    edge_node_leaves_.clear();
    structure_.clear();
    root_index_           = 0;
    has_structure_        = false;
    has_face_entries_     = false;
    has_edge_entries_     = false;
    has_source_materials_ = false;
    display_map_          = BrepDisplayMap{};
}

inline void BrepScene::setDisplayMode(const BrepDisplayMode mode)
{
    const BrepDisplayKinds kinds = brepDisplayKinds(mode);
    if (face_root_ != nullptr) {
        face_root_->setVisible(kinds.faces);
    }
    if (edge_root_ != nullptr) {
        edge_root_->setVisible(kinds.edges);
    }
}

inline bool BrepScene::structureMatches(const vn::models::Model& model,
                                        const vn::brep::AssemblyTopology& topology) const noexcept
{
    if (!has_structure_ || structure_.size() != model.nodes().size() || root_index_ != model.root()) {
        return false;
    }
    if (topology.nodeRecords().size() != structure_.size()) {
        return false;
    }
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology.nodeRecords();
    for (std::size_t index = 0u; index < structure_.size(); ++index) {
        const vn::models::Model::Node& node      = model.nodes()[index];
        const NodeSignature&           signature = structure_[index];
        if (node.name != signature.name || !(node.transform == signature.transform) ||
            node.children != signature.children) {
            return false;
        }
        const vn::brep::AssemblyNodeRecord& record = node_records[index];
        if (record.path != signature.path || record.part != signature.part) {
            return false;
        }
    }
    return true;
}

inline void BrepScene::rememberStructure(const vn::models::Model& model,
                                         const vn::brep::AssemblyTopology& topology)
{
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology.nodeRecords();
    structure_.resize(model.nodes().size());
    for (std::size_t index = 0u; index < model.nodes().size(); ++index) {
        const vn::models::Model::Node& node      = model.nodes()[index];
        NodeSignature&                 signature = structure_[index];
        signature.name                           = node.name;
        signature.transform                      = node.transform;
        signature.children                       = node.children;
        if (index < node_records.size()) {
            signature.path = node_records[index].path;
            signature.part = node_records[index].part;
        }
        else {
            signature.path = vn::brep::OccurrencePath{};
            signature.part = vn::brep::PartId{};
        }
    }
    root_index_    = model.root();
    has_structure_ = true;
}

inline ElementKind BrepScene::entryKind(const vn::models::Model::Entry& entry) noexcept
{
    return entry.mesh->shapeType() == vn::models::ShapeType::LineMesh ? ElementKind::Edge : ElementKind::Face;
}

inline BrepScene::MaterialBindings BrepScene::collectMaterialBindings(
  const std::vector<std::vector<NodeLeaf>>& table)
{
    MaterialBindings bindings;
    for (const std::vector<NodeLeaf>& row : table) {
        for (const NodeLeaf& leaf : row) {
            if (leaf.material == nullptr || leaf.geometry == nullptr) {
                continue;
            }
            vn::graphics::MaterialBinding binding = leaf.geometry->material();
            if (!binding.empty()) {
                bindings.emplace(leaf.material.get(), std::move(binding));
            }
        }
    }
    return bindings;
}

inline bool BrepScene::planKind(const vn::models::Model& model, const ElementKind kind,
                                const std::vector<std::vector<NodeLeaf>>& previous, KindPlan& plan)
{
    using LeafKey = std::pair<const vn::models::Mesh*, const vn::models::Material*>;
    struct LeafKeyHash {
        std::size_t operator()(const LeafKey& key) const noexcept
        {
            const std::size_t mesh     = std::hash<const void*>{}(key.first);
            const std::size_t material = std::hash<const void*>{}(key.second);
            return mesh ^ (material + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL) + (mesh << 6u) + (mesh >> 2u));
        }
    };

    plan.leaves.assign(model.nodes().size(), {});
    plan.reused.assign(model.nodes().size(), 0u);
    plan.missing.clear();
    for (std::size_t node_index = 0u; node_index < model.nodes().size(); ++node_index) {
        const vn::models::Model::Node& node     = model.nodes()[node_index];
        const std::vector<NodeLeaf>&   old_node = previous[node_index];
        bool                           unchanged = true;
        std::size_t                    old_cursor = 0u;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                return false;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr || entryKind(entry) != kind) {
                continue;
            }
            if (old_cursor >= old_node.size() || old_node[old_cursor].mesh.get() != entry.mesh.get() ||
                old_node[old_cursor].material.get() != entry.material.get() ||
                old_node[old_cursor].geometry == nullptr) {
                unchanged = false;
                break;
            }
            ++old_cursor;
        }
        if (unchanged && old_cursor == old_node.size()) {
            plan.reused[node_index] = 1u;
            continue;
        }

        // Index the old row by source identity once so a multi-chunk node reconciles in O(old + new) instead of
        // scanning the whole old row for every new chunk. The chains keep the old order for repeated placements.
        const std::size_t                                       no_old = old_node.size();
        std::vector<std::size_t>                                next_old(old_node.size(), no_old);
        std::unordered_map<LeafKey, std::size_t, LeafKeyHash>   heads;
        if (!old_node.empty()) {
            heads.reserve(old_node.size());
            for (std::size_t reverse = old_node.size(); reverse > 0u; --reverse) {
                const std::size_t old_index = reverse - 1u;
                const NodeLeaf&   leaf      = old_node[old_index];
                if (leaf.geometry == nullptr || leaf.mesh == nullptr) {
                    continue;
                }
                const auto [found, inserted] =
                  heads.emplace(LeafKey{ leaf.mesh.get(), leaf.material.get() }, old_index);
                if (!inserted) {
                    next_old[old_index] = found->second;
                    found->second       = old_index;
                }
            }
        }
        std::vector<NodeLeaf>& target = plan.leaves[node_index];
        target.reserve(node.meshes.size());
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                return false;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr || entryKind(entry) != kind) {
                continue;
            }
            vn::sptr<vn::graphics::Geometry> reused;
            const auto found = heads.find(LeafKey{ entry.mesh.get(), entry.material.get() });
            if (found != heads.end()) {
                const std::size_t old_index = found->second;
                reused                      = old_node[old_index].geometry;
                if (next_old[old_index] < no_old) {
                    found->second = next_old[old_index];
                }
                else {
                    heads.erase(found);
                }
            }
            NodeLeaf leaf;
            leaf.mesh     = entry.mesh;
            leaf.material = entry.material;
            leaf.entry    = entry_index;
            leaf.geometry = reused;
            if (reused == nullptr) {
                plan.missing.push_back(
                  MissingPlacement{ static_cast<std::uint32_t>(node_index), target.size(), entry_index });
            }
            target.push_back(std::move(leaf));
        }
    }
    return true;
}

inline bool BrepScene::convertMissing(const vn::models::Model& model, KindPlan& plan,
                                      const MaterialBindings& bindings,
                                      const vn::sptr<vn::graphics::Material>& default_material)
{
    if (plan.missing.empty()) {
        return true;
    }
    vn::models::Model                     synthetic;
    std::vector<vn::models::Model::Node>  nodes(1u);
    std::vector<vn::models::Model::Entry> entries;
    std::unordered_map<std::uint32_t, std::uint32_t> local_by_entry;
    local_by_entry.reserve(plan.missing.size());
    entries.reserve(plan.missing.size());
    nodes.front().meshes.reserve(plan.missing.size());
    for (const MissingPlacement& slot : plan.missing) {
        const auto [found, inserted] =
          local_by_entry.emplace(slot.entry, static_cast<std::uint32_t>(entries.size()));
        if (inserted) {
            entries.push_back(model.meshes()[slot.entry]);
        }
        nodes.front().meshes.push_back(found->second);
    }
    synthetic.setRoot(0u);
    synthetic.setNodes(std::move(nodes));
    synthetic.setMeshes(std::move(entries));

    const vn::graphics::SceneBuild converted = vn::graphics::sceneFromModel(synthetic);
    if (converted.leaves.size() != plan.missing.size()) {
        return false;
    }
    for (std::size_t index = 0u; index < plan.missing.size(); ++index) {
        const MissingPlacement&          slot = plan.missing[index];
        vn::sptr<vn::graphics::Geometry> leaf = converted.leaves[index];
        if (leaf == nullptr) {
            return false;
        }
        const vn::models::Model::Entry& entry = model.meshes()[slot.entry];
        if (entry.material != nullptr) {
            const auto found = bindings.find(entry.material.get());
            if (found != bindings.end()) {
                leaf->setMaterial(found->second);
            }
        }
        if (leaf->material().empty()) {
            leaf->setMaterial(vn::graphics::MaterialBinding(default_material));
        }
        plan.leaves[slot.node][slot.leaf_index].geometry = std::move(leaf);
    }
    return true;
}

inline bool BrepScene::validatePlan(const vn::models::Model& model, const KindPlan& plan,
                                    const std::vector<std::vector<NodeLeaf>>& previous,
                                    const std::vector<vn::sptr<vn::graphics::Node>>& node_table)
{
    if (plan.reused.size() != model.nodes().size() || plan.leaves.size() != model.nodes().size() ||
        node_table.size() != model.nodes().size()) {
        return false;
    }
    for (std::size_t node_index = 0u; node_index < model.nodes().size(); ++node_index) {
        const vn::models::Model::Node&      node       = model.nodes()[node_index];
        const std::vector<NodeLeaf>&        leaves     = plan.nodeLeaves(node_index, previous);
        const vn::sptr<vn::graphics::Node>& scene_node = node_table[node_index];
        if (scene_node == nullptr) {
            if (!leaves.empty()) {
                return false;
            }
            continue;
        }
        if (vn::obj_cast<vn::graphics::Group>(scene_node.get()) == nullptr) {
            return false;
        }
        for (const NodeLeaf& leaf : leaves) {
            if (leaf.geometry == nullptr) {
                return false;
            }
        }
        for (const std::uint32_t child : node.children) {
            if (child >= node_table.size() || node_table[child] == nullptr) {
                return false;
            }
        }
    }
    return true;
}

inline void BrepScene::applyPlan(const vn::models::Model& model, const KindPlan& plan,
                                 const std::vector<std::vector<NodeLeaf>>& previous,
                                 const std::vector<vn::sptr<vn::graphics::Node>>& node_table)
{
    for (std::size_t node_index = 0u; node_index < model.nodes().size(); ++node_index) {
        auto* group = vn::obj_cast<vn::graphics::Group>(node_table[node_index].get());
        if (group == nullptr) {
            continue;
        }
        const vn::models::Model::Node& node      = model.nodes()[node_index];
        const std::vector<NodeLeaf>&   leaves    = plan.nodeLeaves(node_index, previous);
        bool                           unchanged = group->children().size() == leaves.size() + node.children.size();
        if (unchanged) {
            for (std::size_t index = 0u; index < leaves.size(); ++index) {
                if (group->children()[index].get() != leaves[index].geometry.get()) {
                    unchanged = false;
                    break;
                }
            }
            for (std::size_t index = 0u; unchanged && index < node.children.size(); ++index) {
                if (group->children()[leaves.size() + index].get() != node_table[node.children[index]].get()) {
                    unchanged = false;
                }
            }
        }
        if (unchanged) {
            continue;
        }
        const std::vector<vn::sptr<vn::graphics::Node>> previous_children = group->children();
        for (const vn::sptr<vn::graphics::Node>& child : previous_children) {
            group->removeChild(child.get());
        }
        for (const NodeLeaf& leaf : leaves) {
            group->addChild(leaf.geometry);
        }
        for (const std::uint32_t child : node.children) {
            group->addChild(node_table[child]);
        }
    }
}

inline void BrepScene::adoptPlan(KindPlan& plan, std::vector<std::vector<NodeLeaf>>& previous)
{
    for (std::size_t node_index = 0u; node_index < plan.reused.size(); ++node_index) {
        if (plan.reused[node_index] == 0u) {
            previous[node_index] = std::move(plan.leaves[node_index]);
        }
    }
}

inline std::vector<BrepDisplayPlacement> BrepScene::collectPlacements(
  const vn::models::Model& model, const std::vector<std::vector<NodeLeaf>>& face_leaves,
  const std::vector<std::vector<NodeLeaf>>& edge_leaves)
{
    std::vector<BrepDisplayPlacement> placements;
    std::size_t                       placement_count = 0u;
    for (const std::vector<NodeLeaf>& row : face_leaves) {
        placement_count += row.size();
    }
    for (const std::vector<NodeLeaf>& row : edge_leaves) {
        placement_count += row.size();
    }
    placements.reserve(placement_count);
    const auto collect_kind = [&](const ElementKind kind, const std::vector<std::vector<NodeLeaf>>& leaves) {
        std::vector<unsigned char> on_path(model.nodes().size(), 0u);
        const auto                 walk = [&](auto&& self, const std::uint32_t node_index) -> void {
            if (node_index >= model.nodes().size() || on_path[node_index] != 0u) {
                return;
            }
            on_path[node_index] = 1u;
            for (const NodeLeaf& leaf : leaves[node_index]) {
                BrepDisplayPlacement placement;
                placement.geometry = leaf.geometry;
                placement.node     = node_index;
                placement.entry    = leaf.entry;
                placement.kind     = kind;
                placements.push_back(std::move(placement));
            }
            for (const std::uint32_t child : model.nodes()[node_index].children) {
                self(self, child);
            }
            on_path[node_index] = 0u;
        };
        walk(walk, model.root());
    };
    collect_kind(ElementKind::Face, face_leaves);
    collect_kind(ElementKind::Edge, edge_leaves);
    return placements;
}

inline bool BrepScene::reconcile(const vn::sptr<const vn::brep::Assembly>& assembly,
                                 const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                                 const vn::models::Model& model, const BrepDisplayMode display_mode)
{
    if (display == nullptr || display->topology == nullptr) {
        return false;
    }
    bool face_entries_present = false;
    bool edge_entries_present = false;
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        if (entry.mesh == nullptr) {
            continue;
        }
        if (entryKind(entry) == ElementKind::Edge) {
            edge_entries_present = true;
        }
        else {
            face_entries_present = true;
        }
    }
    if (!structureMatches(model, *display->topology) || face_entries_present != has_face_entries_ ||
        edge_entries_present != has_edge_entries_ || (face_root_ != nullptr) != face_entries_present ||
        (edge_root_ != nullptr) != edge_entries_present || face_nodes_.size() != model.nodes().size() ||
        edge_nodes_.size() != model.nodes().size()) {
        return false;
    }

    KindPlan face_plan;
    KindPlan edge_plan;
    if (!planKind(model, ElementKind::Face, face_node_leaves_, face_plan) ||
        !planKind(model, ElementKind::Edge, edge_node_leaves_, edge_plan)) {
        return false;
    }
    const auto missing_has_material = [&](const KindPlan& plan) {
        for (const MissingPlacement& slot : plan.missing) {
            if (model.meshes()[slot.entry].material != nullptr) {
                return true;
            }
        }
        return false;
    };
    const bool face_missing_material = missing_has_material(face_plan);
    const bool edge_missing_material = missing_has_material(edge_plan);
    MaterialBindings face_bindings;
    MaterialBindings edge_bindings;
    if (has_source_materials_ && face_missing_material) {
        face_bindings = collectMaterialBindings(face_node_leaves_);
    }
    if (has_source_materials_ && edge_missing_material) {
        edge_bindings = collectMaterialBindings(edge_node_leaves_);
    }
    if (!face_plan.missing.empty() || !edge_plan.missing.empty()) {
        ensureMaterials();
    }
    if (!convertMissing(model, face_plan, face_bindings, face_material_) ||
        !convertMissing(model, edge_plan, edge_bindings, edge_material_) ||
        !validatePlan(model, face_plan, face_node_leaves_, face_nodes_) ||
        !validatePlan(model, edge_plan, edge_node_leaves_, edge_nodes_)) {
        return false;
    }

    applyPlan(model, face_plan, face_node_leaves_, face_nodes_);
    applyPlan(model, edge_plan, edge_node_leaves_, edge_nodes_);
    adoptPlan(face_plan, face_node_leaves_);
    adoptPlan(edge_plan, edge_node_leaves_);
    has_source_materials_ = has_source_materials_ || face_missing_material || edge_missing_material;

    display_map_.build(assembly, display->topology,
                       collectPlacements(model, face_node_leaves_, edge_node_leaves_));
    setDisplayMode(display_mode);
    return true;
}

inline void BrepScene::build(vn::sptr<const vn::brep::Assembly> assembly,
                             vn::sptr<const vn::brep::TessellatedAssembly> display,
                             const BrepDisplayMode display_mode)
{
    if (display == nullptr || display->model == nullptr || display->topology == nullptr) {
        clear();
        return;
    }
    const vn::models::Model& model = *display->model;
    if (assembly != nullptr && reconcile(assembly, display, model, display_mode)) {
        return;
    }
    clear();
    buildFull(std::move(assembly), display, model, display_mode);
}

inline void BrepScene::buildFull(vn::sptr<const vn::brep::Assembly> assembly,
                                 const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                                 const vn::models::Model& model, const BrepDisplayMode display_mode)
{
    std::vector<std::uint32_t> face_entries;
    std::vector<std::uint32_t> edge_entries;
    face_entries.reserve(model.meshes().size());
    edge_entries.reserve(model.meshes().size());
    for (std::size_t entry_index = 0u; entry_index < model.meshes().size(); ++entry_index) {
        const vn::models::Model::Entry& entry = model.meshes()[entry_index];
        if (entry.mesh == nullptr) {
            continue;
        }
        if (entryKind(entry) == ElementKind::Edge) {
            edge_entries.push_back(static_cast<std::uint32_t>(entry_index));
        }
        else {
            face_entries.push_back(static_cast<std::uint32_t>(entry_index));
        }
    }

    const vn::graphics::SceneBuild face_build =
      face_entries.empty() ? vn::graphics::SceneBuild{} : vn::graphics::sceneFromModel(model, face_entries);
    const vn::graphics::SceneBuild edge_build =
      edge_entries.empty() ? vn::graphics::SceneBuild{} : vn::graphics::sceneFromModel(model, edge_entries);

    std::vector<BrepDisplayPlacement> placements;
    face_node_leaves_.assign(model.nodes().size(), {});
    edge_node_leaves_.assign(model.nodes().size(), {});
    has_source_materials_ = false;
    const auto collect_placements = [&](const vn::graphics::SceneBuild& build, ElementKind kind,
                                        std::vector<std::vector<NodeLeaf>>& node_leaves) {
        if (build.root == nullptr) {
            return;
        }
        const std::size_t row_count = std::min(build.leaves.size(), build.leaf_entries.size());
        placements.reserve(placements.size() + row_count);
        for (std::size_t row = 0u; row < row_count; ++row) {
            const vn::graphics::SceneBuild::LeafEntry& leaf = build.leaf_entries[row];
            BrepDisplayPlacement                       placement;
            placement.geometry = build.leaves[row];
            placement.node     = leaf.node;
            placement.entry    = leaf.entry;
            placement.kind     = kind;
            placements.push_back(std::move(placement));
            if (leaf.node >= node_leaves.size() || leaf.entry >= model.meshes().size()) {
                continue;
            }
            const vn::models::Model::Entry& entry = model.meshes()[leaf.entry];
            has_source_materials_ = has_source_materials_ || entry.material != nullptr;
            NodeLeaf retained;
            retained.mesh     = entry.mesh;
            retained.material = entry.material;
            retained.entry    = leaf.entry;
            retained.geometry = build.leaves[row];
            node_leaves[leaf.node].push_back(std::move(retained));
        }
    };
    collect_placements(face_build, ElementKind::Face, face_node_leaves_);
    collect_placements(edge_build, ElementKind::Edge, edge_node_leaves_);

    display_map_.build(std::move(assembly), display->topology, std::move(placements));

    if (face_build.root == nullptr && edge_build.root == nullptr) {
        face_node_leaves_.clear();
        edge_node_leaves_.clear();
        has_source_materials_ = false;
        return;
    }
    ensureMaterials();
    applyDefaultMaterials(face_build.leaves, face_material_);
    applyDefaultMaterials(edge_build.leaves, edge_material_);

    face_nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < face_build.nodes.size() && index < face_nodes_.size(); ++index) {
        face_nodes_[index] = face_build.nodes[index];
    }
    edge_nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < edge_build.nodes.size() && index < edge_nodes_.size(); ++index) {
        edge_nodes_[index] = edge_build.nodes[index];
    }
    const bool                   split     = face_build.root != nullptr && edge_build.root != nullptr;
    vn::sptr<vn::graphics::Node> edge_root = edge_build.root;
    if (edge_build.root != nullptr) {
        auto edge_state = vn::make_shared<vn::graphics::StateNode>();
        if (split) {
            edge_state->setDepth(kEdgeDepthState);
        }
        edge_state->setLineWidth(kEdgeLineWidth);
        edge_state->addChild(edge_build.root);
        edge_root = edge_state;
    }
    vn::sptr<vn::graphics::Node> face_root = face_build.root;
    if (split) {
        auto face_state = vn::make_shared<vn::graphics::StateNode>();
        face_state->setPolygonOffset(kFaceDepthOffset);
        face_state->addChild(face_build.root);
        face_root = face_state;
    }
    vn::sptr<vn::graphics::Node> main_root = face_root;
    if (main_root == nullptr) {
        main_root = edge_root;
    }

    split_edge_scene_ = split;
    face_root_        = std::move(face_root);
    edge_root_        = std::move(edge_root);
    main_root_        = std::move(main_root);
    has_face_entries_ = !face_entries.empty();
    has_edge_entries_ = !edge_entries.empty();
    rememberStructure(model, *display->topology);
    setDisplayMode(display_mode);
}

inline bool BrepScene::hasNode(const std::uint32_t index) const noexcept
{
    return (index < face_nodes_.size() && face_nodes_[index] != nullptr) ||
           (index < edge_nodes_.size() && edge_nodes_[index] != nullptr);
}

inline bool BrepScene::hasVisibleNode(const std::uint32_t index) const noexcept
{
    const bool show_faces = face_root_ != nullptr && face_root_->isVisible();
    const bool show_edges = edge_root_ != nullptr && edge_root_->isVisible();
    return (show_faces && index < face_nodes_.size() && face_nodes_[index] != nullptr) ||
           (show_edges && index < edge_nodes_.size() && edge_nodes_[index] != nullptr);
}

inline void BrepScene::setNodeVisible(const std::uint32_t index, const bool visible)
{
    if (index < face_nodes_.size() && face_nodes_[index] != nullptr) {
        face_nodes_[index]->setVisible(visible);
    }
    if (index < edge_nodes_.size() && edge_nodes_[index] != nullptr) {
        edge_nodes_[index]->setVisible(visible);
    }
}

inline vn::sptr<vn::graphics::Node> BrepScene::nodeForFrame(const std::uint32_t index) const
{
    if (face_root_ != nullptr && face_root_->isVisible() && index < face_nodes_.size() &&
        face_nodes_[index] != nullptr) {
        return face_nodes_[index];
    }
    if (edge_root_ != nullptr && edge_root_->isVisible() && index < edge_nodes_.size() &&
        edge_nodes_[index] != nullptr) {
        return edge_nodes_[index];
    }
    return {};
}

/**
 * @brief Reports whether @p leaf is effectively visible in @p scene.
 *
 * @param leaf  Geometry leaf.
 * @param scene Scene the leaf is drawn in.
 * @return true when the scene's root paths and visibility gates let the leaf draw and pick.
 */
[[nodiscard]] inline bool brepPlacementVisible(const vn::graphics::Geometry* leaf, const vn::graphics::Scene& scene)
{
    if (leaf == nullptr || !scene.isVisible()) {
        return false;
    }
    const vn::sptr<vn::graphics::Node> root = scene.root();
    if (root == nullptr || root->parent() != nullptr) {
        return false;
    }
    const vn::graphics::Node* current = leaf;
    while (current != nullptr) {
        if (!current->isVisible()) {
            return false;
        }
        if (current == root.get()) {
            return true;
        }
        current = current->parent();
    }
    return false;
}

} // namespace brepstudio
