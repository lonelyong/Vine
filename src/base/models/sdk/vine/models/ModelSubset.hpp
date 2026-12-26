#pragma once

#include <vine/models/models_global.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include <vine/models/Model.hpp>

VN_MODELS_NS_BEGIN

/**
 * @brief A derived-subset plan over a `models::Model`: included nodes, entries and per-entry triangles.
 *
 * @details
 * - The plan borrows the source model for the lifetime of the builder and stores only indices and triangle
 *   selections; it never copies geometry until `build()` creates the derived model.
 * - Node inclusion is closed over ancestors: including a node keeps the path from the root so local transforms and
 *   names remain exact. `includeSubtree()` includes a node and every reachable descendant.
 * - Entry inclusion is intersected with the entries referenced by included nodes. A node keeps no entries until an
 *   entry is named for it (globally with `includeAllEntries()`/`includeEntry()`/`includeTriangle()` or per node with
 *   `includeNodeEntry()`/`includeNodeTriangle()`); when entries are named, only those referenced by the node are kept.
 *   Per-node entries are additive to the global entry filter and override the global triangle filter for that node
 *   and entry.
 * - Triangle inclusion is per entry: an entry with no triangle selection keeps its whole mesh (sharing the source
 *   mesh pointer); an entry with triangle selections keeps only those triangles in a new compacted `TriangleMesh`.
 *   Two nodes that request the same source entry with the same triangle set share one derived entry.
 * - `build()` returns no value when the source model is malformed, no node/entry survives, or an included mesh is
 *   invalid. Empty leaf nodes are pruned from the derived model; ancestors needed to keep transforms are retained.
 *
 * @warning The source model must outlive this builder and the call to `build()`.
 */
class VN_MODELS_API ModelSubset {
  public:
    /**
     * @brief Creates an empty subset plan over @p source.
     *
     * @param source Source model; borrowed and must outlive this builder.
     */
    explicit ModelSubset(const Model& source);

  public:
    /**
     * @brief Includes every reachable node and every entry referenced by those nodes.
     */
    void includeAll();

    /**
     * @brief Includes every reachable node; entries still follow the entry filter.
     */
    void includeAllNodes();

    /**
     * @brief Includes one node and its ancestor path.
     *
     * @param node Node index in the source model; out-of-range indices are ignored.
     */
    void includeNode(std::uint32_t node);

    /**
     * @brief Includes one node, its ancestor path and every reachable descendant.
     *
     * @param node Node index in the source model; out-of-range indices are ignored.
     */
    void includeSubtree(std::uint32_t node);

    /**
     * @brief Includes every entry referenced by an included node.
     */
    void includeAllEntries();

    /**
     * @brief Includes one entry when an included node references it.
     *
     * @param entry Entry index in the source model; out-of-range indices are ignored.
     */
    void includeEntry(std::uint32_t entry);

    /**
     * @brief Includes one triangle of an entry and marks that entry as included.
     *
     * @details
     * - The triangle filter applies to every included node that references @p entry. An entry with at least one
     *   triangle selection keeps only the selected triangles; an entry with no triangle selection keeps its whole
     *   mesh.
     *
     * @param entry    Entry index in the source model; out-of-range indices are ignored.
     * @param triangle Triangle ordinal inside the entry's mesh; out-of-range ordinals are ignored by `build()`, and an
     *                 entry whose requested triangles are all out of range is omitted from the derived model.
     */
    void includeTriangle(std::uint32_t entry, std::uint32_t triangle);

    /**
     * @brief Includes one entry for one node, overriding the global entry/triangle filter for that node.
     *
     * @details
     * - The node is marked included (with its ancestor path). The entry is kept only when the node references it.
     *   Calling this without `includeNodeTriangle()` keeps the whole entry for that node.
     *
     * @param node  Node index in the source model; out-of-range indices are ignored.
     * @param entry Entry index in the source model; out-of-range indices are ignored.
     */
    void includeNodeEntry(std::uint32_t node, std::uint32_t entry);

    /**
     * @brief Includes one triangle of one entry for one node, overriding the global filter for that node.
     *
     * @details
     * - The node is marked included (with its ancestor path). The entry is kept only when the node references it.
     *   The triangle filter applies to that node's derived entry; another node referencing the same source entry
     *   keeps its own filter and may share the derived entry only when the triangle set matches.
     *
     * @param node     Node index in the source model; out-of-range indices are ignored.
     * @param entry    Entry index in the source model; out-of-range indices are ignored.
     * @param triangle Triangle ordinal inside the entry's mesh; out-of-range ordinals are ignored by `build()`, and an
     *                 entry whose requested triangles are all out of range is omitted from that node's derived model.
     */
    void includeNodeTriangle(std::uint32_t node, std::uint32_t entry, std::uint32_t triangle);

    /**
     * @brief Builds the derived model described by this plan.
     *
     * @return The derived model, or no value when the source is malformed or the subset has no geometry.
     */
    [[nodiscard]] std::optional<Model> build() const;

  private:
    struct NodeOverride {
        std::map<std::uint32_t, std::vector<std::uint32_t>> entries;
    };

    const Model* source_{ nullptr };
    bool         include_all_nodes_{ false };
    bool         all_entries_{ false };
    std::vector<bool> explicit_nodes_;
    std::vector<bool> explicit_entries_;
    std::map<std::uint32_t, std::vector<std::uint32_t>> global_triangles_;
    std::vector<std::optional<NodeOverride>> node_overrides_;
};

VN_MODELS_NS_END
