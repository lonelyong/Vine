#pragma once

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
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/models/Material.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>

#include "BrepDisplayMap.hpp"

namespace brepstudio
{

/**
 * @brief One displayed element kind's scene tables and retained placement leaves.
 *
 * @details
 * - A BrepScene owns one partition per displayed kind (face and edge). A partition owns the scene node built for each
 *   model node, the retained `(mesh, material)` leaf rows, the final kind root and the kind's base material. Scene
 *   roots and display modes stay with BrepScene; reconciliation of one kind's node rows stays here, so adding a
 *   displayed kind does not duplicate face/edge state or branches in BrepScene.
 * - `leaves()` rows are parallel to the model node table and preserve placement order inside one node. A changed
 *   node's old row is indexed by source `(mesh, material)` identity so an unchanged placement keeps its
 *   `Geometry` leaf, while only truly new placements are converted.
 * - A reconciliation plan is built and validated before any retained leaf row or scene group changes; applying a
 *   plan relinks only the groups whose child list differs and then adopts the changed rows.
 * - Base materials survive `clearScene()` so a view rebuild reuses its default materials; all other state is
 *   dropped by `clearScene()`.
 */
class BrepScenePartition {
  public:
    /// One scene leaf retained by its source model identity so an unchanged placement can survive a revision.
    struct NodeLeaf {
        /// Identity of the source entry a placement draws; two placements reuse a leaf only when both halves match.
        struct SourceKey {
            const vn::models::Mesh*     mesh{ nullptr };     ///< Source entry mesh address; the retained row keeps it alive.
            const vn::models::Material* material{ nullptr }; ///< Source entry material address; part of the reuse key.

            friend bool operator==(const SourceKey&, const SourceKey&) = default;
        };

        /// Hashes one source identity for a changed node's reuse index.
        struct SourceKeyHash {
            /**
             * @brief Hashes one source identity.
             *
             * @param key Identity to hash.
             * @return Combined hash value.
             */
            std::size_t operator()(const SourceKey& key) const noexcept
            {
                const std::size_t mesh     = std::hash<const void*>{}(key.mesh);
                const std::size_t material = std::hash<const void*>{}(key.material);
                return mesh ^ (material + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL) + (mesh << 6u) + (mesh >> 2u));
            }
        };

        vn::sptr<const vn::models::Mesh>     mesh;       ///< Source entry mesh; keeps the reuse key alive.
        vn::sptr<const vn::models::Material> material;   ///< Source entry material; part of the reuse key.
        std::uint32_t                        entry{ 0 }; ///< Model entry index in the current revision; refreshed on reindex.
        vn::sptr<vn::graphics::Geometry>     geometry;   ///< Built placement leaf.

        /// @return Source identity used to match this leaf against a revised entry.
        [[nodiscard]] SourceKey sourceKey() const noexcept
        {
            return SourceKey{ mesh.get(), material.get() };
        }
    };

    /// One placement that needs a newly converted entry leaf.
    struct MissingPlacement {
        std::uint32_t node{ 0 };       ///< Model node index.
        std::size_t   leaf_index{ 0 }; ///< Index into that node's planned leaf row.
        std::uint32_t entry{ 0 };      ///< Model entry index the new leaf draws.
    };

    /// One element kind's reconciliation plan against the previous retained leaf table.
    struct Plan {
        std::vector<std::vector<NodeLeaf>> leaves;  ///< Planned leaves for changed nodes.
        std::vector<unsigned char>         reused;  ///< 1 when the previous row of this node is kept verbatim.
        std::vector<MissingPlacement>      missing; ///< New placements needing conversion.
    };

    /// Converted graphics state of the retained leaves, keyed by source material identity.
    struct RetainedMaterial {
        vn::graphics::MaterialBinding binding;       ///< Converted binding shared by leaves of this source material.
        float                         opacity{ 1.0F }; ///< Leaf opacity SceneBuild derived from the source material.
    };

    /// Converted graphics bindings and leaf opacities of the retained leaves, keyed by source material identity.
    using RetainedMaterials = std::unordered_map<const vn::models::Material*, RetainedMaterial>;

    /**
     * @brief Constructs an empty partition for @p kind.
     *
     * @param kind Element kind this partition displays (Face or Edge).
     */
    explicit BrepScenePartition(const ElementKind kind) noexcept
      : kind_(kind)
    {}

  public:
    /// @return Element kind this partition displays.
    [[nodiscard]] ElementKind kind() const noexcept
    {
        return kind_;
    }

    /// @return True when the current projection contains at least one entry of this kind.
    [[nodiscard]] bool hasEntries() const noexcept
    {
        return has_entries_;
    }

    /// @return Final scene root for this kind (including its state wrapper), or null when the kind is absent.
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& root() const noexcept
    {
        return root_;
    }

    /// @return Model node index -> scene node table for this kind.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> nodes() const noexcept
    {
        return nodes_;
    }

    /// @return True when this kind has a scene node at @p index (regardless of visibility).
    [[nodiscard]] bool hasNode(std::uint32_t index) const noexcept
    {
        return index < nodes_.size() && nodes_[index] != nullptr;
    }

    /// @return True when this kind's root exists and currently draws.
    [[nodiscard]] bool isVisible() const noexcept
    {
        return root_ != nullptr && root_->isVisible();
    }

    /**
     * @brief Applies one node's visibility to this kind's scene node.
     *
     * @param index   Model node index.
     * @param visible false hides the node subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /// @return Model node leaf rows retained for reconciliation and placement collection.
    [[nodiscard]] std::span<const std::vector<NodeLeaf>> leaves() const noexcept
    {
        return leaves_;
    }

    /**
     * @brief Ensures the partition's shared default material exists.
     *
     * @param color     Base color of the default material.
     * @param roughness Roughness of the default material.
     */
    void ensureBaseMaterial(const vn::Colorf& color, float roughness);

    /**
     * @brief Installs the final scene root for this kind.
     *
     * @param root Root node, or null when the kind is absent.
     */
    void installRoot(vn::sptr<vn::graphics::Node> root) noexcept
    {
        root_ = std::move(root);
    }

    /// Drops the kind's root, node table and retained leaves; the base material is kept for reuse.
    void clearScene();

    /**
     * @brief Applies this partition's base material to every geometry leaf without a material.
     *
     * @param leaves Converted geometry leaves of a full build.
     */
    void applyDefaultMaterial(std::span<const vn::sptr<vn::graphics::Geometry>> leaves) const;

    /**
     * @brief Adopts one full `sceneFromModel()` conversion as this partition's initial state.
     *
     * @details
     * - Copies the build's model-node scene table and retains every built geometry leaf in model-node order; the
     *   caller wraps/installs the build's root as the final scene root (the leaves already live under its node
     *   groups, so nothing is re-attached).
     *
     * @param model       Model the build converted.
     * @param build       Conversion result of this partition's entries.
     * @param has_entries Whether the model has any entries of this kind.
     * @return True when at least one retained leaf has a source material.
     */
    [[nodiscard]] bool adoptBuild(const vn::models::Model& model, const vn::graphics::SceneBuild& build, bool has_entries);

    /**
     * @brief Plans this partition's next leaf rows against the retained table.
     *
     * @details
     * - An unchanged node keeps its previous row verbatim (`reused`) only when its included entries have the same
     *   source `(mesh, material)` identities in the same order **and** the same model entry indices; a changed node
     *   matches each revised entry to an old leaf by source identity through an O(old + new) index, keeping repeated
     *   placements in order. Entries whose leaf is not retained become conversion slots in `missing`.
     * - A node whose entry identities match in order but whose entry indices shifted (an earlier body gained or lost
     *   chunks) refreshes its row in one linear pass: its `Geometry` leaves are retained, its entry rows receive the
     *   new indices, and the node's child list does not change. A source-identity-only fast path would leave stale
     *   indices for `BrepDisplayMap` to resolve against the wrong body entry.
     *
     * @param model Model revision to plan.
     * @param plan  Receives the plan; previous leaf rows are left untouched.
     * @return false when the model has an out-of-range entry reference or the retained table is not parallel to the
     *         model node table.
     */
    [[nodiscard]] bool plan(const vn::models::Model& model, Plan& plan) const;

    /**
     * @brief Reports whether any missing placement names an entry with a source material.
     *
     * @param model Model revision @p plan was built against.
     * @param plan  Partition plan.
     * @return true when a missing placement carries a non-null source material.
     */
    [[nodiscard]] bool missingHasSourceMaterial(const vn::models::Model& model, const Plan& plan) const noexcept;

    /// @return Converted bindings and leaf opacities of the retained leaves, keyed by source material identity.
    [[nodiscard]] RetainedMaterials collectRetainedMaterials() const;

    /**
     * @brief Converts the missing placements of @p plan through one synthetic `sceneFromModel()` call.
     *
     * @details
     * - Each missing entry is converted once and cloned per placement by the generic builder; a source material
     *   already held by a retained leaf takes its converted binding and leaf opacity from @p retained, a new source
     *   material is converted by the synthetic build, and every leaf without a material receives this partition's
     *   base material.
     *
     * @param model    Model revision @p plan was built against.
     * @param plan     Partition plan to fill; must have been produced by @ref plan.
     * @param retained Converted material state collected from the retained leaves.
     * @return false when the conversion did not produce one geometry leaf per missing placement.
     */
    [[nodiscard]] bool convertMissing(const vn::models::Model& model, Plan& plan, const RetainedMaterials& retained);

    /**
     * @brief Validates every planned row and child reference before any retained scene node is relinked.
     *
     * @param model Model revision @p plan was built against.
     * @param plan  Partition plan to validate.
     * @return true when the plan is complete and every present parent references present children.
     */
    [[nodiscard]] bool validate(const vn::models::Model& model, const Plan& plan) const;

    /**
     * @brief Relinks only the node groups whose child list actually changed.
     *
     * @param model Model revision @p plan was built against.
     * @param plan  Validated partition plan.
     */
    void apply(const vn::models::Model& model, const Plan& plan);

    /**
     * @brief Moves the changed rows of @p plan into the retained leaf table.
     *
     * @param plan Partition plan that was applied.
     */
    void adopt(Plan& plan);

    /**
     * @brief Appends this partition's display placements in deterministic scene order.
     *
     * @param model      Model revision the retained leaves describe.
     * @param placements Placement output vector; rows append in model tree pre-order for this kind.
     */
    void appendPlacements(const vn::models::Model& model, std::vector<BrepDisplayPlacement>& placements) const;

    /**
     * @brief Returns the element kind @p entry draws; @p entry.mesh must be non-null.
     *
     * @param entry Model entry to classify.
     * @return Edge for a line mesh, Face otherwise.
     */
    [[nodiscard]] static ElementKind entryKind(const vn::models::Model::Entry& entry) noexcept;

  private:
    /// Returns the planned leaf row for @p node, borrowing the retained row for an untouched node.
    [[nodiscard]] const std::vector<NodeLeaf>& plannedRow(std::size_t node, const Plan& plan) const noexcept;

    ElementKind                               kind_;
    bool                                      has_entries_{ false };
    vn::sptr<vn::graphics::Node>              root_;
    std::vector<vn::sptr<vn::graphics::Node>> nodes_;
    std::vector<std::vector<NodeLeaf>>        leaves_;
    vn::sptr<vn::graphics::Material>          base_material_;
};

} // namespace brepstudio
